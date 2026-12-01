namespace GHIElectronics.Endpoint.Core {
    /// <summary>
    /// Entry point for SAI (serial audio interface: I2S and TDM) setup. Call
    /// once before playing or recording on the SAI: it connects the SAI's pins
    /// and makes its sound card appear. Until then the pins are free.
    /// </summary>
    /// <remarks>
    /// The SAI is a normal Linux sound card, so .NET IoT's <c>SoundDevice</c>
    /// (<c>Iot.Device.Media</c>) plays and records WAV files on it: give it
    /// <see cref="GetPlaybackDeviceName"/> and <see cref="GetRecordingDeviceName"/>.
    /// For live audio (a stream of samples, with low latency), use
    /// <c>SaiPlayback</c> and <c>SaiRecording</c> from the
    /// <c>GHIElectronics.Endpoint.Devices.Sai</c> package.
    ///
    /// The frame format is set by the firmware (the board's <c>Sai</c> class
    /// tells it, for example <c>EPM815.Sai</c>); the sample rate and channel
    /// count are chosen when playback or recording starts.
    /// </remarks>
    /// <example>
    /// <code>
    /// SaiController.Initialize(EPM815.Sai.I2s2);
    /// using var sound = SoundDevice.Create(new SoundConnectionSettings {
    ///     PlaybackDeviceName = SaiController.GetPlaybackDeviceName(EPM815.Sai.I2s2),
    ///     RecordingDeviceName = SaiController.GetRecordingDeviceName(EPM815.Sai.I2s2),
    /// });
    /// sound.Play("/data/hello.wav");
    /// </code>
    /// </example>
    public static class SaiController {
        /// <summary>
        /// Connects the SAI's pins and starts its sound card. Only the SAI's
        /// own pins are claimed: a pin already used by another peripheral
        /// (for example an I2C bus on the same pins) makes this throw.
        /// </summary>
        /// <param name="port">An SAI constant (for example <c>EPM815.Sai.I2s2</c>).</param>
        public static void Initialize(string port) =>
            BoardSupport.Current.SaiInitialize(port);

        /// <summary>
        /// Gives the SAI's pins back, as they were before <see cref="Initialize"/>.
        /// Stop playback and recording on it first.
        /// </summary>
        public static void UnInitialize(string port) =>
            BoardSupport.Current.SaiUnInitialize(port);

        /// <summary>
        /// The sound device that plays on the SAI, for .NET IoT's
        /// <c>SoundConnectionSettings.PlaybackDeviceName</c>. It converts any
        /// WAV format to what the SAI sends.
        /// </summary>
        public static string GetPlaybackDeviceName(string port) =>
            BoardSupport.Current.SaiGetPlaybackDeviceName(port);

        /// <summary>
        /// The sound device that records from the SAI, for .NET IoT's
        /// <c>SoundConnectionSettings.RecordingDeviceName</c>.
        /// </summary>
        /// <remarks>
        /// On an SAI whose recording runs on the playback clocks (as EPM815's
        /// I2S2), recording only gets data while something plays: use
        /// <c>SaiRecording</c>, which keeps the clocks running by itself, or
        /// play at the same time.
        /// </remarks>
        public static string GetRecordingDeviceName(string port) =>
            BoardSupport.Current.SaiGetRecordingDeviceName(port);

        /// <summary>
        /// Sets the output volume of the codec on the SAI (headphone and speaker),
        /// 0 (off) to 100 %. <see cref="Initialize"/> must have been called.
        /// On an SAI whose codec is not part of the board (EPM815's I2S2), set the
        /// volume with the codec's own driver (for example ES8311Controller.Volume).
        /// </summary>
        /// <param name="port">An SAI constant (for example <c>EPN256.Sai.I2s0</c>).</param>
        /// <param name="percent">0 to 100.</param>
        public static void SetVolume(string port, int percent) =>
            BoardSupport.Current.SaiSetVolume(port, percent);

        /// <summary>The output volume of the codec on the SAI, 0 to 100 %.</summary>
        public static int GetVolume(string port) =>
            BoardSupport.Current.SaiGetVolume(port);

        /// <summary>
        /// Sets the microphone gain of the codec on the SAI, in dB. Values outside
        /// the codec's range are limited to it (EPN256's NAU8822: -12 to +35.25 dB).
        /// <see cref="Initialize"/> must have been called.
        /// </summary>
        public static void SetMicrophoneGainDb(string port, double decibels) =>
            BoardSupport.Current.SaiSetMicrophoneGainDb(port, decibels);
    }
}
