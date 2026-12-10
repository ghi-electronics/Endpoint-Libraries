// The hidden C layer (see CApi.h) for DigitalSignal

#include <algorithm>
#include <cstdint>
#include <vector>

#include "CApi.h"
#include "DigitalSignal.h"

using namespace GHIElectronics::Endpoint::Internal;

namespace {

DigitalSignal& Get(void* handle) {
    if (handle == nullptr) {
        ThrowArgument("handle");
    }
    return *static_cast<DigitalSignal*>(handle);
}

}  // namespace

// The signal ended: the pin's level now, whether it was aborted, and how many
// durations completed. Called on a thread of the library.
typedef void (*endpoint_digitalsignal_callback)(void* context, int endHigh, int aborted, uint32_t played);

// A capture ended: durations recorded (endpoint_digitalsignal_capture_result
// gives them), the level during the first, whether it was aborted, whether
// edges were lost. Called on a thread of the library.
typedef void (*endpoint_digitalsignal_captured_callback)(void* context, int count, int startHigh, int aborted,
                                                         int overrun);

ENDPOINT_API int endpoint_digitalsignal_create(int pin, void** handle) {
    return Call([&] {
        if (handle == nullptr) {
            ThrowArgument("handle");
        }
        *handle = new DigitalSignal(pin);
    });
}

ENDPOINT_API int endpoint_digitalsignal_dispose(void* handle) {
    return Call([&] { delete static_cast<DigitalSignal*>(handle); });
}

// Resolution in nanoseconds, shortest duration, longest duration played at
// full resolution (nanoseconds), most durations per Generate. Any pointer
// may be null.
ENDPOINT_API int endpoint_digitalsignal_info(void* handle, double* resolutionNs, uint64_t* minDurationNs,
                                             uint64_t* maxFastDurationNs, uint32_t* capacity) {
    return Call([&] {
        auto& s = Get(handle);
        if (maxFastDurationNs != nullptr) {
            *maxFastDurationNs = s.MaxFastDurationNs();
        }
        if (resolutionNs != nullptr) {
            *resolutionNs = s.ResolutionNs();
        }
        if (minDurationNs != nullptr) {
            *minDurationNs = s.MinDurationNs();
        }
        if (capacity != nullptr) {
            *capacity = s.Capacity();
        }
    });
}

ENDPOINT_API int endpoint_digitalsignal_generate(void* handle, const uint64_t* durationsNs, int count, int startHigh) {
    return Call([&] {
        if (count < 0) {
            ThrowArgumentOutOfRange("count");
        }
        Get(handle).Generate(durationsNs, static_cast<std::size_t>(count), startHigh != 0);
    });
}

// edge: 1 rising, 2 falling, 3 either. timeoutNs above 0.
ENDPOINT_API int endpoint_digitalsignal_capture(void* handle, int count, int edge, uint64_t timeoutNs) {
    return Call([&] {
        if (count < 0) {
            ThrowArgumentOutOfRange("count");
        }
        Get(handle).Capture(static_cast<uint32_t>(count), edge, timeoutNs);
    });
}

// The most durations one capture records
ENDPOINT_API int endpoint_digitalsignal_capture_capacity(void* handle, uint32_t* capacity) {
    return Call([&] {
        if (capacity == nullptr) {
            ThrowArgument("capacity");
        }
        *capacity = Get(handle).CaptureCapacity();
    });
}

// What the last capture recorded: copies up to capacity durations; count is
// how many it has. Any pointer may be null.
ENDPOINT_API int endpoint_digitalsignal_capture_result(void* handle, uint64_t* durationsNs, int capacity, int* count,
                                                       int* startHigh, int* aborted, int* overrun) {
    return Call([&] {
        auto& s = Get(handle);
        std::vector<uint64_t> durations = s.CapturedDurations();
        if (durationsNs != nullptr && capacity > 0) {
            std::size_t n = std::min(durations.size(), static_cast<std::size_t>(capacity));
            std::copy(durations.begin(), durations.begin() + static_cast<std::ptrdiff_t>(n), durationsNs);
        }
        if (count != nullptr) {
            *count = static_cast<int>(durations.size());
        }
        if (startHigh != nullptr) {
            *startHigh = s.CapturedStartHigh() ? 1 : 0;
        }
        if (aborted != nullptr) {
            *aborted = s.Aborted() ? 1 : 0;
        }
        if (overrun != nullptr) {
            *overrun = s.CaptureOverrun() ? 1 : 0;
        }
    });
}

// callback may be null to stop the calls
ENDPOINT_API int endpoint_digitalsignal_set_captured(void* handle, endpoint_digitalsignal_captured_callback callback,
                                                     void* context) {
    return Call([&] {
        if (callback == nullptr) {
            Get(handle).SetCaptured(nullptr);
        }
        else {
            Get(handle).SetCaptured([callback, context](std::size_t count, bool startHigh, bool aborted,
                                                        bool overrun) {
                callback(context, static_cast<int>(count), startHigh ? 1 : 0, aborted ? 1 : 0, overrun ? 1 : 0);
            });
        }
    });
}

ENDPOINT_API int endpoint_digitalsignal_abort(void* handle) {
    return Call([&] { Get(handle).Abort(); });
}

// busy: 1 while a signal plays
ENDPOINT_API int endpoint_digitalsignal_is_busy(void* handle, int* busy) {
    return Call([&] {
        if (busy == nullptr) {
            ThrowArgument("busy");
        }
        *busy = Get(handle).IsBusy() ? 1 : 0;
    });
}

// finished: 1 if the signal ended within timeoutMs (-1: no limit)
ENDPOINT_API int endpoint_digitalsignal_wait(void* handle, int timeoutMs, int* finished) {
    return Call([&] {
        bool done = Get(handle).Wait(timeoutMs);
        if (finished != nullptr) {
            *finished = done ? 1 : 0;
        }
    });
}

// How the last signal ended. Any pointer may be null.
ENDPOINT_API int endpoint_digitalsignal_result(void* handle, int* endHigh, int* aborted, uint32_t* played) {
    return Call([&] {
        auto& s = Get(handle);
        if (endHigh != nullptr) {
            *endHigh = s.EndHigh() ? 1 : 0;
        }
        if (aborted != nullptr) {
            *aborted = s.Aborted() ? 1 : 0;
        }
        if (played != nullptr) {
            *played = s.Played();
        }
    });
}

// callback may be null to stop the calls
ENDPOINT_API int endpoint_digitalsignal_set_finished(void* handle, endpoint_digitalsignal_callback callback,
                                                     void* context) {
    return Call([&] {
        if (callback == nullptr) {
            Get(handle).SetFinished(nullptr);
        }
        else {
            Get(handle).SetFinished([callback, context](bool endHigh, bool aborted, uint32_t played) {
                callback(context, endHigh ? 1 : 0, aborted ? 1 : 0, played);
            });
        }
    });
}
