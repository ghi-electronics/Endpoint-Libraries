// The hidden C layer (see CApi.h) for Power

#include <cstdint>

#include "CApi.h"
#include "Power.h"

using namespace GHIElectronics::Endpoint::Internal;

// wakeupTimeMs: milliseconds since 1970-01-01 UTC, or -1 for no RTC wakeup
ENDPOINT_API int endpoint_power_sleep(int64_t wakeupTimeMs) {
    return Call([&] { Power::Sleep(wakeupTimeMs); });
}

ENDPOINT_API int endpoint_power_shutdown(int wakeupPins, int wakeupEdge, int64_t wakeupTimeMs) {
    return Call([&] { Power::Shutdown(wakeupPins, wakeupEdge, wakeupTimeMs); });
}

ENDPOINT_API int endpoint_power_reset() {
    return Call([&] { Power::Reset(); });
}

ENDPOINT_API int endpoint_power_get_reset_source(int* source) {
    return Call([&] { *source = Power::GetResetSource(); });
}
