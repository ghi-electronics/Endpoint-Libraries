// The real-time clock of Endpoint, with the same API as .NET IoT's RtcBase
// (and the .NET GHIElectronics.Endpoint.Devices.Rtc), plus TinyCLR's
// IsValid and SetChargeMode:
//
//   using namespace GHIElectronics::Endpoint::Devices::Rtc;
//
//   RtcController rtc;
//   if (!rtc.IsValid()) {
//       rtc.DateTime(std::chrono::system_clock::now());   // set it once; the backup supercapacitor keeps it
//   }
//   rtc.SetChargeMode(BatteryChargeMode::Fast);   // only for a supercapacitor or rechargeable battery
//   auto now = rtc.DateTime();
//
// It counts UTC: at boot, the system time is set from it.
#pragma once

#include <chrono>
#include <cstdint>
#include <span>

#include "Core.h"

namespace GHIElectronics::Endpoint::Devices::Rtc {

// How the RTC's backup supercapacitor or rechargeable battery (VBAT) is
// charged (as in TinyCLR). Never charge a battery that is not rechargeable.
enum class BatteryChargeMode {
    None = 0,
    Fast = 1,  // through 1.5 kOhm
    Slow = 2,  // through 5 kOhm
};

class RtcController {
public:
    using TimePoint = std::chrono::system_clock::time_point;

    // The board's RTC. Throws NotSupportedException on a board without one.
    RtcController() { Core::detail::Check(endpoint_rtc_check()); }

    // The time (UTC); .NET's DateTimeOffset
    TimePoint DateTime() const { return RtcDateTime(); }
    void DateTime(TimePoint value) { RtcDateTime(value); }

    // The RTC's own time (UTC)
    TimePoint RtcDateTime() const {
        int64_t seconds = 0;
        Core::detail::Check(endpoint_rtc_read_time(&seconds));
        return TimePoint(std::chrono::seconds(seconds));
    }
    void RtcDateTime(TimePoint value) {
        auto seconds = std::chrono::duration_cast<std::chrono::seconds>(value.time_since_epoch()).count();
        Core::detail::Check(endpoint_rtc_set_time(seconds));
    }

    // Whether the RTC has been set since it last lost power (without power it
    // starts again at 2000-01-01)
    bool IsValid() const {
        int valid = 0;
        Core::detail::Check(endpoint_rtc_is_valid(&valid));
        return valid != 0;
    }

    // Charges the RTC's backup supercapacitor or rechargeable battery on
    // VBAT, or stops charging.
    //
    // Warning: use charging only with a supercapacitor or a rechargeable
    // battery. Charging a battery that is not rechargeable (for example a
    // CR2032 coin cell) can make it leak, overheat or explode: keep such a
    // battery at BatteryChargeMode::None, which is how the board starts.
    //
    // Charging is off again after the board's power is cut, so call this
    // each time the program starts.
    void SetChargeMode(BatteryChargeMode chargeMode) {
        Core::detail::Check(endpoint_rtc_set_charge_mode(static_cast<int>(chargeMode)));
    }

    // TODO: backup memory and Calibrate (TinyCLR API), as in .NET
    uint32_t BackupMemorySize() const { NotImplemented(); }
    void WriteBackupMemory(std::span<const uint8_t>, uint32_t = 0) { NotImplemented(); }
    int ReadBackupMemory(std::span<uint8_t>, uint32_t = 0) { NotImplemented(); }
    void Calibrate(int) { NotImplemented(); }

    void Dispose() {}

private:
    [[noreturn]] static void NotImplemented() { Core::detail::Check(endpoint_rtc_not_implemented()); throw Core::NotImplementedException("Not implemented"); }
};

}  // namespace GHIElectronics::Endpoint::Devices::Rtc
