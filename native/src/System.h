#pragma once

#include <cstdint>
#include <mutex>
#include <string>

namespace GHIElectronics::Endpoint::Internal {

// As TinyCLR's WatchdogController (Endpoint's GHIElectronics.Endpoint.Devices.Watchdog).
// The chip's watchdog cannot stop once it runs: Disable hands it to the system,
// which then keeps it fed. Without Disable, the board restarts after the timeout.
class WatchdogImpl {
public:
    // The longest timeout the board's watchdog takes; throws NotSupported
    // on a board without a watchdog
    static int MaxTimeoutMs();

    // Throws NotSupported on a board without a watchdog
    WatchdogImpl();
    ~WatchdogImpl();

    WatchdogImpl(const WatchdogImpl&) = delete;
    WatchdogImpl& operator=(const WatchdogImpl&) = delete;

    bool IsEnabled();
    // The system counts whole seconds: the timeout is rounded up
    void Enable(int timeoutMs);
    void Reset();
    void Disable();

private:
    void Feed();  // gate held

    std::mutex gate_;
    int fd_ = -1;
};

// The chip's RTC, as .NET IoT's RtcBase (Endpoint's GHIElectronics.Endpoint.Devices.Rtc).
// It counts UTC; times are seconds since 1970-01-01 UTC.
namespace Rtc {
// The RTC's device; throws NotSupported on a board without an RTC
std::string Device();
int64_t ReadTime();
void SetTime(int64_t secondsUtc);
bool IsValid();
// TinyCLR's BatteryChargeMode: None = 0, Fast = 1, Slow = 2
void SetChargeMode(int chargeMode);
}  // namespace Rtc

}  // namespace GHIElectronics::Endpoint::Internal
