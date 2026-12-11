using GHIElectronics.Endpoint.Core.Internal;

namespace GHIElectronics.Endpoint.Pins {
    public static partial class EPM815 {
        /// <summary>
        /// The DCMI (parallel camera interface) of EPM815, for
        /// <c>DcmiController</c> (<c>GHIElectronics.Endpoint.Devices.Camera</c>).
        /// Its pins are free until a <c>DcmiController</c> is created, and given
        /// back when it is disposed.
        /// </summary>
        /// <example>
        /// <code>
        /// using var dcmi = new DcmiController(EPM815.Dcmi.Dcmi1);
        /// using var camera = new Ov9655Controller(dcmi, EPM815.I2c.I2c6, gpio,
        ///     resetPin: EPM815.Gpio.Pin.PA5, powerDownPin: EPM815.Gpio.Pin.PC13);
        /// </code>
        /// </example>
        public static class Dcmi {
            /// <summary>
            /// The DCMI, 8-bit: PA4 (HSYNC), PG9 (VSYNC), PA6 (PIXCLK), PH9, PH10,
            /// PG10, PH12, PE4, PI4, PE5, PB9 (D0 to D7). PA13 gives the camera its
            /// clock from the board, only while that clock is on. Shares PA4 and PA6
            /// with the ADC and DAC, PH10, PB9 and PE5 with PWM and DigitalSignal.
            /// </summary>
            public const string Dcmi1 = "DCMI";

            private const int Alternate = 13;
            private const string ClockOwner = "DCMI clock";

            // HSYNC, VSYNC, PIXCLK, D0-D7
            private static readonly int[] Pins = {
                Gpio.Pin.PA4, Gpio.Pin.PG9, Gpio.Pin.PA6,
                Gpio.Pin.PH9, Gpio.Pin.PH10, Gpio.Pin.PG10, Gpio.Pin.PH12, Gpio.Pin.PE4, Gpio.Pin.PI4, Gpio.Pin.PE5, Gpio.Pin.PB9,
            };

            // MCO1: the camera clock from the board
            private const int ClockPin = Gpio.Pin.PA13;
            private const int ClockAlternate = 2;

            // The board has no udev: the drivers are loaded by name. The firmware names
            // no camera: endpoint-camera stands for whatever camera is connected.
            private static readonly string[] Modules = { "endpoint-camera", "stm32-dcmi" };
            private const string Driver = "stm32-dcmi";

            internal static void Initialize(string port) {
                Check(port);
                if (!Directory.Exists("/proc/device-tree/dcmi-camera")) {
                    throw new InvalidOperationException("This firmware has no camera interface: update the board's firmware");
                }
                var connected = PeripheralPins.Connect(port, Array.ConvertAll(Pins, pin => new PinFunction(pin, Alternate)));
                try {
                    foreach (var module in Modules) {
                        KernelModules.Load(module);
                    }
                    // The video device appears once both drivers are in
                    for (var i = 0; Find().Length == 0; i++) {
                        if (i == 60) {
                            throw new InvalidOperationException("The camera interface did not start");
                        }
                        Thread.Sleep(50);
                    }
                }
                catch {
                    if (connected) {
                        PeripheralPins.Disconnect(port);
                    }
                    throw;
                }
            }

            internal static void UnInitialize(string port) {
                Check(port);
                PeripheralPins.Disconnect(ClockOwner);
                PeripheralPins.Disconnect(port);
            }

            internal static void ConnectClock(string port, bool connect) {
                Check(port);
                if (connect) {
                    // Medium edges for the clock (up to tens of MHz); the other pins only receive
                    PeripheralPins.Connect(ClockOwner, new PinFunction(ClockPin, ClockAlternate, Speed: Speed.Medium));
                }
                else {
                    PeripheralPins.Disconnect(ClockOwner);
                }
            }

            internal static string GetDeviceName(string port) {
                Check(port);
                var device = Find();
                return device.Length > 0 ? device : throw new InvalidOperationException("The DCMI is not initialized");
            }

            private static unsafe string Find() {
                var buffer = stackalloc byte[64];
                Libendpoint.Check(Libendpoint.DcmiFindDevice(Driver, buffer, 64));
                return System.Runtime.InteropServices.Marshal.PtrToStringUTF8((nint)buffer) ?? "";
            }

            private static void Check(string port) {
                if (port != Dcmi1) {
                    throw new ArgumentException($"There is no DCMI \"{port}\": use EPM815.Dcmi.Dcmi1", nameof(port));
                }
            }
        }
    }
}
