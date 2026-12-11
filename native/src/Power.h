#pragma once

#include <cstdint>

namespace GHIElectronics::Endpoint::Internal {

// Sleep, power off with wakeup, reset and the start reason, as TinyCLR's
// Power (Endpoint's GHIElectronics.Endpoint.Native.Power). Times are
// milliseconds since 1970-01-01 UTC; NoWakeupTime means "no RTC wakeup".
namespace Power {

constexpr int64_t NoWakeupTime = -1;

// TinyCLR's WakeupEdge: Falling = 0, Rising = 1
constexpr int WakeupEdgeFalling = 0;
constexpr int WakeupEdgeRising = 1;

// Low power until a watched pin changes or the wakeup time; then returns
void Sleep(int64_t wakeupTimeMs);

// Powers off until one of wakeupPins (bit n = wakeup input n+1) changes with
// wakeupEdge, or the wakeup time; the board then starts again. Never returns.
[[noreturn]] void Shutdown(int wakeupPins, int wakeupEdge, int64_t wakeupTimeMs);

// Restarts the board. Never returns.
[[noreturn]] void Reset();

// TinyCLR's ResetSource: Other = 0, PowerOn = 1, ResetPin = 2,
// BrownoutReset = 4, SystemReset = 8, WatchdogReset = 16, LowPowerRtc = 32,
// LowPowerWakeupPin = 64
int GetResetSource();

}  // namespace Power

}  // namespace GHIElectronics::Endpoint::Internal
