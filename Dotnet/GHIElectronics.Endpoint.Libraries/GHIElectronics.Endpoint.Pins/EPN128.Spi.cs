using System.Diagnostics;
using GHIElectronics.Endpoint.Core.Internal;

namespace GHIElectronics.Endpoint.Pins {
    public static partial class EPN128 {
        /// <summary>
        /// The SPI bus bundled with EPN128 (MA35D0 Chili Pro). Mirrors
        /// <see cref="EPN256.Spi"/>: at boot nothing probes, so the pins stay
        /// free GPIO; <see cref="Initialize"/> brings up the bus, muxes its
        /// four pins and makes <c>/dev/spidev2.0</c> appear. Only SPI2 is on
        /// the Chili Pro headers.
        /// </summary>
        /// <example>
        /// <code>
        /// SpiController.Initialize(EPN128.Spi.Spi2);
        /// using var device = SpiDevice.Create(new SpiConnectionSettings(EPN128.Spi.Spi2, 0) {
        ///     ClockFrequency = 1_000_000,
        /// });
        /// </code>
        /// </example>
        public static class Spi {
            /// <summary>SPI2: PG8 (SS0), PG9 (CLK), PG10 (MOSI), PK4 (MISO); /dev/spidev2.0.
            /// Shares PG8/PG9 with CAN3 and PWM, and PG10/PK4 with UART13; initialize one of them at a time.</summary>
            public const int Spi2 = 2;

            private record Bus(string Name, ulong Address, int Ss, int Clk, int Mosi, int Miso, int Mfp);

            // MFP values are from include/dt-bindings/pinctrl/ma35d1-pinfunc.h (the
            // MA35D0 uses the same pin functions); the MMIO address from ma35d05k.dtsi.
            private static readonly Dictionary<int, Bus> Buses = new() {
                [Spi2] = new("SPI2", 0x40620000, Gpio.Pin.PG8, Gpio.Pin.PG9, Gpio.Pin.PG10, Gpio.Pin.PK4, 0x5),
            };

            private const string ControllerModule = "spi-ma35d1-spi";
            // spidev is the userspace chardev glue; needed for /dev/spidev* to appear.
            private const string SpidevModule = "spidev";

            /// <summary>
            /// Brings up the SPI controller and spidev, and muxes the bus's
            /// four pins (SS / CLK / MOSI / MISO).
            /// </summary>
            /// <param name="bus"><see cref="Spi2"/>.</param>
            public static void Initialize(int bus) {
                var b = Get(bus);

                EnsureDriverLoaded();

                var name = $"spidev{bus}.0";
                var dev = $"/dev/{name}";
                for (int i = 0; i < 50 && !File.Exists(dev); i++) {
                    Thread.Sleep(20);
                }
                if (!EndpointDevices.IsAt("spidev", name, b.Address)) {
                    throw new InvalidOperationException(
                        $"{dev} is not {b.Name} in this firmware: update the board's firmware");
                }

                PeripheralPins.Connect(b.Name,
                    new PinFunction(b.Ss,   b.Mfp),
                    new PinFunction(b.Clk,  b.Mfp),
                    new PinFunction(b.Mosi, b.Mfp),
                    new PinFunction(b.Miso, b.Mfp));
            }

            /// <summary>Gives the bus's pins back, as they were before <see cref="Initialize"/>.</summary>
            public static void UnInitialize(int bus) => PeripheralPins.Disconnect(Get(bus).Name);

            private static Bus Get(int bus) =>
                Buses.TryGetValue(bus, out var b) ? b
                    : throw new ArgumentOutOfRangeException(nameof(bus), bus,
                        "The SPI bus on EPN128 is Spi2");

            private static readonly object driverGate = new();
            private static bool driverLoaded;

            private static void EnsureDriverLoaded() {
                lock (driverGate) {
                    if (driverLoaded) {
                        return;
                    }
                    Modprobe(ControllerModule);
                    Modprobe(SpidevModule);
                    driverLoaded = true;
                }
            }

            private static void Modprobe(string module) {
                var psi = new ProcessStartInfo("/sbin/modprobe", module) {
                    RedirectStandardOutput = true,
                    RedirectStandardError = true,
                    UseShellExecute = false,
                };
                using var p = Process.Start(psi)
                    ?? throw new InvalidOperationException($"Failed to start /sbin/modprobe {module}");
                p.WaitForExit();
                if (p.ExitCode != 0) {
                    throw new InvalidOperationException(
                        $"modprobe {module} failed: {p.StandardError.ReadToEnd().Trim()}");
                }
            }
        }
    }
}
