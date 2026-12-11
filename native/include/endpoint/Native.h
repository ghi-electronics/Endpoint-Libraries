// Low power and restart of Endpoint, with the same API as TinyCLR's Power
// (and the .NET GHIElectronics.Endpoint.Native):
//
//   using namespace GHIElectronics::Endpoint::Core;
//   using namespace GHIElectronics::Endpoint::Native;
//
//   if (Power::GetResetSource() == ResetSource::LowPowerRtc) {
//       // woken by the RTC
//   }
//
//   Power::WakeupEdge = WakeupEdge::Falling;
//   Power::Shutdown(EPDomino24::WakeupPin::PA0, std::chrono::system_clock::now() + std::chrono::minutes(10));
//
// The board's USB connection to the PC ends while the board sleeps or is off,
// so a debugging session ends too. The RESET button always starts the board
// again. To keep the RTC's time while the board is off, charge its backup
// supercapacitor with RtcController::SetChargeMode.
#pragma once

#include <chrono>
#include <cstdint>

#include "Core.h"

namespace GHIElectronics::Endpoint::Native {

// Reasons reported by Power::GetResetSource
enum class ResetSource : uint32_t {
    Other = 0,
    PowerOn = 1,             // power was connected
    ResetPin = 2,            // the RESET button, also to wake the board from Power::Shutdown
    BrownoutReset = 4,       // the supply dipped below the brown-out threshold
    SystemReset = 8,         // a software restart, for example Power::Reset
    WatchdogReset = 16,      // the watchdog expired without being reset
    LowPowerRtc = 32,        // woken from Power::Shutdown by the RTC at the wakeup time
    LowPowerWakeupPin = 64,  // woken from Power::Shutdown by a wakeup pin
};

// Polarity of the wakeup pins
enum class WakeupEdge : uint32_t {
    Falling = 0,  // the pin gets a pull-up
    Rising = 1,   // the pin gets a pull-down
};

class Power {
public:
    using TimePoint = std::chrono::system_clock::time_point;

    // Polarity used by Shutdown when waking from a pin. Applies to every pin in the wakeup mask.
    static inline Native::WakeupEdge WakeupEdge = Native::WakeupEdge::Falling;

    // Restarts the board. The program runs again if it is set to start at boot.
    static void Reset() { Core::detail::Check(endpoint_power_reset()); }

    // Pauses the board in low power until a watched GPIO pin changes (one with
    // a callback or WaitForEvent for its edge). Then returns, with the program
    // and its state as they were.
    static void Sleep() { Sleep(TimePoint::max()); }

    // The same, or until the wakeup time, within a month; TimePoint::max() for pins only
    static void Sleep(TimePoint wakeupTime) { Core::detail::Check(endpoint_power_sleep(Milliseconds(wakeupTime))); }

    // Powers the board off until one of the wakeup pins changes with
    // Power::WakeupEdge or the RTC reaches the wakeup time. The board then
    // starts again from the beginning: GetResetSource tells which woke it.
    // Does not return.
    //
    // wakeupPins: OR-combined WakeupPin values of the board, for example
    // EPM815::WakeupPin::PA0 | EPM815::WakeupPin::PC13, or 0 for the RTC only.
    // wakeupTime: when the RTC starts the board, within a month;
    // TimePoint::max() for pins only.
    //
    // Throws ArgumentException when there is no wakeup source, or when
    // wakeupPins has a value that is not a WakeupPin.
    static void Shutdown(int wakeupPins, TimePoint wakeupTime) {
        Core::detail::Check(
            endpoint_power_shutdown(wakeupPins, static_cast<int>(Power::WakeupEdge), Milliseconds(wakeupTime)));
    }

    // Why the board started this time
    static ResetSource GetResetSource() {
        int source = 0;
        Core::detail::Check(endpoint_power_get_reset_source(&source));
        return static_cast<ResetSource>(source);
    }

private:
    static int64_t Milliseconds(TimePoint time) {
        if (time == TimePoint::max()) {
            return -1;
        }
        return std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count();
    }
};

}  // namespace GHIElectronics::Endpoint::Native
