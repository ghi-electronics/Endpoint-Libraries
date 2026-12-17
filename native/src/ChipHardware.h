#pragma once

#include <cstdint>

#include "endpoint/Core.h"

namespace GHIElectronics::Endpoint::Internal {

// The fixed hardware the chip-neutral RTC and watchdog code needs, for the
// chip libendpoint runs on. 0 means the board has none: the RTC and watchdog
// classes then throw NotSupportedException. A new chip adds one entry here.
// Mirrors .NET's IBoardSupport.RtcAddress / RtcChargeRegister /
// WatchdogAddress / WatchdogMaxTimeout.
struct ChipHardware {
    uint64_t rtcAddress;
    uint64_t rtcChargeRegister;  // where the backup battery charging is set; 0 = no charging control
    uint64_t watchdogAddress;
    int watchdogMaxTimeoutMs;
};

inline const ChipHardware& CurrentChipHardware() {
    // STM32MP1: RTC, PWR_CR3 (VBAT charging), IWDG2; 4096 x 1024 ticks of the 32 kHz clock
    static const ChipHardware stm32mp1{0x5C004000, 0x5000100C, 0x5A002000, 131'000};
    // MA35D1 / MA35D0: RTC, no charging control, WDT1; 32.768 s at the longest
    static const ChipHardware ma35{0x40410000, 0, 0x40440000, 32'000};
    static const ChipHardware none{0, 0, 0, 0};
    switch (Core::ChipDetect::Current()) {
        case Core::Chip::Epm815: return stm32mp1;
        case Core::Chip::Epn256:
        case Core::Chip::Epn128: return ma35;
        default: return none;
    }
}

}  // namespace GHIElectronics::Endpoint::Internal
