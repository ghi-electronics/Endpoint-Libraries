using GHIElectronics.Endpoint.Core.Internal;

namespace GHIElectronics.Endpoint.Native {

    /// <summary>Reasons reported by <see cref="Power.GetResetSource"/>.</summary>
    public enum ResetSource : uint {
        /// <summary>Reason not categorized.</summary>
        Other = 0,
        /// <summary>Cold start: power was connected.</summary>
        PowerOn = 1,
        /// <summary>The RESET button or reset pin was pressed, also to wake the board from <see cref="Power.Shutdown"/>.</summary>
        ResetPin = 2,
        /// <summary>The supply dipped below the brown-out threshold.</summary>
        BrownoutReset = 4,
        /// <summary>A software restart, for example <see cref="Power.Reset"/>.</summary>
        SystemReset = 8,
        /// <summary>The watchdog expired without being reset.</summary>
        WatchdogReset = 16,
        /// <summary>Woken from <see cref="Power.Shutdown"/> by the RTC at the wakeup time.</summary>
        LowPowerRtc = 32,
        /// <summary>Woken from <see cref="Power.Shutdown"/> by a wakeup pin.</summary>
        LowPowerWakeupPin = 64
    }

    /// <summary>Polarity of the wakeup pins.</summary>
    public enum WakeupEdge : uint {
        /// <summary>Wake on a falling edge (the pin gets a pull-up).</summary>
        Falling = 0,
        /// <summary>Wake on a rising edge (the pin gets a pull-down).</summary>
        Rising = 1,
    }

    /// <summary>
    /// Low power and restart, with the API of TinyCLR OS: <see cref="Sleep()"/> to
    /// pause the board until a pin or the RTC wakes it, <see cref="Shutdown"/> to power
    /// it off until a wakeup pin or the RTC starts it again, <see cref="Reset"/> to
    /// restart it, and <see cref="GetResetSource"/> to learn why it started.
    /// </summary>
    /// <remarks>
    /// The board's USB connection to the PC ends while the board sleeps or is off, so a
    /// debugging session ends too. The RESET button always starts the board again.
    /// To keep the RTC's time while the board is off, charge its backup supercapacitor
    /// with <c>RtcController.SetChargeMode</c>.
    /// </remarks>
    /// <example>
    /// <code>
    /// if (Power.GetResetSource() == ResetSource.LowPowerRtc) {
    ///     // woken by the RTC
    /// }
    ///
    /// Power.WakeupEdge = WakeupEdge.Falling;
    /// Power.Shutdown(EPDomino24.WakeupPin.PA0, DateTime.Now.AddMinutes(10));
    /// </code>
    /// </example>
    public static class Power {
        /// <summary>Polarity used by <see cref="Shutdown"/> when waking from a pin. Applies to every pin in the wakeup mask.</summary>
        public static WakeupEdge WakeupEdge;

        /// <summary>Restarts the board. The program runs again if it is set to start at boot.</summary>
        public static void Reset() {
            Libendpoint.Check(Libendpoint.PowerReset());
        }

        /// <summary>
        /// Pauses the board in low power until a watched GPIO pin changes: one with a
        /// <c>GpioController</c> callback or <c>WaitForEvent</c> for its edge. Then returns,
        /// with the program and its state as they were.
        /// </summary>
        public static void Sleep() => Sleep(DateTime.MaxValue);

        /// <summary>
        /// Pauses the board in low power until a watched GPIO pin changes or the wakeup
        /// time comes. Then returns, with the program and its state as they were.
        /// </summary>
        /// <param name="wakeupTime">When the RTC wakes the board, within a month; <see cref="DateTime.MaxValue"/> for pins only.</param>
        public static void Sleep(DateTime wakeupTime) {
            Libendpoint.Check(Libendpoint.PowerSleep(ToMilliseconds(wakeupTime)));
        }

        /// <summary>
        /// Powers the board off until one of the wakeup pins changes with <see cref="WakeupEdge"/>
        /// or the RTC reaches the wakeup time. The board then starts again from the beginning:
        /// <see cref="GetResetSource"/> tells which woke it. Does not return.
        /// </summary>
        /// <param name="wakeupPins">
        /// OR-combined <c>WakeupPin</c> values of the board, for example
        /// <c>EPM815.WakeupPin.PA0 | EPM815.WakeupPin.PC13</c>, or <c>0</c> for the RTC only.
        /// </param>
        /// <param name="wakeupTime">When the RTC starts the board, within a month; <see cref="DateTime.MaxValue"/> for pins only.</param>
        /// <exception cref="ArgumentException">
        /// There is no wakeup source (<paramref name="wakeupPins"/> is <c>0</c> and <paramref name="wakeupTime"/> is
        /// <see cref="DateTime.MaxValue"/>), or <paramref name="wakeupPins"/> has a value that is not a <c>WakeupPin</c>.
        /// </exception>
        public static void Shutdown(int wakeupPins, DateTime wakeupTime) {
            Libendpoint.Check(Libendpoint.PowerShutdown(wakeupPins, (int)WakeupEdge, ToMilliseconds(wakeupTime)));
        }

        /// <summary>Why the board started this time.</summary>
        public static ResetSource GetResetSource() {
            Libendpoint.Check(Libendpoint.PowerGetResetSource(out var source));
            return (ResetSource)source;
        }

        // Local and unspecified times are local time, as DateTime.ToUniversalTime reads them
        private static long ToMilliseconds(DateTime wakeupTime) =>
            wakeupTime == DateTime.MaxValue ? -1 : (long)(wakeupTime.ToUniversalTime() - DateTime.UnixEpoch).TotalMilliseconds;
    }
}
