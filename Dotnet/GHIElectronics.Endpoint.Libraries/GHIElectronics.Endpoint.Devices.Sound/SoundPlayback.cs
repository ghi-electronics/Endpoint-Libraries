using System.Runtime.InteropServices;
using GHIElectronics.Endpoint.Core.Internal;

namespace GHIElectronics.Endpoint.Devices.Sound {
    /// <summary>
    /// Plays live audio on a sound card, such as a USB one: 16-bit samples,
    /// written as they come.
    /// </summary>
    /// <remarks>
    /// <para>
    /// <see cref="Write(ReadOnlySpan{short})"/> queues samples and returns at
    /// once (it waits only while the queue is full). From <see cref="Start"/>
    /// until <see cref="Stop"/> the card plays without a break: queued samples,
    /// or silence while the queue is empty, so there are no clicks when the
    /// program is late.
    /// </para>
    /// <para>
    /// Positions are counted in frames (one sample per channel) from
    /// <see cref="Start"/>. <see cref="Write(ReadOnlySpan{short})"/> returns the
    /// position at which the written audio will be heard and
    /// <see cref="Position"/> is the frame being heard now, so a program can
    /// show something exactly when it is heard. <see cref="Clear"/> drops what
    /// is queued (to stop speaking at once).
    /// </para>
    /// <para>
    /// Samples are interleaved (left, right, left, ...). For WAV and MP3 files
    /// use .NET IoT's <c>SoundDevice</c> with the same device name. The same
    /// class as Python's and C++'s SoundPlayback.
    /// </para>
    /// </remarks>
    /// <example>
    /// <code>
    /// // deviceName: the DeviceName of the sound card's UsbHostController event, for example "hw:1"
    /// using var playback = new SoundPlayback(deviceName, sampleRate: 48000, channels: 2);
    /// playback.Start();
    /// long heardAt = playback.Write(samples);   // queued; heard when Position reaches heardAt
    /// playback.WaitUntilPlayed(TimeSpan.FromSeconds(5));
    /// </code>
    /// </example>
    public sealed unsafe class SoundPlayback : IDisposable {
        private nint handle;

        /// <summary>The sound card, as given</summary>
        public string DeviceName { get; }

        /// <summary>Frames per second</summary>
        public int SampleRate { get; }

        /// <summary>1 (mono) or 2 (stereo); samples are interleaved</summary>
        public int Channels { get; }

        /// <summary>The card's own buffer: audio given to it is heard this much later</summary>
        public TimeSpan Latency { get; }

        /// <summary>How much audio the queue holds; Write waits while it is full</summary>
        public TimeSpan QueueLength { get; }

        /// <summary>True from <see cref="Start"/> to <see cref="Stop"/></summary>
        public bool IsRunning => this.State().Running;

        /// <summary>How many times the card ran out of samples (the program could not keep up)</summary>
        public int Underruns => this.State().Underruns;

        /// <summary>
        /// The card's own playback volume, 0 to 100 % (its first playback volume
        /// control, as amixer's %). The card keeps it until it is unplugged or the board restarts.
        /// </summary>
        public int Volume {
            get {
                _ = this.Handle;
                Libendpoint.Check(Libendpoint.SoundCardGetVolume(this.DeviceName, 0, out var percent));
                return percent;
            }
            set {
                _ = this.Handle;
                Libendpoint.Check(Libendpoint.SoundCardSetVolume(this.DeviceName, 0, value));
            }
        }

        /// <summary>Opens the sound card for playback.</summary>
        /// <param name="deviceName">"hw:1" (the DeviceName of its UsbHostController event) or another ALSA name</param>
        /// <param name="sampleRate">Frames per second; what the card does not take itself is converted</param>
        /// <param name="channels">1 or 2</param>
        /// <param name="queueLength">Audio the queue can hold (default 10 s)</param>
        /// <param name="latency">The card's buffer (default 40 ms): less is heard sooner, more is safer when the program is busy</param>
        public SoundPlayback(string deviceName, int sampleRate = 48000, int channels = 2, TimeSpan? queueLength = null, TimeSpan? latency = null) {
            ArgumentNullException.ThrowIfNull(deviceName);
            var length = queueLength ?? TimeSpan.FromSeconds(10);
            Libendpoint.Check(Libendpoint.SoundPlaybackCreate(deviceName, sampleRate, channels, length.TotalSeconds,
                (latency ?? TimeSpan.FromMilliseconds(40)).TotalSeconds, out this.handle, out var actual));
            this.DeviceName = deviceName;
            this.SampleRate = sampleRate;
            this.Channels = channels;
            this.QueueLength = length;
            this.Latency = TimeSpan.FromSeconds(actual);
        }

        /// <summary>Starts playing: queued audio, then silence while nothing is queued. Positions count from here.</summary>
        public void Start() => Libendpoint.Check(Libendpoint.SoundPlaybackStart(this.Handle));

        /// <summary>Stops playing at once and empties the queue</summary>
        public void Stop() => Libendpoint.Check(Libendpoint.SoundPlaybackStop(this.Handle));

        /// <summary>
        /// Queues interleaved samples (a whole number of frames). Waits only
        /// while the queue is full.
        /// </summary>
        /// <returns>The position (frame) at which the first sample will be heard</returns>
        public long Write(ReadOnlySpan<short> samples) {
            long position;
            fixed (short* p = samples) {
                Libendpoint.Check(Libendpoint.SoundPlaybackWrite(this.Handle, p, samples.Length, out position));
            }
            return position;
        }

        /// <summary>Queues 16-bit little-endian PCM bytes (interleaved, whole frames), as many services send audio</summary>
        /// <returns>The position (frame) at which the first sample will be heard</returns>
        public long Write(ReadOnlySpan<byte> pcm16) {
            if (pcm16.Length % 2 != 0) {
                throw new ArgumentException("16-bit samples: an even number of bytes", nameof(pcm16));
            }
            return this.Write(MemoryMarshal.Cast<byte, short>(pcm16));
        }

        /// <summary>Drops the queued audio that has not reached the card (at most <see cref="Latency"/> more is heard)</summary>
        public void Clear() => Libendpoint.Check(Libendpoint.SoundPlaybackClear(this.Handle));

        /// <summary>The frame being heard now, counted from <see cref="Start"/></summary>
        public long Position {
            get {
                Libendpoint.Check(Libendpoint.SoundPlaybackPosition(this.Handle, out var position));
                return position;
            }
        }

        /// <summary>The position at which audio written now would be heard (after everything queued)</summary>
        public long EndPosition {
            get {
                Libendpoint.Check(Libendpoint.SoundPlaybackEndPosition(this.Handle, out var position));
                return position;
            }
        }

        /// <summary>
        /// Written audio not heard yet (in the queue and the card's buffer).
        /// Zero once the last written sample has been heard: the silence sent
        /// between writes does not count.
        /// </summary>
        public TimeSpan Pending {
            get {
                Libendpoint.Check(Libendpoint.SoundPlaybackPending(this.Handle, out var seconds));
                return TimeSpan.FromSeconds(seconds);
            }
        }

        /// <summary>Waits until everything written has been heard</summary>
        /// <returns>False if <paramref name="timeout"/> passed first</returns>
        public bool WaitUntilPlayed(TimeSpan timeout) {
            Libendpoint.Check(Libendpoint.SoundPlaybackWaitUntilPlayed(this.Handle, timeout.TotalSeconds, out var played));
            return played != 0;
        }

        private (bool Running, int Underruns) State() {
            Libendpoint.Check(Libendpoint.SoundPlaybackState(this.Handle, out var running, out var underruns));
            return (running != 0, underruns);
        }

        private nint Handle {
            get {
                ObjectDisposedException.ThrowIf(this.handle == 0, this);
                return this.handle;
            }
        }

        /// <summary>Stops and closes the card's playback</summary>
        public void Dispose() {
            var h = this.handle;
            if (h == 0) {
                return;
            }
            this.handle = 0;
            Libendpoint.Check(Libendpoint.SoundPlaybackDispose(h));
        }
    }
}
