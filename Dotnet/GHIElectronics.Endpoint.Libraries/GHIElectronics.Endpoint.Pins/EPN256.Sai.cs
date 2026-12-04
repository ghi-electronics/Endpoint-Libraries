using GHIElectronics.Endpoint.Core.Internal;

namespace GHIElectronics.Endpoint.Pins {
    public static partial class EPN256 {
        /// <summary>
        /// The I2S blocks bundled with EPN256 (MA35D1).
        /// <see cref="Initialize"/> connects an I2S block's pins and starts its
        /// sound card; then play and record with .NET IoT's <c>SoundDevice</c>
        /// (WAV files) or <c>SaiPlayback</c> / <c>SaiRecording</c> from
        /// <c>GHIElectronics.Endpoint.Devices.Sai</c> (live audio).
        /// </summary>
        /// <remarks>
        /// <para>
        /// Frame format set by the firmware: standard I2S, 16-bit samples,
        /// stereo. The MA35D1 is the clock master and sends MCLK = 256 x the
        /// sample rate (within 2 %). Playback and recording share the block's
        /// clocks, so they use the same rate.
        /// </para>
        /// <para>
        /// The board's NAU8822 codec (headphone, speaker and microphone, on
        /// I2C2 at 0x1A) is a chip of its own, not part of the MA35D1: set it
        /// up with its driver, <c>NAU8822Controller</c> from
        /// <c>GHIElectronics.Endpoint.Drivers.Nuvoton.NAU8822</c>, as an
        /// EPM815 program sets up its ES8311. Its volume and microphone gain
        /// are there too.
        /// </para>
        /// </remarks>
        /// <example>
        /// <code>
        /// SaiController.Initialize(EPN256.Sai.I2s0);
        /// using var playback = new SaiPlayback(EPN256.Sai.I2s0, sampleRate: 48000, channels: 2);
        /// playback.Start();
        /// playback.Write(samples);
        /// </code>
        /// </example>
        public static class Sai {
            /// <summary>
            /// I2S0: PN15 (MCLK), PK13 (BCLK), PK12 (LRCK/WS), PK15 (DO, playback),
            /// PK14 (DI, recording). The board's NAU8822 codec is wired to it.
            /// </summary>
            public const string I2s0 = "I2S0";

            // One I2S block: its name (the simple-audio-card name, so the ALSA
            // card appears as /proc/asound/<Name>), MMIO base, and its five
            // pins. All five I2S0 pins are MFP function 5 on the MA35D1.
            private record Block(string Name, ulong Address, int Mclk, int Bclk, int Lrck, int Dout, int Din);

            private static readonly Block[] Blocks = {
                new("I2S0", 0x40480000, Gpio.Pin.PN15, Gpio.Pin.PK13, Gpio.Pin.PK12, Gpio.Pin.PK15, Gpio.Pin.PK14),
            };

            private const int Mfp = 0x5;

            // The board has no udev: the card's drivers are loaded by name. The
            // S/PDIF stubs stand in for a codec, so ALSA has a card.
            private static readonly string[] Modules = {
                "ma35d1-i2s", "snd-soc-spdif-tx", "snd-soc-spdif-rx", "snd-soc-simple-card",
            };

            /// <summary>Connects the I2S block's pins and starts its sound card.</summary>
            /// <param name="port">I2s0</param>
            public static void Initialize(string port) {
                var b = Get(port);
                // Firmware that drove the NAU8822 from the kernel has no stub
                // codecs: its card would never appear
                if (!Directory.Exists("/proc/device-tree/i2s0-codec-out")) {
                    throw new InvalidOperationException($"This firmware has no {b.Name} for SaiController: update the board's firmware");
                }
                var connected = PeripheralPins.Connect(b.Name,
                    new PinFunction(b.Mclk, Mfp),
                    new PinFunction(b.Bclk, Mfp),
                    new PinFunction(b.Lrck, Mfp),
                    new PinFunction(b.Dout, Mfp),
                    new PinFunction(b.Din,  Mfp));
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

            /// <summary>Gives the I2S block's pins back, as they were before <see cref="Initialize"/>.</summary>
            public static void UnInitialize(string port) => PeripheralPins.Disconnect(Get(port).Name);

            /// <summary>The ALSA device that plays on the I2S block (converts any format to the block's)</summary>
            public static string GetPlaybackDeviceName(string port) => $"plughw:{Get(port).Name},0";

            /// <summary>The ALSA device that records from the I2S block</summary>
            public static string GetRecordingDeviceName(string port) => $"plughw:{Get(port).Name},1";

            private static Block Get(string port) =>
                Array.Find(Blocks, b => b.Name == port)
                ?? throw new ArgumentException($"There is no I2S \"{port}\": use EPN256.Sai.I2s0", nameof(port));
        }
    }
}
