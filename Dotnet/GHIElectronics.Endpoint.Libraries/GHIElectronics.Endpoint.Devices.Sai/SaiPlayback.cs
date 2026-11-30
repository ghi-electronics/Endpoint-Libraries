using System.Diagnostics;
using System.Runtime.InteropServices;
using GHIElectronics.Endpoint.Core;

namespace GHIElectronics.Endpoint.Devices.Sai {
    /// <summary>
    /// Plays live audio on an SAI: 16-bit samples, written as they come.
    /// </summary>
    /// <remarks>
    /// <para>
    /// <see cref="Write(ReadOnlySpan{short})"/> queues samples and returns at
    /// once (it waits only while the queue is full). From <see cref="Start"/>
    /// until <see cref="Stop"/> the SAI sends without a break: queued samples,
    /// or silence while the queue is empty, so there are no clicks when the
    /// program is late and the SAI's clocks keep running.
    /// </para>
    /// <para>
    /// Positions are counted in frames (one sample per channel) from
    /// <see cref="Start"/>. <see cref="Write(ReadOnlySpan{short})"/> returns the
    /// position at which the written audio will be heard and
    /// <see cref="Position"/> is the frame being heard now, so a program can
    /// show something exactly when it is heard (for example, move a mouth).
    /// <see cref="Clear"/> drops what is queued (to stop speaking at once).
    /// </para>
    /// <para>
    /// Samples are interleaved (left, right, left, ...). For WAV files use
    /// .NET IoT's <c>SoundDevice</c> with <see cref="SaiController.GetPlaybackDeviceName"/>.
    /// </para>
    /// </remarks>
    /// <example>
    /// <code>
    /// SaiController.Initialize(EPM815.Sai.Sai2);
    /// using var playback = new SaiPlayback(EPM815.Sai.Sai2, sampleRate: 48000, channels: 2);
    /// playback.Start();
    /// long heardAt = playback.Write(samples);   // queued; heard when Position reaches heardAt
    /// playback.WaitUntilPlayed(TimeSpan.FromSeconds(5));
    /// </code>
    /// </example>
    public sealed class SaiPlayback : IDisposable {
        private readonly object gate = new();
        private readonly bool keeper;
        private readonly short[] queue;
        private readonly int periodFrames;
        private nint pcm;
        private int head, count;              // queued samples in the ring
        private long committed;               // frames handed to the sender (audio and silence)
        private long audioEnd;                // position just after the last written sample
        private long sent;                    // frames given to the SAI
        private long heardAtLastCheck;        // sent - SAI delay, at lastCheckTicks
        private long lastCheckTicks;
        private long lastPosition;
        private Thread? sender;
        private volatile bool running;
        private volatile Exception? failure;
        private bool disposed;

        /// <summary>The SAI, for example <c>EPM815.Sai.Sai2</c></summary>
        public string Port { get; }

        /// <summary>Frames per second</summary>
        public int SampleRate { get; }

        /// <summary>1 (mono) or 2 (stereo); samples are interleaved</summary>
        public int Channels { get; }

        /// <summary>The SAI's own buffer: audio given to it is heard this much later</summary>
        public TimeSpan Latency { get; }

        /// <summary>How much audio the queue holds; Write waits while it is full</summary>
        public TimeSpan QueueLength { get; }

        /// <summary>True from <see cref="Start"/> to <see cref="Stop"/></summary>
        public bool IsRunning => this.running;

        /// <summary>How many times the SAI ran out of samples (the program could not keep up)</summary>
        public int Underruns { get; private set; }

        /// <summary>
        /// Opens the SAI for playback. <see cref="SaiController.Initialize"/>
        /// must have been called for it.
        /// </summary>
        /// <param name="port">The SAI, for example <c>EPM815.Sai.Sai2</c></param>
        /// <param name="sampleRate">Frames per second. The SAI's own rates (48 kHz, 16 kHz, ...) are sent as they are; others are converted</param>
        /// <param name="channels">1 or 2</param>
        /// <param name="queueLength">Audio the queue can hold (default 10 s)</param>
        /// <param name="latency">The SAI's buffer (default 40 ms): less is heard sooner, more is safer when the program is busy</param>
        public SaiPlayback(string port, int sampleRate = 48000, int channels = 2, TimeSpan? queueLength = null, TimeSpan? latency = null)
            : this(port, sampleRate, channels, false, queueLength, latency) {
        }

        internal SaiPlayback(string port, int sampleRate, int channels, bool keeper, TimeSpan? queueLength = null, TimeSpan? latency = null) {
            ArgumentNullException.ThrowIfNull(port);
            if (sampleRate < 8000 || sampleRate > 192000) {
                throw new ArgumentOutOfRangeException(nameof(sampleRate), sampleRate, "8000 to 192000 Hz");
            }
            if (channels < 1 || channels > 2) {
                throw new ArgumentOutOfRangeException(nameof(channels), channels, "1 or 2");
            }
            var length = queueLength ?? TimeSpan.FromSeconds(10);
            if (length < TimeSpan.FromMilliseconds(10) || length > TimeSpan.FromMinutes(10)) {
                throw new ArgumentOutOfRangeException(nameof(queueLength), length, "10 ms to 10 minutes");
            }

            this.Port = port;
            this.SampleRate = sampleRate;
            this.Channels = channels;
            this.keeper = keeper;
            this.QueueLength = keeper ? TimeSpan.Zero : length;
            this.queue = new short[keeper ? 0 : (int)(length.TotalSeconds * sampleRate) * channels];

            var device = SaiController.GetPlaybackDeviceName(port);
            if (!keeper) {
                SaiClocks.PlaybackOpening(port, sampleRate);
            }
            try {
                this.pcm = Alsa.OpenPcm(port, device, Alsa.StreamPlayback, sampleRate, channels, latency ?? TimeSpan.FromMilliseconds(40));
            }
            catch {
                if (!keeper) {
                    SaiClocks.PlaybackClosed(port, null); // a running recording gets its clocks back
                }
                throw;
            }
            if (Alsa.GetParams(this.pcm, out var bufferFrames, out var periodFrames) < 0 || periodFrames == 0) {
                bufferFrames = (nuint)(sampleRate / 25);
                periodFrames = bufferFrames / 4;
            }
            this.periodFrames = (int)periodFrames;
            this.Latency = TimeSpan.FromSeconds((double)bufferFrames / sampleRate);
            if (!keeper) {
                SaiClocks.PlaybackOpened(port, this);
            }
        }

        /// <summary>Starts sending: queued audio, then silence while nothing is queued. Positions count from here.</summary>
        public void Start() {
            lock (this.gate) {
                this.ThrowIfDisposed();
                if (this.running) {
                    return;
                }
                this.committed = this.sent = this.heardAtLastCheck = this.lastPosition = this.audioEnd = 0;
                this.lastCheckTicks = Stopwatch.GetTimestamp();
                this.failure = null;
                var r = Alsa.Prepare(this.pcm);
                if (r < 0) {
                    throw Alsa.Error($"Cannot start {this.Port} playback", r);
                }
                this.running = true;
                this.sender = new Thread(this.Send) {
                    IsBackground = true,
                    Priority = ThreadPriority.AboveNormal,
                    Name = $"{this.Port} playback",
                };
                this.sender.Start();
            }
        }

        /// <summary>Stops sending at once and empties the queue. The SAI's clocks stop unless something records.</summary>
        public void Stop() {
            Thread? thread;
            lock (this.gate) {
                if (!this.running) {
                    return;
                }
                this.running = false;
                thread = this.sender;
                this.sender = null;
                Monitor.PulseAll(this.gate);
            }
            thread?.Join();
            Alsa.Drop(this.pcm);
            lock (this.gate) {
                this.head = this.count = 0;
            }
        }

        /// <summary>
        /// Queues interleaved samples (a whole number of frames). Waits only
        /// while the queue is full.
        /// </summary>
        /// <returns>The position (frame) at which the first sample will be heard</returns>
        public long Write(ReadOnlySpan<short> samples) {
            if (samples.Length % this.Channels != 0) {
                throw new ArgumentException($"Give whole frames: a multiple of {this.Channels} samples", nameof(samples));
            }
            lock (this.gate) {
                this.ThrowIfDisposed();
                this.ThrowIfFailed();
                var start = this.committed + this.count / this.Channels;
                this.audioEnd = start + samples.Length / this.Channels;
                while (samples.Length > 0) {
                    var free = this.queue.Length - this.count;
                    if (free == 0) {
                        if (!this.running) {
                            throw new InvalidOperationException("The queue is full and playback is not running: call Start");
                        }
                        Monitor.Wait(this.gate);
                        this.ThrowIfDisposed();
                        this.ThrowIfFailed();
                        continue;
                    }
                    var n = Math.Min(free, samples.Length);
                    var tail = (this.head + this.count) % this.queue.Length;
                    var first = Math.Min(n, this.queue.Length - tail);
                    samples[..first].CopyTo(this.queue.AsSpan(tail));
                    samples[first..n].CopyTo(this.queue.AsSpan(0));
                    this.count += n;
                    samples = samples[n..];
                }
                return start;
            }
        }

        /// <summary>Queues 16-bit little-endian PCM bytes (interleaved, whole frames), as many services send audio</summary>
        /// <returns>The position (frame) at which the first sample will be heard</returns>
        public long Write(ReadOnlySpan<byte> pcm16) {
            if (pcm16.Length % 2 != 0) {
                throw new ArgumentException("16-bit samples: an even number of bytes", nameof(pcm16));
            }
            return this.Write(MemoryMarshal.Cast<byte, short>(pcm16));
        }

        /// <summary>Drops the queued audio that has not reached the SAI (at most <see cref="Latency"/> more is heard)</summary>
        public void Clear() {
            lock (this.gate) {
                this.head = this.count = 0;
                this.audioEnd = Math.Min(this.audioEnd, this.committed); // what reached the SAI still plays
                Monitor.PulseAll(this.gate);
            }
        }

        /// <summary>The frame being heard now, counted from <see cref="Start"/></summary>
        public long Position {
            get {
                lock (this.gate) {
                    if (!this.running && this.sent == 0) {
                        return 0;
                    }
                    // The SAI's delay was read after the last write; the time since moves it on
                    var elapsed = Stopwatch.GetElapsedTime(this.lastCheckTicks);
                    var position = this.heardAtLastCheck + (long)(elapsed.TotalSeconds * this.SampleRate);
                    position = Math.Clamp(position, this.lastPosition, this.sent);
                    this.lastPosition = position;
                    return position;
                }
            }
        }

        /// <summary>The position at which audio written now would be heard (after everything queued)</summary>
        public long EndPosition {
            get {
                lock (this.gate) {
                    return Math.Max(this.committed + this.count / this.Channels, this.Position);
                }
            }
        }

        /// <summary>
        /// Written audio not heard yet (in the queue and the SAI's buffer).
        /// Zero once the last written sample has been heard: the silence sent
        /// between writes does not count.
        /// </summary>
        public TimeSpan Pending {
            get {
                long end;
                lock (this.gate) {
                    end = this.audioEnd;
                }
                return TimeSpan.FromSeconds((double)Math.Max(0, end - this.Position) / this.SampleRate);
            }
        }

        /// <summary>Waits until everything written has been heard</summary>
        /// <returns>False if <paramref name="timeout"/> passed first</returns>
        public bool WaitUntilPlayed(TimeSpan timeout) {
            var watch = Stopwatch.StartNew();
            while (true) {
                long end;
                lock (this.gate) {
                    this.ThrowIfFailed();
                    end = this.audioEnd;   // not the silence sent after it
                }
                if (this.Position >= end) {
                    return true;
                }
                if (!this.running || watch.Elapsed >= timeout) {
                    return false;
                }
                Thread.Sleep(5);
            }
        }

        private unsafe void Send() {
            var chunk = new short[this.periodFrames * this.Channels];
            try {
                while (this.running) {
                    lock (this.gate) {
                        var n = Math.Min(this.count, chunk.Length);
                        var first = Math.Min(n, this.queue.Length - this.head);
                        if (n > 0) {
                            this.queue.AsSpan(this.head, first).CopyTo(chunk);
                            this.queue.AsSpan(0, n - first).CopyTo(chunk.AsSpan(first));
                            this.head = (this.head + n) % this.queue.Length;
                            this.count -= n;
                        }
                        chunk.AsSpan(n).Clear();
                        this.committed += this.periodFrames;
                        Monitor.PulseAll(this.gate);
                    }

                    fixed (short* p = chunk) {
                        var done = 0;
                        while (done < this.periodFrames && this.running) {
                            var r = (long)Alsa.WriteInterleaved(this.pcm, p + done * this.Channels, (nuint)(this.periodFrames - done));
                            if (r < 0) {
                                if (r == -Alsa.EPIPE) {
                                    this.Underruns++;
                                }
                                var recovered = Alsa.Recover(this.pcm, (int)r, 1);
                                if (recovered < 0) {
                                    throw Alsa.Error($"{this.Port} playback stopped", recovered);
                                }
                                continue;
                            }
                            done += (int)r;
                        }
                    }

                    var hasDelay = Alsa.Delay(this.pcm, out var delay) == 0;
                    lock (this.gate) {
                        this.sent += this.periodFrames;
                        this.heardAtLastCheck = hasDelay ? this.sent - Math.Max(0, (long)delay) : this.sent - this.periodFrames;
                        this.lastCheckTicks = Stopwatch.GetTimestamp();
                    }
                }
            }
            catch (Exception e) {
                this.failure = e;
                this.running = false;
                lock (this.gate) {
                    Monitor.PulseAll(this.gate);
                }
            }
        }

        private void ThrowIfDisposed() => ObjectDisposedException.ThrowIf(this.disposed, this);

        private void ThrowIfFailed() {
            if (this.failure is { } e) {
                throw new IOException(e.Message, e);
            }
        }

        /// <summary>Stops and closes the SAI's playback. A recording on the same SAI keeps its clocks.</summary>
        public void Dispose() {
            if (this.disposed) {
                return;
            }
            this.Stop();
            lock (this.gate) {
                this.disposed = true;
                Monitor.PulseAll(this.gate);
            }
            Alsa.Close(this.pcm);
            this.pcm = 0;
            if (!this.keeper) {
                SaiClocks.PlaybackClosed(this.Port, this);
            }
        }
    }
}
