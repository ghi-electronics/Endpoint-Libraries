using System.Diagnostics;
using GHIElectronics.Endpoint.Core.Internal;

namespace GHIElectronics.Endpoint.Pins {
    public static partial class EPN128 {
        /// <summary>
        /// PWM pins bundled with EPN128 (MA35D0 Chili Pro), for .NET's
        /// <c>System.Device.Pwm</c>. Mirrors <see cref="EPN256.Pwm"/>: each
        /// EPWM controller has six channels, and channel pairs (0/1, 2/3,
        /// 4/5) share one clock prescaler. <see cref="Initialize"/> connects
        /// a pin to its controller and channel; <see cref="GetChipId"/> and
        /// <see cref="GetChannelId"/> give what <c>PwmChannel.Create</c>
        /// needs. Pay-for-use: initializing one pin claims only that pin.
        /// </summary>
        /// <example>
        /// <code>
        /// PwmController.Initialize(EPN128.Pwm.Pin.PD8);
        /// using var servo = PwmChannel.Create(
        ///     EPN128.Pwm.GetChipId(EPN128.Pwm.Pin.PD8),
        ///     EPN128.Pwm.GetChannelId(EPN128.Pwm.Pin.PD8),
        ///     50,
        ///     0.075);
        /// servo.Start();
        /// </code>
        /// </example>
        public static class Pwm {
            /// <summary>The pins on the Chili Pro headers with PWM (the controller and channel are in the comments).</summary>
            public static class Pin {
                /// <summary>EPWM0 channel 0</summary>
                public const int PG0  = Gpio.Pin.PG0;
                /// <summary>EPWM0 channel 2</summary>
                public const int PD8  = Gpio.Pin.PD8;
                /// <summary>EPWM0 channel 3</summary>
                public const int PD9  = Gpio.Pin.PD9;
                /// <summary>EPWM0 channel 4</summary>
                public const int PD10 = Gpio.Pin.PD10;
                /// <summary>EPWM0 channel 5</summary>
                public const int PD11 = Gpio.Pin.PD11;
                /// <summary>EPWM1 channel 2</summary>
                public const int PG6  = Gpio.Pin.PG6;
                /// <summary>EPWM1 channel 3</summary>
                public const int PG7  = Gpio.Pin.PG7;
                /// <summary>EPWM1 channel 4</summary>
                public const int PG8  = Gpio.Pin.PG8;
                /// <summary>EPWM1 channel 5</summary>
                public const int PG9  = Gpio.Pin.PG9;
            }

            /// <summary>One PWM pin and how it maps: (pin, controller 0..1, channel 0..5, MFP alternate).</summary>
            private record Output(int Pin, int Controller, int Channel, int Mfp);

            // MFP values are from include/dt-bindings/pinctrl/ma35d1-pinfunc.h (the
            // MA35D0 uses the same pin functions). PD8..PD11 are MFP 0x8, the rest 0x1.
            private static readonly Output[] Outputs = {
                new(Pin.PG0,  0, 0, 0x1),
                new(Pin.PD8,  0, 2, 0x8), new(Pin.PD9,  0, 3, 0x8), new(Pin.PD10, 0, 4, 0x8), new(Pin.PD11, 0, 5, 0x8),
                new(Pin.PG6,  1, 2, 0x1), new(Pin.PG7,  1, 3, 0x1), new(Pin.PG8,  1, 4, 0x1), new(Pin.PG9,  1, 5, 0x1),
            };

            // MMIO base per EPWM controller (ma35d05k.dtsi).
            private static readonly ulong[] ControllerAddress = {
                0x40580000, // EPWM0
                0x40590000, // EPWM1
            };

            private const string ModuleName = "pwm-ma35d1";

            // Loads the EPWM driver so /sys/class/pwm/pwmchipN appears.
            /// <summary>
            /// Gets the pin's PWM controller ready and connects the pin to its channel.
            /// </summary>
            public static void Initialize(int pin) {
                var o = Get(pin);
                EnsureDriverLoaded();
                for (int i = 0; i < 50; i++) {
                    if (EndpointDevices.Find("pwm", "pwmchip", ControllerAddress[o.Controller]) >= 0) break;
                    Thread.Sleep(20);
                }
                if (EndpointDevices.Find("pwm", "pwmchip", ControllerAddress[o.Controller]) < 0) {
                    throw new InvalidOperationException(
                        $"EPWM{o.Controller} is not enabled in this firmware: update the board's firmware");
                }
                PeripheralPins.Connect(Owner(pin), new PinFunction(pin, o.Mfp));
            }

            /// <summary>Gives the pin back as free GPIO. Reverses <see cref="Initialize"/>.</summary>
            public static void UnInitialize(int pin) {
                Get(pin);
                PeripheralPins.Disconnect(Owner(pin));
            }

            // The pwmchip number (/sys/class/pwm/pwmchipN).
            /// <summary>The PWM chip of the pin's controller,
            /// for <see cref="System.Device.Pwm.PwmChannel.Create(int, int, int, double)"/>.
            /// Only valid after <see cref="Initialize"/>.</summary>
            public static int GetChipId(int pin) {
                var o = Get(pin);
                var chip = EndpointDevices.Find("pwm", "pwmchip", ControllerAddress[o.Controller]);
                return chip >= 0 ? chip : throw new InvalidOperationException(
                    $"EPWM{o.Controller} is not enabled in this firmware; call Initialize first.");
            }

            /// <summary>The pin's channel in its PWM chip, for
            /// <see cref="System.Device.Pwm.PwmChannel.Create(int, int, int, double)"/>.</summary>
            public static int GetChannelId(int pin) => Get(pin).Channel;

            private static string Owner(int pin) => $"PWM pin {pin}";

            private static Output Get(int pin) =>
                Outputs.FirstOrDefault(o => o.Pin == pin)
                ?? throw new ArgumentException($"Pin {Gpio.Name(pin)} has no PWM on EPN128", nameof(pin));

            private static readonly object driverGate = new();
            private static bool driverLoaded;

            private static void EnsureDriverLoaded() {
                lock (driverGate) {
                    if (driverLoaded) return;
                    var psi = new ProcessStartInfo("/sbin/modprobe", ModuleName) {
                        RedirectStandardOutput = true,
                        RedirectStandardError = true,
                        UseShellExecute = false,
                    };
                    using var p = Process.Start(psi)
                        ?? throw new InvalidOperationException($"Failed to start /sbin/modprobe {ModuleName}");
                    p.WaitForExit();
                    if (p.ExitCode != 0) {
                        throw new InvalidOperationException(
                            $"modprobe {ModuleName} failed: {p.StandardError.ReadToEnd().Trim()}");
                    }
                    driverLoaded = true;
                }
            }
        }
    }
}
