#include "Power.h"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <ctime>
#include <fstream>
#include <string>

#include "EndpointDevices.h"
#include "Errors.h"
#include "System.h"
#include "SystemCommands.h"

namespace GHIElectronics::Endpoint::Internal::Power {

namespace {

// The firmware's power driver: the start reason, and the wakeup pins it arms
// right before power off
const std::string PowerFolder = "/sys/devices/platform/endpoint-power/";

constexpr uint64_t RtcAddress = 0x5C004000;
constexpr int WakeupPinMask = 0x3F;  // wakeup inputs 1 to 6

std::string ReadLine(const std::string& path) {
    std::ifstream file(path);
    std::string line;
    std::getline(file, line);
    return line;
}

bool Exists(const std::string& path) { return access(path.c_str(), F_OK) == 0; }

// Low power needs the firmware's power driver, on the STM32MP1 for now
void CheckSupported() {
    if (Exists(PowerFolder)) {
        return;
    }
    std::ifstream compatible("/proc/device-tree/compatible", std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(compatible)), std::istreambuf_iterator<char>());
    if (text.find("st,stm32mp15") != std::string::npos) {
        ThrowInvalidOperation("Low power needs newer board firmware: update the board's firmware");
    }
    ThrowNotImplemented();
}

// Writes text to a system setting; false with errno set if it was refused
bool TryWrite(const std::string& path, const std::string& text) {
    auto fd = open(path.c_str(), O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    auto written = write(fd, text.data(), text.size());
    auto error = errno;
    close(fd);
    errno = error;
    return written == static_cast<ssize_t>(text.size());
}

void Write(const std::string& path, const std::string& text, const std::string& what) {
    if (!TryWrite(path, text)) {
        ThrowSystemError(what);
    }
}

std::string WakeAlarm() {
    auto number = EndpointDevices::Find("rtc", "rtc", RtcAddress);
    if (number < 0) {
        ThrowInvalidOperation("The RTC is not enabled in this firmware: update the board's firmware");
    }
    return "/sys/class/rtc/rtc" + std::to_string(number) + "/wakealarm";
}

int64_t NowMs() {
    timespec now{};
    clock_gettime(CLOCK_REALTIME, &now);
    return static_cast<int64_t>(now.tv_sec) * 1000 + now.tv_nsec / 1'000'000;
}

// Arms the RTC alarm for the wakeup time, or clears it. The RTC counts in
// seconds from its own time, so the alarm is set relative to now: the system
// clock and the RTC may differ.
void ArmRtc(const std::string& alarm, int64_t wakeupTimeMs) {
    // A pending alarm must be cleared before a new one is accepted
    Write(alarm, "0", "Cannot clear the RTC wakeup");
    if (wakeupTimeMs == NoWakeupTime) {
        return;
    }
    // As TinyCLR: the program sets the RTC up (RtcController) before it wakes the board
    if (!Rtc::IsValid()) {
        ThrowInvalidOperation("The RTC time is not set: set it with RtcController before using it to wake the board");
    }
    auto remainingMs = wakeupTimeMs - NowMs();
    if (remainingMs <= 0) {
        ThrowArgumentOutOfRange("The wakeup time must be in the future");
    }
    auto seconds = (remainingMs + 999) / 1000;
    if (!TryWrite(alarm, "+" + std::to_string(seconds))) {
        if (errno == EINVAL || errno == ERANGE) {
            ThrowArgumentOutOfRange("The wakeup time must be within a month");
        }
        ThrowSystemError("Cannot set the RTC wakeup");
    }
}

// Powers off or restarts through the system, so programs stop and files are
// written first; then waits for the end
[[noreturn]] void Stop(const char* program, const std::string& what) {
    sync();
    SystemCommands::Run(program, what, {});
    for (;;) {
        pause();
    }
}

}  // namespace

void Sleep(int64_t wakeupTimeMs) {
    CheckSupported();
    auto alarm = WakeAlarm();
    ArmRtc(alarm, wakeupTimeMs);

    // Returns once the board is awake again
    auto slept = TryWrite("/sys/power/state", "mem");
    auto error = errno;

    // A pin may have woken the board before the alarm: do not let it fire later
    TryWrite(alarm, "0");
    if (!slept) {
        errno = error;
        ThrowSystemError("Cannot sleep");
    }
}

void Shutdown(int wakeupPins, int wakeupEdge, int64_t wakeupTimeMs) {
    if (wakeupPins == 0 && wakeupTimeMs == NoWakeupTime) {
        ThrowArgument(
            "Shutdown needs at least one wakeup source: one or more WakeupPin values, a wakeup time, or both");
    }
    if (wakeupPins & ~WakeupPinMask) {
        ThrowArgument("The wakeup pins must be WakeupPin values of this board");
    }
    if (wakeupEdge != WakeupEdgeFalling && wakeupEdge != WakeupEdgeRising) {
        ThrowArgumentOutOfRange("The wakeup edge is Falling or Rising");
    }
    CheckSupported();

    // The RTC first: it checks the wakeup time, and the pins stay disarmed if it is wrong
    auto alarm = WakeAlarm();
    ArmRtc(alarm, wakeupTimeMs);
    try {
        Write(PowerFolder + "wakeup_edge", wakeupEdge == WakeupEdgeFalling ? "falling" : "rising",
              "Cannot set the wakeup edge");
        Write(PowerFolder + "wakeup_pins", std::to_string(wakeupPins), "Cannot set the wakeup pins");
        Stop("poweroff", "Cannot power off");
    }
    catch (...) {
        TryWrite(PowerFolder + "wakeup_pins", "0");
        TryWrite(alarm, "0");
        throw;
    }
}

void Reset() { Stop("reboot", "Cannot reset"); }

int GetResetSource() {
    CheckSupported();
    auto name = ReadLine(PowerFolder + "reset_source");
    if (name == "PowerOn") return 1;
    if (name == "ResetPin") return 2;
    if (name == "BrownoutReset") return 4;
    if (name == "SystemReset") return 8;
    if (name == "WatchdogReset") return 16;
    if (name == "LowPowerRtc") return 32;
    if (name == "LowPowerWakeupPin") return 64;
    return 0;
}

}  // namespace GHIElectronics::Endpoint::Internal::Power
