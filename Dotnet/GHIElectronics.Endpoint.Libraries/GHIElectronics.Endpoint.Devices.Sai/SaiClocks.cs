namespace GHIElectronics.Endpoint.Devices.Sai {
    /// <summary>
    /// Keeps an SAI's clocks running while it records. The SAI's recording
    /// runs on its playback clocks, which only run while playback runs: when
    /// a recording starts and nothing plays, this starts a playback of
    /// silence, and hands the SAI over when the program opens its own
    /// SaiPlayback. Within this program only.
    /// </summary>
    internal static class SaiClocks {
        private sealed class State {
            public SaiPlayback? Playback;     // the program's
            public SaiPlayback? Keeper;       // ours, silence
            public int Recordings;
            public int Rate;
        }

        private static readonly object Gate = new();
        private static readonly Dictionary<string, State> Ports = new();

        private static State Get(string port) {
            if (!Ports.TryGetValue(port, out var s)) {
                Ports[port] = s = new State();
            }
            return s;
        }

        /// <summary>Called before a program's SaiPlayback opens the device</summary>
        public static void PlaybackOpening(string port, int rate) {
            lock (Gate) {
                var s = Get(port);
                if (s.Playback is not null) {
                    throw new InvalidOperationException($"{port} already has a SaiPlayback: dispose it first");
                }
                if (s.Recordings > 0 && s.Rate != rate) {
                    throw new InvalidOperationException($"{port} records at {s.Rate} Hz: playback must use the same rate (they share the clocks)");
                }
                s.Keeper?.Dispose();
                s.Keeper = null;
            }
        }

        /// <summary>Called once a program's SaiPlayback has opened the device</summary>
        public static void PlaybackOpened(string port, SaiPlayback playback) {
            bool start;
            lock (Gate) {
                var s = Get(port);
                s.Playback = playback;
                start = s.Recordings > 0;
            }
            if (start) {
                playback.Start(); // silence until the program writes: the recording keeps its clocks
            }
        }

        /// <summary>Called when a program's SaiPlayback is disposed, or could not open (null)</summary>
        public static void PlaybackClosed(string port, SaiPlayback? playback) {
            lock (Gate) {
                var s = Get(port);
                if (s.Playback != playback) {
                    return;
                }
                s.Playback = null;
                if (s.Recordings > 0) {
                    s.Keeper = StartKeeper(port, s.Rate);
                }
            }
        }

        /// <summary>Called before a recording starts: makes sure the clocks run, at its rate</summary>
        public static void RecordingStarting(string port, int rate) {
            SaiPlayback? toStart = null;
            lock (Gate) {
                var s = Get(port);
                var playbackRate = s.Playback?.SampleRate ?? (s.Recordings > 0 ? s.Rate : rate);
                if (playbackRate != rate) {
                    throw new InvalidOperationException($"{port} plays at {playbackRate} Hz: recording must use the same rate (they share the clocks)");
                }
                s.Rate = rate;
                s.Recordings++;
                if (s.Playback is not null) {
                    if (!s.Playback.IsRunning) {
                        toStart = s.Playback;
                    }
                }
                else if (s.Keeper is null) {
                    try {
                        s.Keeper = StartKeeper(port, rate);
                    }
                    catch {
                        s.Recordings--;
                        throw;
                    }
                }
            }
            toStart?.Start();
        }

        /// <summary>Called when a recording stops</summary>
        public static void RecordingStopped(string port) {
            lock (Gate) {
                var s = Get(port);
                if (s.Recordings == 0) {
                    return;
                }
                if (--s.Recordings == 0) {
                    s.Keeper?.Dispose();
                    s.Keeper = null;
                }
            }
        }

        private static SaiPlayback StartKeeper(string port, int rate) {
            var keeper = new SaiPlayback(port, rate, 2, keeper: true);
            keeper.Start();
            return keeper;
        }
    }
}
