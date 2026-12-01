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
        /// stereo, MCLK = 256 x the sample rate. The MA35D1 is the clock
        /// master. One DAI link: full duplex through the on-SoM NAU8822
        /// codec (mono microphone + stereo headphone), so playback and
        /// recording use the same rate.
        /// </para>
        /// <para>
        /// The NAU8822 sits on I2C2 at 0x1A and is driven by the in-kernel
        /// codec driver (not from .NET). <see cref="Initialize"/> brings
        /// I2C2 up on the user's behalf; <see cref="UnInitialize"/> does NOT
        /// tear it back down so other I2C2 devices the user talks to over
        /// <c>I2cController</c> keep working.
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
            /// PK14 (DI, recording). Codec on I2C2 at 0x1A.
            /// </summary>
            public const string I2s0 = "I2S0";

            // One I2S block: its name (the simple-audio-card name, so the ALSA
            // card appears as /proc/asound/<Name>), MMIO base, and the five
            // pins used to connect the block to the on-SoM NAU8822 codec. All
            // five I2S0 pins are MFP function 5 on the MA35D1.
            private record Block(string Name, ulong Address, int Mclk, int Bclk, int Lrck, int Dout, int Din);

            private static readonly Block[] Blocks = {
                new("I2S0", 0x40480000, Gpio.Pin.PN15, Gpio.Pin.PK13, Gpio.Pin.PK12, Gpio.Pin.PK15, Gpio.Pin.PK14),
            };

            private const int Mfp = 0x5;

            // The sound card's drivers. Order matters: codec first (so its
            // DAI is registered before simple-card looks it up), then the
            // I2S CPU driver, then simple-audio-card.
            private const string CodecModule = "snd-soc-nau8822";
            private static readonly string[] CardModules = { "ma35d1-i2s", "snd-soc-simple-card" };

            /// <summary>Connects the I2S block's pins and starts its sound card.</summary>
            /// <param name="port">I2s0</param>
            public static void Initialize(string port) {
                var b = Get(port);

                // The NAU8822 lives on I2C2. Bring the bus up (idempotent: a
                // no-op if the user already called I2cController.Initialize(2)).
                I2c.Initialize(I2c.I2c2);

                var connected = PeripheralPins.Connect(b.Name,
                    new PinFunction(b.Mclk, Mfp),
                    new PinFunction(b.Bclk, Mfp),
                    new PinFunction(b.Lrck, Mfp),
                    new PinFunction(b.Dout, Mfp),
                    new PinFunction(b.Din,  Mfp));
                try {
                    var card = $"/proc/asound/{b.Name}";
                    // A card that is up may be in use (by this program or
                    // another): it is never unbound, which would pull it from
                    // under a running stream and crash the kernel.
                    if (!Directory.Exists(card)) {
                        KernelModules.Load(CodecModule);
                        foreach (var module in CardModules) {
                            KernelModules.Load(module);
                        }
                        if (!WaitForCard(card, 300)) {
                            // The first codec probe can fail (-EIO) before I2C2
                            // settles, and simple-card looks up both DAIs only
                            // once, at its probe. Probe the codec again, then
                            // the card, now that the codec's DAI is registered.
                            RebindCodec();
                            RebindSoundCard();
                            KernelModules.WaitFor(card);
                        }
                    }
                }
                catch {
                    if (connected) {
                        PeripheralPins.Disconnect(b.Name);
                    }
                    throw;
                }
            }

            private static bool WaitForCard(string card, int milliseconds) {
                var deadline = Environment.TickCount64 + milliseconds;
                while (!Directory.Exists(card)) {
                    if (Environment.TickCount64 > deadline) {
                        return false;
                    }
                    Thread.Sleep(10);
                }
                return true;
            }

            private static void RebindCodec() {
                const string device = "2-001a";
                const string driverPath = "/sys/bus/i2c/drivers/nau8822";
                if (!Directory.Exists(driverPath)) {
                    return;     // module not loaded; nothing to rebind
                }
                try {
                    File.WriteAllText($"{driverPath}/unbind", device);
                }
                catch (IOException) {
                    // Not currently bound (first-boot codec probe may or may
                    // not have landed): bind alone is enough.
                }
                Thread.Sleep(20);
                try {
                    File.WriteAllText($"{driverPath}/bind", device);
                }
                catch (IOException) {
                    // Already bound by the time we got here; WaitFor will
                    // confirm the card appeared.
                }
            }

            // simple-audio-card binds the i2s0 CPU DAI to the nau8822 codec DAI
            // once, at its own probe. If the codec DAI was not registered at
            // that moment, no amount of modprobing simple-card again gets it to
            // retry. Rebinding the "sound" platform device to the asoc-simple-card
            // driver re-triggers its probe with the DAIs now in place.
            private static void RebindSoundCard() {
                const string device = "sound";
                const string driverPath = "/sys/bus/platform/drivers/asoc-simple-card";
                if (!Directory.Exists(driverPath)) {
                    return;
                }
                try {
                    File.WriteAllText($"{driverPath}/unbind", device);
                }
                catch (IOException) {
                    // May not have bound on first try; the bind below will
                    // produce the card.
                }
                Thread.Sleep(20);
                try {
                    File.WriteAllText($"{driverPath}/bind", device);
                }
                catch (IOException) {
                    // Already bound; WaitFor will confirm the card appeared.
                }
            }

            /// <summary>Gives the I2S block's pins back, as they were before <see cref="Initialize"/>.
            /// I2C2 is left initialized; call <c>I2cController.UnInitialize</c> on it separately.</summary>
            public static void UnInitialize(string port) => PeripheralPins.Disconnect(Get(port).Name);

            /// <summary>The ALSA device that plays on the I2S block.</summary>
            public static string GetPlaybackDeviceName(string port) => $"plughw:{Get(port).Name},0";

            /// <summary>The ALSA device that records from the I2S block (same card and device as playback: the NAU8822 is full-duplex).</summary>
            public static string GetRecordingDeviceName(string port) => $"plughw:{Get(port).Name},0";

            // The on-SoM NAU8822's controls: the headphone and speaker outputs,
            // set together from one volume, and the microphone's PGA.
            private static readonly string[] OutputControls = { "Headphone", "Speaker" };
            private const string MicrophoneControl = "PGA";

            /// <summary>Sets the NAU8822's output volume (headphone and speaker), 0 to 100 %.</summary>
            public static void SetVolume(string port, int percent) {
                var card = Card(port);
                if (percent < 0 || percent > 100) {
                    throw new ArgumentOutOfRangeException(nameof(percent), percent, "0 to 100");
                }
                foreach (var control in OutputControls) {
                    Libendpoint.Check(Libendpoint.MixerSetPercent(card, control, 0, percent));
                }
            }

            /// <summary>The NAU8822's output volume, 0 to 100 %.</summary>
            public static int GetVolume(string port) {
                Libendpoint.Check(Libendpoint.MixerGetPercent(Card(port), OutputControls[0], 0, out var percent));
                return percent;
            }

            /// <summary>Sets the NAU8822's microphone gain (PGA), -12 to +35.25 dB in 0.75 dB steps.</summary>
            public static void SetMicrophoneGainDb(string port, double decibels) =>
                Libendpoint.Check(Libendpoint.MixerSetDecibels(Card(port), MicrophoneControl, 1, decibels));

            // The block's sound card, which Initialize starts
            private static string Card(string port) {
                var name = Get(port).Name;
                if (!Directory.Exists($"/proc/asound/{name}")) {
                    throw new InvalidOperationException($"{name} has no sound card: call SaiController.Initialize({name}) first");
                }
                return name;
            }

            private static Block Get(string port) =>
                Array.Find(Blocks, b => b.Name == port)
                ?? throw new ArgumentException($"There is no I2S \"{port}\": use EPN256.Sai.I2s0", nameof(port));
        }
    }
}
