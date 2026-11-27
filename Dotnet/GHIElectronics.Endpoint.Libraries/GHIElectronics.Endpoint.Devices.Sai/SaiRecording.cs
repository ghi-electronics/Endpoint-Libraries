using System.Runtime.InteropServices;
using GHIElectronics.Endpoint.Core;

namespace GHIElectronics.Endpoint.Devices.Sai {
    /// <summary>
    /// Records live audio from an SAI: 16-bit samples, read as they come.
    /// </summary>
    /// <remarks>
    /// <para>
    /// On an SAI whose recording runs on the playback clocks (EPM815's SAI2),
    /// <see cref="Start"/> keeps the clocks running: if this program has no
    /// <see cref="SaiPlayback"/> on the SAI, one is started that sends silence,
    /// and it gives way when the program opens its own. Playback and
    /// recording then must use the same sample rate.
    /// </para>
    /// <para>
    /// Samples are interleaved (channel 0, channel 1, channel 0, ...). For
    /// WAV files use .NET IoT's <c>SoundDevice</c> with
    /// <see cref="SaiController.GetRecordingDeviceName"/>.
    /// </para>
    /// </remarks>
    /// <example>
    /// <code>
    /// SaiController.Initialize(EPM815.Sai.Sai2);
    /// using var recording = new SaiRecording(EPM815.Sai.Sai2, sampleRate: 48000, channels: 2);
    /// recording.Start();
    /// var buffer = new short[480 * 2];          // 10 ms
    /// while (true) {
    ///     recording.Read(buffer);
    ///     // buffer[0], buffer[2], ...: channel 0; buffer[1], buffer[3], ...: channel 1
    /// }
    /// </code>
    /// </example>
    public sealed class SaiRecording : IDisposable {
        private nint pcm;
        private bool running;
        private bool disposed;

        /// <summary>The SAI, for example <c>EPM815.Sai.Sai2</c></summary>
        public string Port { get; }

        /// <summary>Frames per second</summary>
        public int SampleRate { get; }

        /// <summary>1 or 2; samples are interleaved</summary>
        public int Channels { get; }

        /// <summary>The SAI's buffer: Read must be called at least this often</summary>
        public TimeSpan Latency { get; }

        /// <summary>True from <see cref="Start"/> to <see cref="Stop"/></summary>
        public bool IsRunning => this.running;

        /// <summary>How many times samples were lost because Read was not called soon enough</summary>
        public int Overruns { get; private set; }

        /// <summary>
        /// Opens the SAI for recording. <see cref="SaiController.Initialize"/>
        /// must have been called for it.
        /// </summary>
        /// <param name="port">The SAI, for example <c>EPM815.Sai.Sai2</c></param>
        /// <param name="sampleRate">Frames per second. The SAI's own rates (48 kHz, 16 kHz, ...) come as they are; others are converted</param>
        /// <param name="channels">1 or 2</param>
        /// <param name="latency">The SAI's buffer (default 100 ms): Read must keep up with it</param>
        public SaiRecording(string port, int sampleRate = 48000, int channels = 2, TimeSpan? latency = null) {
            ArgumentNullException.ThrowIfNull(port);
            if (sampleRate < 8000 || sampleRate > 192000) {
                throw new ArgumentOutOfRangeException(nameof(sampleRate), sampleRate, "8000 to 192000 Hz");
            }
            if (channels < 1 || channels > 2) {
                throw new ArgumentOutOfRangeException(nameof(channels), channels, "1 or 2");
            }
            this.Port = port;
            this.SampleRate = sampleRate;
            this.Channels = channels;
            var device = SaiController.GetRecordingDeviceName(port);
            this.pcm = Alsa.OpenPcm(port, device, Alsa.StreamCapture, sampleRate, channels, latency ?? TimeSpan.FromMilliseconds(100));
            this.Latency = Alsa.GetParams(this.pcm, out var bufferFrames, out _) == 0
                ? TimeSpan.FromSeconds((double)bufferFrames / sampleRate)
                : latency ?? TimeSpan.FromMilliseconds(100);
        }

        /// <summary>Starts recording (and the SAI's clocks, if nothing plays)</summary>
        public void Start() {
            ObjectDisposedException.ThrowIf(this.disposed, this);
            if (this.running) {
                return;
            }
            SaiClocks.RecordingStarting(this.Port, this.SampleRate);
            var r = Alsa.Prepare(this.pcm);
            if (r >= 0) {
                r = Alsa.Start(this.pcm);
            }
            if (r < 0) {
                SaiClocks.RecordingStopped(this.Port);
                throw Alsa.Error($"Cannot start {this.Port} recording", r);
            }
            this.running = true;
        }

        /// <summary>Stops recording; samples not read yet are dropped</summary>
        public void Stop() {
            if (!this.running) {
                return;
            }
            this.running = false;
            Alsa.Drop(this.pcm);
            SaiClocks.RecordingStopped(this.Port);
        }

        /// <summary>
        /// Fills <paramref name="samples"/> with interleaved samples (a whole
        /// number of frames), waiting for them as needed.
        /// </summary>
        /// <returns>The number of samples read: all of them</returns>
        /// <exception cref="TimeoutException">No audio came for a second (the SAI's clocks do not run)</exception>
        public unsafe int Read(Span<short> samples) {
            ObjectDisposedException.ThrowIf(this.disposed, this);
            if (!this.running) {
                throw new InvalidOperationException("Call Start first");
            }
            if (samples.Length % this.Channels != 0) {
                throw new ArgumentException($"Give whole frames: a multiple of {this.Channels} samples", nameof(samples));
            }
            var frames = samples.Length / this.Channels;
            var done = 0;
            fixed (short* p = samples) {
                while (done < frames) {
                    var ready = Alsa.Wait(this.pcm, 1000);
                    if (ready == 0) {
                        throw new TimeoutException($"No audio from {this.Port} for 1 s: its clocks do not run");
                    }
                    var r = ready < 0 ? ready : (long)Alsa.ReadInterleaved(this.pcm, p + done * this.Channels, (nuint)(frames - done));
                    if (r < 0) {
                        if (r == -Alsa.EPIPE) {
                            this.Overruns++;
                        }
                        var recovered = Alsa.Recover(this.pcm, (int)r, 1);
                        if (recovered < 0) {
                            throw Alsa.Error($"{this.Port} recording stopped", recovered);
                        }
                        Alsa.Start(this.pcm);
                        continue;
                    }
                    done += (int)r;
                }
            }
            return samples.Length;
        }

        /// <summary>Fills <paramref name="pcm16"/> with 16-bit little-endian PCM bytes (interleaved, whole frames)</summary>
        /// <returns>The number of bytes read: all of them</returns>
        public int Read(Span<byte> pcm16) {
            if (pcm16.Length % 2 != 0) {
                throw new ArgumentException("16-bit samples: an even number of bytes", nameof(pcm16));
            }
            return this.Read(MemoryMarshal.Cast<byte, short>(pcm16)) * 2;
        }

        /// <summary>Stops and closes the SAI's recording</summary>
        public void Dispose() {
            if (this.disposed) {
                return;
            }
            this.Stop();
            this.disposed = true;
            Alsa.Close(this.pcm);
            this.pcm = 0;
        }
    }
}
