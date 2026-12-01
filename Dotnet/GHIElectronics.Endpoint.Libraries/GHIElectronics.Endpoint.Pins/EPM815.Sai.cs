using GHIElectronics.Endpoint.Core.Internal;

namespace GHIElectronics.Endpoint.Pins {
    public static partial class EPM815 {
        /// <summary>
        /// The SAIs (serial audio interfaces: I2S and TDM) bundled with EPM815.
        /// <see cref="Initialize"/> connects an SAI's pins and starts its sound
        /// card; then play and record with .NET IoT's <c>SoundDevice</c> (WAV
        /// files) or <c>SaiPlayback</c> / <c>SaiRecording</c> from
        /// <c>GHIElectronics.Endpoint.Devices.Sai</c> (live audio).
        /// </summary>
        /// <remarks>
        /// Frame format, set by the firmware: I2S style, 4 slots of 16 bits
        /// per frame (the frame clock is high for slots 0-1 and low for slots
        /// 2-3), the board is the clock master and sends MCLK = 256 x the
        /// sample rate. Playback sends slots 0-1, recording takes slots 0-1;
        /// 16-bit samples, 1 or 2 channels, standard rates from 8 to 96 kHz
        /// (48 kHz: MCLK 12.288 MHz, bit clock 3.072 MHz). Recording runs on
        /// the playback clocks, so playback and recording use the same rate.
        /// </remarks>
        /// <example>
        /// <code>
        /// SaiController.Initialize(EPM815.Sai.I2s2);
        /// using var playback = new SaiPlayback(EPM815.Sai.I2s2, sampleRate: 48000, channels: 2);
        /// playback.Start();
        /// playback.Write(samples);
        /// </code>
        /// </example>
        public static class Sai {
            /// <summary>
            /// I2S2 (ST's SAI2 block): PE0 (MCLK), PD13 (SCK, bit clock),
            /// PD12 (FS, frame clock), PD11 (SD A, data out: playback),
            /// PF11 (SD B, data in: recording). Shares PD12/PD13 with I2C1
            /// and PE0 with UART8.
            /// </summary>
            public const string I2s2 = "I2S2";

            // An SAI block: sub-block A plays and makes the clocks, sub-block B
            // records on A's clocks. The sound card has the block's name (the
            // firmware's simple-audio-card name): device 0 plays, device 1 records.
            private record Block(string Name, ulong Address, int Mclk, int Sck, int Fs, int SdA, int SdB);

            private static readonly Block[] Blocks = {
                new("I2S2", 0x4400B000, Gpio.Pin.PE0, Gpio.Pin.PD13, Gpio.Pin.PD12, Gpio.Pin.PD11, Gpio.Pin.PF11),
            };

            private const int Alternate = 10;

            // The board has no udev: the card's drivers are loaded by name.
            // The SAI drivers need the card's codec stubs before the card can start.
            private static readonly string[] Modules = {
                "snd-soc-stm32-sai", "snd-soc-stm32-sai-sub", "snd-soc-spdif-tx", "snd-soc-spdif-rx", "snd-soc-simple-card",
            };

            /// <summary>Connects the SAI's pins and starts its sound card</summary>
            /// <param name="port">I2s2</param>
            public static void Initialize(string port) {
                var b = Get(port);
                if (!Directory.Exists($"/proc/device-tree/soc/sai@{b.Address:x}")) {
                    throw new InvalidOperationException($"This firmware has no {b.Name}: update the board's firmware");
                }

                // Low speed edges on every pin, as ST's own boards (slew-rate 0),
                // MCLK (12.288 MHz at 48 kHz) included. Faster edges couple into
                // nearby wires: with medium edges on jumper wires, most I2C
                // transfers to the codec failed while audio ran (38 of 200 OK;
                // 200 of 200 with low edges).
                var connected = PeripheralPins.Connect(b.Name,
                    new PinFunction(b.Mclk, Alternate),
                    new PinFunction(b.Sck, Alternate),
                    new PinFunction(b.Fs, Alternate),
                    new PinFunction(b.SdA, Alternate),
                    new PinFunction(b.SdB, Alternate));
                try {
                    foreach (var module in Modules) {
                        KernelModules.Load(module);
                    }
                    KernelModules.WaitFor($"/proc/asound/{b.Name}");
                }
                catch {
                    if (connected) {
                        PeripheralPins.Disconnect(b.Name);
                    }
                    throw;
                }
            }

            /// <summary>Gives the SAI's pins back, as they were before Initialize</summary>
            public static void UnInitialize(string port) => PeripheralPins.Disconnect(Get(port).Name);

            /// <summary>The ALSA device that plays on the SAI (converts any format to the SAI's)</summary>
            public static string GetPlaybackDeviceName(string port) => $"plughw:{Get(port).Name},0";

            /// <summary>The ALSA device that records from the SAI</summary>
            public static string GetRecordingDeviceName(string port) => $"plughw:{Get(port).Name},1";

            /// <summary>
            /// Not on EPM815: the SAI's codec is not part of the board. Set the
            /// volume with the codec's own driver (for example ES8311Controller.Volume).
            /// </summary>
            public static void SetVolume(string port, int percent) => throw NoCodec(port);

            /// <summary>Not on EPM815: read the volume from the codec's own driver.</summary>
            public static int GetVolume(string port) => throw NoCodec(port);

            /// <summary>
            /// Not on EPM815: set the microphone gain with the codec's own driver
            /// (for example ES8311Controller.SetMicrophoneGainDb or ES7210Controller.SetGainDb).
            /// </summary>
            public static void SetMicrophoneGainDb(string port, double decibels) => throw NoCodec(port);

            private static NotSupportedException NoCodec(string port) =>
                new($"{Get(port).Name} has no codec of its own: set volume and gain with the codec's driver (for example ES8311Controller)");

            private static Block Get(string port) =>
                Array.Find(Blocks, b => b.Name == port)
                ?? throw new ArgumentException($"There is no SAI \"{port}\": use EPM815.Sai.I2s2", nameof(port));
        }
    }
}
