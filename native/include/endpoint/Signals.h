// Exact pin timing for Endpoint, with the same API as .NET's
// GHIElectronics.Endpoint.Devices.Signals:
//
//   using namespace GHIElectronics::Endpoint::Core;
//   using namespace GHIElectronics::Endpoint::Devices::Gpio;
//   using namespace GHIElectronics::Endpoint::Devices::Signals;
//
//   GpioController gpio;
//   DigitalSignal signal(gpio.OpenPin(EPM815::Gpio::Pin::PA5));
//   signal.Generated += [](DigitalSignal&, const DigitalSignalGeneratedEventArgs& e) {
//       // e.EndValue(), e.Aborted(), e.Played()
//   };
//   signal.Generate({1000, 2000, 1000, 2000}, PinValue::High);   // nanoseconds; returns at once
//   signal.WaitForFinished(std::chrono::seconds(1));
//
//   signal.Captured += [](DigitalSignal&, const DigitalSignalCapturedEventArgs& e) {
//       // e.Durations() in nanoseconds, e.InitialValue(), e.Aborted(), e.Overrun()
//   };
//   signal.Capture(100, PinEventTypes::Rising, std::chrono::seconds(1));
//
// The board's coprocessor plays the signal, so its timing does not depend on
// what the program or Linux does meanwhile.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <initializer_list>
#include <utility>
#include <vector>

#include "Gpio.h"
#include "detail/Handle.h"

namespace GHIElectronics::Endpoint::Devices::Signals {

using Gpio::PinEventTypes;
using Gpio::PinValue;

class DigitalSignalGeneratedEventArgs {
public:
    DigitalSignalGeneratedEventArgs(PinValue endValue, bool aborted, int played)
        : endValue_(endValue), aborted_(aborted), played_(played) {}

    // The level the pin holds now
    PinValue EndValue() const { return endValue_; }

    // True if Abort (or Dispose) stopped the signal
    bool Aborted() const { return aborted_; }

    // How many durations completed
    int Played() const { return played_; }

private:
    PinValue endValue_;
    bool aborted_;
    int played_;
};

class DigitalSignalCapturedEventArgs {
public:
    DigitalSignalCapturedEventArgs(std::vector<int64_t> durations, PinValue initialValue, bool aborted, bool overrun)
        : durations_(std::move(durations)), initialValue_(initialValue), aborted_(aborted), overrun_(overrun) {}

    // The time between each edge and the next, in nanoseconds: as many as
    // asked, or fewer if the timeout came first
    const std::vector<int64_t>& Durations() const { return durations_; }

    // The level during the first duration (High after a rising edge)
    PinValue InitialValue() const { return initialValue_; }

    // True if Abort (or Dispose) stopped the capture
    bool Aborted() const { return aborted_; }

    // True if edges came too close together and some were lost
    bool Overrun() const { return overrun_; }

private:
    std::vector<int64_t> durations_;
    PinValue initialValue_;
    bool aborted_;
    bool overrun_;
};

// Plays a list of durations on a pin with exact timing, or measures the
// durations between the pin's edges. Generate: the pin starts at the given
// level and changes level at the end of every duration, then keeps the
// level the signal ended at. Capture: the pin is an input and the time of
// each edge is recorded. Until the first Generate the pin is not driven.
// Dispose gives the pin back as the GpioPin it was.
// EPM815: PA5, PH10, PB9 and PE5.
class DigitalSignal {
public:
    explicit DigitalSignal(const Gpio::GpioPin& pin) : pinNumber_(pin.PinNumber()) {
        void* handle = nullptr;
        Core::detail::Check(endpoint_digitalsignal_create(pinNumber_, &handle));
        handle_ = Handle(handle);
        uint64_t minimum = 0, maxFast = 0;
        uint32_t capacity = 0;
        Core::detail::Check(endpoint_digitalsignal_info(handle, &resolution_, &minimum, &maxFast, &capacity));
        minimum_ = static_cast<int64_t>(minimum);
        capacity_ = static_cast<int>(capacity);
        uint32_t captureCapacity = 0;
        Core::detail::Check(endpoint_digitalsignal_capture_capacity(handle, &captureCapacity));
        captureCapacity_ = static_cast<int>(captureCapacity);
        Core::detail::Check(endpoint_digitalsignal_set_finished(handle, &Finished, this));
        Core::detail::Check(endpoint_digitalsignal_set_captured(handle, &CaptureEnded, this));
    }

    ~DigitalSignal() { Dispose(); }
    DigitalSignal(const DigitalSignal&) = delete;
    DigitalSignal& operator=(const DigitalSignal&) = delete;

    int PinNumber() const { return pinNumber_; }

    // The timer's step in nanoseconds (about 4.8 on EPM815): durations are rounded to it
    double Resolution() const { return resolution_; }

    // The shortest duration, in nanoseconds
    int64_t MinimumDuration() const { return minimum_; }

    // The most durations one Generate takes
    int Capacity() const { return capacity_; }

    // The most durations one Capture records
    int CaptureCapacity() const { return captureCapacity_; }

    // True while a signal plays or a capture records
    bool IsBusy() const {
        int busy = 0;
        Core::detail::Check(endpoint_digitalsignal_is_busy(handle_.Get("DigitalSignal"), &busy));
        return busy != 0;
    }

    // The signal ended (or was aborted), on the library's thread. += gives an id for -=.
    Core::Event<DigitalSignal&, const DigitalSignalGeneratedEventArgs&> Generated;

    // Starts playing the durations (nanoseconds) and returns at once
    void Generate(const int64_t* durationsNs, std::size_t count, PinValue startValue) {
        std::vector<uint64_t> durations(count);
        for (std::size_t i = 0; i < count; i++) {
            if (durationsNs[i] <= 0) {
                throw Core::ArgumentOutOfRangeException("Durations must be positive");
            }
            durations[i] = static_cast<uint64_t>(durationsNs[i]);
        }
        Core::detail::Check(endpoint_digitalsignal_generate(handle_.Get("DigitalSignal"), durations.data(),
                                                            static_cast<int>(count),
                                                            startValue == PinValue::High ? 1 : 0));
    }

    void Generate(const std::vector<int64_t>& durationsNs, PinValue startValue) {
        Generate(durationsNs.data(), durationsNs.size(), startValue);
    }

    void Generate(std::initializer_list<int64_t> durationsNs, PinValue startValue) {
        Generate(durationsNs.begin(), durationsNs.size(), startValue);
    }

    // The capture ended (or was aborted), on the library's thread. += gives an id for -=.
    Core::Event<DigitalSignal&, const DigitalSignalCapturedEventArgs&> Captured;

    // Starts measuring and returns at once: from the first edge of the kind
    // given (Rising, Falling, or both for either), records count durations,
    // or fewer if timeout passes first. The pin stops being driven. Durations
    // are measured to Resolution() with timeouts up to about 20 s; longer
    // timeouts make the steps coarser.
    void Capture(int count, PinEventTypes edge, std::chrono::nanoseconds timeout) {
        if (count <= 0) {
            throw Core::ArgumentOutOfRangeException("count must be at least 1");
        }
        int kind = static_cast<int>(edge) & 3;
        if (kind == 0) {
            throw Core::ArgumentException("edge must be Rising, Falling, or both");
        }
        if (timeout.count() <= 0) {
            throw Core::ArgumentOutOfRangeException("timeout must be longer than 0");
        }
        Core::detail::Check(endpoint_digitalsignal_capture(handle_.Get("DigitalSignal"), count, kind,
                                                           static_cast<uint64_t>(timeout.count())));
    }

    // Capture starting at the first edge of either kind
    void Capture(int count, std::chrono::nanoseconds timeout) {
        Capture(count, PinEventTypes::Rising | PinEventTypes::Falling, timeout);
    }

    // Waits until the signal or capture ends: false if it still runs after timeout
    bool WaitForFinished(std::chrono::milliseconds timeout) {
        int finished = 0;
        Core::detail::Check(endpoint_digitalsignal_wait(handle_.Get("DigitalSignal"),
                                                        static_cast<int>(timeout.count()), &finished));
        return finished != 0;
    }

    // Stops the signal (the pin keeps its level) or the capture. Nothing happens if idle.
    void Abort() { Core::detail::Check(endpoint_digitalsignal_abort(handle_.Get("DigitalSignal"))); }

    // Stops a signal that plays and gives the pin back
    void Dispose() { handle_.Reset(); }

private:
    // From the library's thread. A handler's error must not stop the events:
    // it is printed, as .NET prints an unhandled exception.
    static void Finished(void* context, int endHigh, int aborted, uint32_t played) {
        auto self = static_cast<DigitalSignal*>(context);
        try {
            self->Generated(*self, DigitalSignalGeneratedEventArgs(endHigh ? PinValue::High : PinValue::Low,
                                                                   aborted != 0, static_cast<int>(played)));
        }
        catch (const std::exception& e) {
            std::fprintf(stderr, "Unhandled exception in Generated: %s\n", e.what());
        }
    }

    static void CaptureEnded(void* context, int count, int startHigh, int aborted, int overrun) {
        auto self = static_cast<DigitalSignal*>(context);
        try {
            std::vector<uint64_t> raw(static_cast<std::size_t>(count > 0 ? count : 0));
            int have = 0;
            Core::detail::Check(endpoint_digitalsignal_capture_result(self->handle_.Get("DigitalSignal"), raw.data(),
                                                                      count, &have, nullptr, nullptr, nullptr));
            std::vector<int64_t> durations(raw.begin(), raw.begin() + std::min(count, have));
            self->Captured(*self, DigitalSignalCapturedEventArgs(std::move(durations),
                                                                 startHigh ? PinValue::High : PinValue::Low,
                                                                 aborted != 0, overrun != 0));
        }
        catch (const std::exception& e) {
            std::fprintf(stderr, "Unhandled exception in Captured: %s\n", e.what());
        }
    }

    using Handle = Core::detail::Handle<endpoint_digitalsignal_dispose>;

    int pinNumber_;
    double resolution_ = 0;
    int64_t minimum_ = 0;
    int capacity_ = 0;
    int captureCapacity_ = 0;
    Handle handle_;  // last: closed first, before the event goes away
};

}  // namespace GHIElectronics::Endpoint::Devices::Signals
