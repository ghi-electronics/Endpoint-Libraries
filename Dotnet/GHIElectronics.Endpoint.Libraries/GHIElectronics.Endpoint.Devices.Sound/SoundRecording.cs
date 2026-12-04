using System.Runtime.InteropServices;
using GHIElectronics.Endpoint.Core.Internal;

namespace GHIElectronics.Endpoint.Devices.Sound {
    /// <summary>
    /// Records live audio from a sound card, such as a USB one: 16-bit
    /// samples, read as they come.
    /// </summary>
    /// <remarks>
    /// Samples are interleaved (channel 0, channel 1, channel 0, ...). For WAV
    /// files use .NET IoT's <c>SoundDevice</c> with the same device name. The
    /// same class as Python's and C++'s SoundRecording.
    /// </remarks>
    /// <example>
    /// <code>
    /// // deviceName: the DeviceName of the sound card's UsbHostController event, for example "hw:1"
    /// using var recording = new SoundRecording(deviceName, sampleRate: 16000, channels: 1);
    /// recording.Start();
    /// var buffer = new short[160];          // 10 ms
    /// while (true) {
    ///     recording.Read(buffer);
    /// }
    /// </code>
    /// </example>
    public sealed unsafe class SoundRecording : IDisposable {
        private nint handle;

        /// <summary>The sound card, as given</summary>
        public string DeviceName { get; }

        /// <summary>Frames per second</summary>
        public int SampleRate { get; }

        /// <summary>1 or 2; samples are interleaved</summary>
        public int Channels { get; }

        /// <summary>The card's buffer: Read must be called at least this often</summary>
        public TimeSpan Latency { get; }

        /// <summary>True from <see cref="Start"/> to <see cref="Stop"/></summary>
        public bool IsRunning => this.State().Running;

        /// <summary>How many times samples were lost because Read was not called soon enough</summary>
        public int Overruns => this.State().Overruns;

        /// <summary>
        /// The card's own recording volume (the microphone's gain), 0 to 100 % (its
        /// first recording volume control, as amixer's %). The card keeps it until
        /// it is unplugged or the board restarts.
        /// </summary>
        public int Volume {
            get {
                _ = this.Handle;
                Libendpoint.Check(Libendpoint.SoundCardGetVolume(this.DeviceName, 1, out var percent));
                return percent;
            }
            set {
                _ = this.Handle;
                Libendpoint.Check(Libendpoint.SoundCardSetVolume(this.DeviceName, 1, value));
            }
        }

        /// <summary>Opens the sound card for recording.</summary>
        /// <param name="deviceName">"hw:1" (the DeviceName of its UsbHostController event) or another ALSA name</param>
        /// <param name="sampleRate">Frames per second; what the card does not give itself is converted</param>
        /// <param name="channels">1 or 2</param>
        /// <param name="latency">The card's buffer (default 100 ms): Read must keep up with it</param>
        public SoundRecording(string deviceName, int sampleRate = 48000, int channels = 2, TimeSpan? latency = null) {
            ArgumentNullException.ThrowIfNull(deviceName);
            Libendpoint.Check(Libendpoint.SoundRecordingCreate(deviceName, sampleRate, channels,
                (latency ?? TimeSpan.FromMilliseconds(100)).TotalSeconds, out this.handle, out var actual));
            this.DeviceName = deviceName;
            this.SampleRate = sampleRate;
            this.Channels = channels;
            this.Latency = TimeSpan.FromSeconds(actual);
        }

        /// <summary>Starts recording</summary>
        public void Start() => Libendpoint.Check(Libendpoint.SoundRecordingStart(this.Handle));

        /// <summary>Stops recording; samples not read yet are dropped</summary>
        public void Stop() => Libendpoint.Check(Libendpoint.SoundRecordingStop(this.Handle));

        /// <summary>
        /// Fills <paramref name="samples"/> with interleaved samples (a whole
        /// number of frames), waiting for them as needed.
        /// </summary>
        /// <returns>The number of samples read: all of them</returns>
        /// <exception cref="TimeoutException">No audio came for a second (the card was unplugged)</exception>
        public int Read(Span<short> samples) {
            fixed (short* p = samples) {
                Libendpoint.Check(Libendpoint.SoundRecordingRead(this.Handle, p, samples.Length));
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

        private (bool Running, int Overruns) State() {
            Libendpoint.Check(Libendpoint.SoundRecordingState(this.Handle, out var running, out var overruns));
            return (running != 0, overruns);
        }

        private nint Handle {
            get {
                ObjectDisposedException.ThrowIf(this.handle == 0, this);
                return this.handle;
            }
        }

        /// <summary>Stops and closes the card's recording</summary>
        public void Dispose() {
            var h = this.handle;
            if (h == 0) {
                return;
            }
            this.handle = 0;
            Libendpoint.Check(Libendpoint.SoundRecordingDispose(h));
        }
    }
}
