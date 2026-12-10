#include "DigitalSignal.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "Coprocessor.h"
#include "Epm815.h"
#include "Errors.h"
#include "Pins.h"
#include "coprocessor/coprocessor_protocol.h"

namespace GHIElectronics::Endpoint::Internal {

namespace {

using Coprocessor::Channel;
using Coprocessor::Response;

// Turns a coprocessor answer into the matching error
void Check(const Response& response) {
    switch (response.status) {
    case COPRO_OK:
        return;
    case COPRO_ERR_BUSY:
        ThrowInvalidOperation("The signal is still running. Wait for it to end, or abort it.");
    case COPRO_ERR_TOO_LARGE:
        ThrowArgumentOutOfRange("The signal is too long");
    case COPRO_ERR_BAD_ARGUMENT:
        ThrowArgument("The coprocessor refused the signal");
    default:
        ThrowIO("The coprocessor did not answer correctly (" + std::to_string(response.status) + ")");
    }
}

}  // namespace

DigitalSignal::DigitalSignal(int pin) : pin_(Pins::Check(pin)) {
    Epm815::DigitalSignal::Take(pin_);
    Channel* coprocessor = nullptr;
    bool opened = false;
    try {
        coprocessor = &Channel::Open();

        copro_signal_open_request request{};
        request.pin = static_cast<uint16_t>(pin_);
        request.kind = COPRO_SIGNAL_DIGITAL_SIGNAL;
        Response response = coprocessor->Request(COPRO_SERVICE_SIGNAL, COPRO_SIGNAL_OPEN, COPRO_CHANNEL_NONE, &request,
                                                 sizeof request);
        if (response.status == COPRO_ERR_BUSY && response.payload.size() >= sizeof(copro_signal_busy_response)) {
            // Held by an app that ended without closing it: free it and try again
            copro_signal_busy_response busy{};
            std::memcpy(&busy, response.payload.data(), sizeof busy);
            if (Channel::IsAddressGone(busy.owner)) {
                coprocessor->Forget(busy.owner);
                response = coprocessor->Request(COPRO_SERVICE_SIGNAL, COPRO_SIGNAL_OPEN, COPRO_CHANNEL_NONE, &request,
                                                sizeof request);
            }
        }
        if (response.status == COPRO_ERR_BUSY) {
            ThrowInvalidOperation("Pin " + Pins::Name(pin_) + " is already in use (DigitalSignal in another app)");
        }
        if (response.status == COPRO_ERR_BAD_ARGUMENT) {
            ThrowNotSupported("Pin " + Pins::Name(pin_) + " cannot generate a signal with this library version");
        }
        Check(response);
        copro_signal_open_response r{};
        std::memcpy(&r, response.payload.data(), std::min(response.payload.size(), sizeof r));
        opened = true;

        channel_ = r.channel;
        timerClockHz_ = r.timer_clock_hz != 0 ? r.timer_clock_hz : coprocessor->Info().timerClockHz;
        capacity_ = r.capacity;
        minTicks_ = std::max<uint32_t>(r.min_ticks, 1);
        maxTicks_ = std::max<uint32_t>(r.max_ticks, minTicks_);
        state_->channel = channel_;

        std::weak_ptr<State> weak = state_;
        coprocessor->Subscribe(COPRO_SERVICE_SIGNAL, channel_,
                               [weak](uint8_t command, const uint8_t* payload, std::size_t length) {
                                   if (auto state = weak.lock()) {
                                       OnEvent(state, command, payload, length);
                                   }
                               });
        // The timer's channel is an input: the pin is not driven until the first signal
        Epm815::DigitalSignal::Connect(pin_, r.alternate);
    }
    catch (...) {
        if (opened) {
            coprocessor->Subscribe(COPRO_SERVICE_SIGNAL, channel_, nullptr);
            try {
                coprocessor->Request(COPRO_SERVICE_SIGNAL, COPRO_SIGNAL_CLOSE, channel_, nullptr, 0);
            }
            catch (...) {
            }
        }
        Epm815::DigitalSignal::Release(pin_);
        throw;
    }
}

DigitalSignal::~DigitalSignal() { Close(); }

void DigitalSignal::Close() noexcept {
    {
        // No more calls to the handler, and none still running when this
        // returns (unless the handler itself closes the signal)
        std::unique_lock lock(state_->gate);
        state_->finished = nullptr;
        state_->captured = nullptr;
        if (state_->callingThread != std::this_thread::get_id()) {
            state_->ended.wait(lock, [this] { return !state_->calling; });
        }
    }
    try {
        Channel& coprocessor = Channel::Open();
        coprocessor.Subscribe(COPRO_SERVICE_SIGNAL, channel_, nullptr);
        // Stops a signal that still plays
        coprocessor.Request(COPRO_SERVICE_SIGNAL, COPRO_SIGNAL_CLOSE, channel_, nullptr, 0);
    }
    catch (...) {
    }
    try {
        Epm815::DigitalSignal::Release(pin_);
    }
    catch (...) {
    }
    std::lock_guard lock(state_->gate);
    if (state_->busy) {
        state_->busy = false;
        state_->aborted = true;
        state_->ended.notify_all();
    }
}

uint64_t DigitalSignal::MinDurationNs() const {
    return static_cast<uint64_t>(std::ceil(minTicks_ * 1e9 / static_cast<double>(timerClockHz_)));
}

uint64_t DigitalSignal::MaxFastDurationNs() const {
    return static_cast<uint64_t>(std::floor(maxTicks_ * 1e9 / static_cast<double>(timerClockHz_)));
}

void DigitalSignal::Generate(const uint64_t* durationsNs, std::size_t count, bool startHigh) {
    if (durationsNs == nullptr || count == 0) {
        ThrowArgument("Give at least one duration");
    }
    if (count > capacity_) {
        ThrowArgumentOutOfRange("At most " + std::to_string(capacity_) + " durations at a time");
    }
    // The timer counts at full speed unless a duration is longer than one
    // turn of its counter allows: then it counts slower (prescaler), which
    // makes every duration's steps, and the shortest duration, longer
    uint64_t longest = *std::max_element(durationsNs, durationsNs + count);
    const double ticksPerNs = static_cast<double>(timerClockHz_) / 1e9;
    double longestTicks = static_cast<double>(longest) * ticksPerNs;
    uint64_t prescaler =
        longestTicks > maxTicks_ ? static_cast<uint64_t>(std::ceil(longestTicks / maxTicks_)) - 1 : 0;
    while (std::round(longestTicks / (prescaler + 1.0)) > maxTicks_) {
        prescaler++;
    }
    if (prescaler > 0xFFFF) {
        ThrowArgumentOutOfRange("Durations must be at most " +
                                std::to_string(static_cast<uint64_t>(65536.0 * maxTicks_ / ticksPerNs / 1e9)) +
                                " s");
    }

    uint64_t minNs = static_cast<uint64_t>(std::ceil(minTicks_ * (prescaler + 1.0) / ticksPerNs));
    std::vector<uint32_t> ticks(count);
    for (std::size_t i = 0; i < count; i++) {
        if (durationsNs[i] < minNs) {
            if (prescaler == 0) {
                ThrowArgumentOutOfRange("Durations must be at least " + std::to_string(minNs) + " ns");
            }
            ThrowArgumentOutOfRange("With durations longer than " + std::to_string(MaxFastDurationNs()) +
                                    " ns, the others must be at least " + std::to_string(minNs) + " ns");
        }
        double t = std::round(static_cast<double>(durationsNs[i]) * ticksPerNs / (prescaler + 1.0));
        ticks[i] = static_cast<uint32_t>(std::clamp(t, static_cast<double>(minTicks_), static_cast<double>(maxTicks_)));
    }

    {
        std::lock_guard lock(state_->gate);
        if (state_->busy) {
            ThrowInvalidOperation("The signal is still running. Wait for it to end, or abort it.");
        }
    }

    Channel& coprocessor = Channel::Open();
    std::vector<uint8_t> message(sizeof(copro_signal_load_request) + COPRO_SIGNAL_LOAD_MAX * 4u);
    for (std::size_t offset = 0; offset < count; offset += COPRO_SIGNAL_LOAD_MAX) {
        std::size_t n = std::min<std::size_t>(COPRO_SIGNAL_LOAD_MAX, count - offset);
        copro_signal_load_request load{static_cast<uint32_t>(offset)};
        std::memcpy(message.data(), &load, sizeof load);
        std::memcpy(message.data() + sizeof load, &ticks[offset], n * 4u);
        Check(coprocessor.Request(COPRO_SERVICE_SIGNAL, COPRO_SIGNAL_LOAD, channel_, message.data(),
                                  sizeof load + n * 4u));
    }

    copro_signal_generate_request request{};
    request.count = static_cast<uint32_t>(count);
    request.prescaler = static_cast<uint16_t>(prescaler);
    request.start_high = startHigh ? 1 : 0;
    {
        std::lock_guard lock(state_->gate);
        state_->busy = true;  // before the request: its end can arrive before the answer
        state_->aborted = false;
        state_->played = 0;
    }
    try {
        Check(coprocessor.Request(COPRO_SERVICE_SIGNAL, COPRO_SIGNAL_GENERATE, channel_, &request, sizeof request));
    }
    catch (...) {
        std::lock_guard lock(state_->gate);
        state_->busy = false;
        throw;
    }
}

void DigitalSignal::Capture(uint32_t count, int edge, uint64_t timeoutNs) {
    if (count == 0) {
        ThrowArgument("Ask for at least one duration");
    }
    if (count > CaptureCapacity()) {
        ThrowArgumentOutOfRange("At most " + std::to_string(CaptureCapacity()) + " durations at a time");
    }
    if (edge < EdgeRising || edge > EdgeAny) {
        ThrowArgument("The edge must be rising, falling or both");
    }
    if (timeoutNs == 0) {
        ThrowArgumentOutOfRange("The timeout must be longer than 0");
    }
    // Edge times count from the start in 32 bits: the timer counts slower
    // (prescaler) when the timeout does not fit at full speed
    const double ticksPerNs = static_cast<double>(timerClockHz_) / 1e9;
    const double limit = 4294901760.0;  // 0xFFFF0000, what the coprocessor takes
    double ticks = std::ceil(static_cast<double>(timeoutNs) * ticksPerNs);
    uint64_t prescaler = ticks > limit ? static_cast<uint64_t>(std::ceil(ticks / limit)) - 1 : 0;
    if (prescaler > 0xFFFF) {
        ThrowArgumentOutOfRange("The timeout must be at most " +
                                std::to_string(static_cast<uint64_t>(limit * 65536.0 / ticksPerNs / 1e9)) + " s");
    }
    copro_signal_capture_request request{};
    request.edges = count + 1;  // count durations lie between count + 1 edges
    request.timeout = static_cast<uint32_t>(std::min(limit, std::ceil(ticks / (prescaler + 1.0))));
    request.prescaler = static_cast<uint16_t>(prescaler);
    request.first_edge = static_cast<uint8_t>(edge);

    {
        std::lock_guard lock(state_->gate);
        if (state_->busy) {
            ThrowInvalidOperation("The signal is still running. Wait for it to end, or abort it.");
        }
        state_->busy = true;  // before the request: its end can arrive before the answer
        state_->aborted = false;
        state_->overrun = false;
        state_->durations.clear();
        state_->nsPerTick = (prescaler + 1.0) / ticksPerNs;
    }
    try {
        Check(Channel::Open().Request(COPRO_SERVICE_SIGNAL, COPRO_SIGNAL_CAPTURE, channel_, &request,
                                      sizeof request));
    }
    catch (...) {
        std::lock_guard lock(state_->gate);
        state_->busy = false;
        throw;
    }
}

std::vector<uint64_t> DigitalSignal::CapturedDurations() {
    std::lock_guard lock(state_->gate);
    return state_->durations;
}

bool DigitalSignal::CapturedStartHigh() {
    std::lock_guard lock(state_->gate);
    return state_->startHigh;
}

bool DigitalSignal::CaptureOverrun() {
    std::lock_guard lock(state_->gate);
    return state_->overrun;
}

void DigitalSignal::SetCaptured(CapturedHandler handler) {
    std::lock_guard lock(state_->gate);
    state_->captured = std::move(handler);
}

void DigitalSignal::Abort() {
    Check(Channel::Open().Request(COPRO_SERVICE_SIGNAL, COPRO_SIGNAL_ABORT, channel_, nullptr, 0));
}

bool DigitalSignal::IsBusy() {
    std::lock_guard lock(state_->gate);
    return state_->busy;
}

bool DigitalSignal::Wait(int timeoutMs) {
    // Ended, and its handler has run (unless the handler is the one waiting)
    std::unique_lock lock(state_->gate);
    auto idle = [this] {
        return !state_->busy && (!state_->calling || state_->callingThread == std::this_thread::get_id());
    };
    if (timeoutMs < 0) {
        state_->ended.wait(lock, idle);
        return true;
    }
    return state_->ended.wait_for(lock, std::chrono::milliseconds(timeoutMs), idle);
}

bool DigitalSignal::EndHigh() {
    std::lock_guard lock(state_->gate);
    return state_->endHigh;
}

bool DigitalSignal::Aborted() {
    std::lock_guard lock(state_->gate);
    return state_->aborted;
}

uint32_t DigitalSignal::Played() {
    std::lock_guard lock(state_->gate);
    return state_->played;
}

void DigitalSignal::SetFinished(FinishedHandler handler) {
    std::lock_guard lock(state_->gate);
    state_->finished = std::move(handler);
}

void DigitalSignal::OnCaptured(const std::shared_ptr<State>& state, const uint8_t* payload, std::size_t length) {
    copro_signal_capture_event e{};
    std::memcpy(&e, payload, std::min(length, sizeof e));
    uint8_t channel = 0;
    double nsPerTick = 1;
    {
        std::lock_guard lock(state->gate);
        channel = state->channel;
        nsPerTick = state->nsPerTick;
    }

    // The edge times stay in the coprocessor until read
    std::vector<uint32_t> times;
    try {
        Channel& coprocessor = Channel::Open();
        times.reserve(e.captured);
        for (uint32_t offset = 0; offset < e.captured; offset += COPRO_SIGNAL_READ_MAX) {
            copro_signal_read_request read{offset, std::min<uint32_t>(COPRO_SIGNAL_READ_MAX, e.captured - offset)};
            Response response =
                coprocessor.Request(COPRO_SERVICE_SIGNAL, COPRO_SIGNAL_READ, channel, &read, sizeof read);
            if (response.status != COPRO_OK || response.payload.size() < read.count * 4u) {
                break;  // closed meanwhile
            }
            std::size_t had = times.size();
            times.resize(had + read.count);
            std::memcpy(&times[had], response.payload.data(), read.count * 4u);
        }
    }
    catch (...) {
    }
    std::vector<uint64_t> durations;
    if (times.size() > 1) {
        durations.reserve(times.size() - 1);
        for (std::size_t i = 1; i < times.size(); i++) {
            durations.push_back(static_cast<uint64_t>(std::llround((times[i] - times[i - 1]) * nsPerTick)));
        }
    }

    CapturedHandler handler;
    std::size_t count = durations.size();
    {
        std::lock_guard lock(state->gate);
        state->busy = false;
        state->durations = std::move(durations);
        state->startHigh = e.start_high != 0;
        state->aborted = e.aborted != 0;
        state->overrun = e.overrun != 0;
        handler = state->captured;
        if (handler) {
            state->calling = true;
            state->callingThread = std::this_thread::get_id();
        }
        state->ended.notify_all();
    }
    if (handler) {
        try {
            handler(count, e.start_high != 0, e.aborted != 0, e.overrun != 0);
        }
        catch (...) {
        }
        std::lock_guard lock(state->gate);
        state->calling = false;
        state->callingThread = {};
        state->ended.notify_all();
    }
}

void DigitalSignal::OnEvent(const std::shared_ptr<State>& state, uint8_t command, const uint8_t* payload,
                            std::size_t length) {
    if (command == COPRO_SIGNAL_CAPTURE) {
        OnCaptured(state, payload, length);
        return;
    }
    if (command != COPRO_SIGNAL_GENERATE) {
        return;
    }
    copro_signal_generate_event e{};
    std::memcpy(&e, payload, std::min(length, sizeof e));
    FinishedHandler handler;
    {
        std::lock_guard lock(state->gate);
        state->busy = false;
        state->endHigh = e.end_high != 0;
        state->aborted = e.aborted != 0;
        state->played = e.played;
        handler = state->finished;
        if (handler) {
            state->calling = true;
            state->callingThread = std::this_thread::get_id();
        }
        state->ended.notify_all();
    }
    if (handler) {
        try {
            handler(e.end_high != 0, e.aborted != 0, e.played);
        }
        catch (...) {
        }
        std::lock_guard lock(state->gate);
        state->calling = false;
        state->callingThread = {};
        state->ended.notify_all();
    }
}

}  // namespace GHIElectronics::Endpoint::Internal
