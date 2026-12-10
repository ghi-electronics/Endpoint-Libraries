#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace GHIElectronics::Endpoint::Internal {

// A pin that plays a list of durations with exact timing: the coprocessor's
// timer drives the pin, so the timing does not depend on Linux. The pin
// starts at a level, and changes level at the end of each duration. The pin
// is not driven (an input) until the first signal, and then keeps the level
// a signal ends at.
// Capture is the reverse: the pin becomes an input again and the timer
// records the time of each edge.
// Durations are in nanoseconds.
class DigitalSignal {
public:
    // The signal ended: the level the pin holds now, whether Abort (or
    // closing) stopped it, and how many durations completed
    using FinishedHandler = std::function<void(bool endHigh, bool aborted, uint32_t played)>;

    // A capture ended: how many durations it recorded (CapturedDurations
    // gives them), the level during the first, whether Abort (or closing)
    // stopped it, and whether edges came too close together and some were lost
    using CapturedHandler = std::function<void(std::size_t count, bool startHigh, bool aborted, bool overrun)>;

    // Which edge a capture starts at
    static constexpr int EdgeRising = 1;
    static constexpr int EdgeFalling = 2;
    static constexpr int EdgeAny = 3;

    explicit DigitalSignal(int pin);
    ~DigitalSignal();

    DigitalSignal(const DigitalSignal&) = delete;
    DigitalSignal& operator=(const DigitalSignal&) = delete;

    int Pin() const { return pin_; }

    // The timer's step, in nanoseconds: durations are rounded to it
    double ResolutionNs() const { return 1e9 / static_cast<double>(timerClockHz_); }

    // The shortest duration it can play (when no duration is longer than
    // MaxFastDurationNs; longer ones make the timer count slower)
    uint64_t MinDurationNs() const;

    // The longest duration played at full resolution
    uint64_t MaxFastDurationNs() const;

    // The most durations one Generate takes
    uint32_t Capacity() const { return capacity_; }

    // Starts playing and returns at once; Finished (or Wait) says when it
    // ends. An InvalidOperation error if a signal still plays.
    void Generate(const uint64_t* durationsNs, std::size_t count, bool startHigh);

    // Starts recording and returns at once; Captured (or Wait) says when it
    // ends: after count durations, or at the timeout with fewer. The first
    // duration starts at the first edge of the kind asked. The pin stops
    // being driven. Durations are measured to ResolutionNs when the timeout
    // is up to about 20 s; longer timeouts make the steps coarser.
    void Capture(uint32_t count, int edge, uint64_t timeoutNs);

    // The most durations one Capture records
    uint32_t CaptureCapacity() const { return capacity_ > 2 ? capacity_ - 2 : 0; }

    // What the last capture recorded
    std::vector<uint64_t> CapturedDurations();
    bool CapturedStartHigh();
    bool CaptureOverrun();

    void SetCaptured(CapturedHandler handler);

    // Stops what plays or records; a played pin keeps its level. Nothing
    // happens if idle.
    void Abort();

    bool IsBusy();

    // Waits for the signal to end: false if it still plays after timeoutMs
    // (-1: no limit)
    bool Wait(int timeoutMs);

    // How the last signal (or capture: Aborted) ended
    bool EndHigh();
    bool Aborted();
    uint32_t Played();

    void SetFinished(FinishedHandler handler);

private:
    // Kept apart, so an event that arrives while the object closes finds it
    // gone instead of touching freed memory
    struct State {
        std::mutex gate;
        std::condition_variable ended;
        bool busy = false;
        bool endHigh = false;
        bool aborted = false;
        uint32_t played = 0;
        FinishedHandler finished;
        // capture
        uint8_t channel = 0;
        double nsPerTick = 1;
        std::vector<uint64_t> durations;
        bool startHigh = false;
        bool overrun = false;
        CapturedHandler captured;
        bool calling = false;               // the finished handler runs now
        std::thread::id callingThread;      // on this thread
    };

    static void OnEvent(const std::shared_ptr<State>& state, uint8_t command, const uint8_t* payload,
                        std::size_t length);
    static void OnCaptured(const std::shared_ptr<State>& state, const uint8_t* payload, std::size_t length);
    void Close() noexcept;

    int pin_;
    uint8_t channel_ = 0;
    uint32_t timerClockHz_ = 1;
    uint32_t capacity_ = 0;
    uint32_t minTicks_ = 1;
    uint32_t maxTicks_ = 1;  // longest duration, in ticks after the prescaler

    std::shared_ptr<State> state_ = std::make_shared<State>();
};

}  // namespace GHIElectronics::Endpoint::Internal
