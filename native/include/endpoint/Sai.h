// Live audio on an SAI (I2S and TDM): SaiPlayback and SaiRecording, the same
// classes as .NET's GHIElectronics.Endpoint.Devices.Sai. 16-bit samples,
// interleaved (left, right, left, ...), written and read as they come.
//
//   using namespace GHIElectronics::Endpoint;
//   Core::SaiController::Initialize(Core::EPN256::Sai::I2s0);
//
//   Devices::Sai::SaiPlayback playback(Core::EPN256::Sai::I2s0, 48000, 2);
//   playback.Start();
//   int64_t heardAt = playback.Write(samples);   // queued; heard when Position() reaches heardAt
//   playback.WaitUntilPlayed(std::chrono::seconds(5));
//
//   Devices::Sai::SaiRecording recording(Core::EPN256::Sai::I2s0, 48000, 2);
//   recording.Start();
//   std::vector<int16_t> buffer(480 * 2);         // 10 ms
//   recording.Read(buffer);
//
// For WAV files use Devices::Sound::SoundDevice with
// Core::SaiController::GetPlaybackDeviceName and GetRecordingDeviceName.
#pragma once

#include <chrono>
#include <cstdint>
#include <span>
#include <string>
#include <utility>

#include "SaiController.h"
#include "detail/Handle.h"

namespace GHIElectronics::Endpoint::Devices::Sai {

// Plays live audio on an SAI. Write queues samples and returns at once (it
// waits only while the queue is full). From Start until Stop the SAI sends
// without a break: queued samples, or silence while the queue is empty, so
// there are no clicks when the program is late and the SAI's clocks keep
// running. Positions are frames (one sample per channel) counted from Start:
// Write returns the position at which the written audio will be heard and
// Position is the frame being heard now, so a program can show something
// exactly when it is heard. Clear drops what is queued.
class SaiPlayback {
public:
    // Opens the SAI for playback; SaiController::Initialize must have been called for it.
    // sampleRate: the SAI's own rates (48 kHz, 16 kHz, ...) are sent as they are; others are converted.
    // channels: 1 or 2. queueLength: audio the queue can hold.
    // latency: the SAI's buffer: less is heard sooner, more is safer when the program is busy.
    SaiPlayback(const std::string& port, int sampleRate = 48000, int channels = 2,
                std::chrono::milliseconds queueLength = std::chrono::seconds(10),
                std::chrono::milliseconds latency = std::chrono::milliseconds(40))
        : port_(port), sampleRate_(sampleRate), channels_(channels), queueLength_(queueLength) {
        auto device = Core::SaiController::GetPlaybackDeviceName(port);
        void* handle = nullptr;
        double actual = 0;
        Core::detail::Check(endpoint_saiplayback_create(port.c_str(), device.c_str(), sampleRate, channels,
                                                        queueLength.count() / 1000.0, latency.count() / 1000.0, &handle,
                                                        &actual));
        handle_ = Handle(handle);
        latency_ = std::chrono::microseconds(static_cast<int64_t>(actual * 1e6));
    }

    // The SAI, for example EPN256::Sai::I2s0
    const std::string& Port() const { return port_; }
    // Frames per second
    int SampleRate() const { return sampleRate_; }
    // 1 (mono) or 2 (stereo); samples are interleaved
    int Channels() const { return channels_; }
    // The SAI's own buffer: audio given to it is heard this much later
    std::chrono::microseconds Latency() const { return latency_; }
    // How much audio the queue holds; Write waits while it is full
    std::chrono::milliseconds QueueLength() const { return queueLength_; }
    // True from Start to Stop
    bool IsRunning() const { return State().first; }
    // How many times the SAI ran out of samples (the program could not keep up)
    int Underruns() const { return State().second; }

    // Starts sending: queued audio, then silence while nothing is queued. Positions count from here.
    void Start() { Core::detail::Check(endpoint_saiplayback_start(Get())); }
    // Stops sending at once and empties the queue. The SAI's clocks stop unless something records.
    void Stop() { Core::detail::Check(endpoint_saiplayback_stop(Get())); }

    // Queues interleaved samples (a whole number of frames). Waits only while
    // the queue is full. Returns the position at which the first sample will be heard.
    int64_t Write(std::span<const int16_t> samples) {
        int64_t position = 0;
        Core::detail::Check(endpoint_saiplayback_write(Get(), samples.data(), static_cast<int>(samples.size()), &position));
        return position;
    }

    // Queues 16-bit little-endian PCM bytes (interleaved, whole frames), as many services send audio
    int64_t Write(std::span<const uint8_t> pcm16) {
        if (pcm16.size() % 2 != 0) {
            throw Core::ArgumentException("16-bit samples: an even number of bytes");
        }
        int64_t position = 0;
        Core::detail::Check(endpoint_saiplayback_write(Get(), reinterpret_cast<const int16_t*>(pcm16.data()),
                                                       static_cast<int>(pcm16.size() / 2), &position));
        return position;
    }

    // Drops the queued audio that has not reached the SAI (at most Latency more is heard)
    void Clear() { Core::detail::Check(endpoint_saiplayback_clear(Get())); }

    // The frame being heard now, counted from Start
    int64_t Position() const {
        int64_t position = 0;
        Core::detail::Check(endpoint_saiplayback_position(Get(), &position));
        return position;
    }

    // The position at which audio written now would be heard (after everything queued)
    int64_t EndPosition() const {
        int64_t position = 0;
        Core::detail::Check(endpoint_saiplayback_end_position(Get(), &position));
        return position;
    }

    // Written audio not heard yet (in the queue and the SAI's buffer). Zero once
    // the last written sample has been heard: the silence sent between writes does not count.
    std::chrono::microseconds Pending() const {
        double seconds = 0;
        Core::detail::Check(endpoint_saiplayback_pending(Get(), &seconds));
        return std::chrono::microseconds(static_cast<int64_t>(seconds * 1e6));
    }

    // Waits until everything written has been heard; false if timeout passed first
    bool WaitUntilPlayed(std::chrono::milliseconds timeout) {
        int played = 0;
        Core::detail::Check(endpoint_saiplayback_wait_until_played(Get(), timeout.count() / 1000.0, &played));
        return played != 0;
    }

    // Stops and closes the SAI's playback. A recording on the same SAI keeps its clocks.
    void Dispose() { handle_.Reset(); }

private:
    using Handle = Core::detail::Handle<endpoint_saiplayback_dispose>;

    void* Get() const { return handle_.Get("SaiPlayback"); }

    std::pair<bool, int> State() const {
        int running = 0, underruns = 0;
        Core::detail::Check(endpoint_saiplayback_state(Get(), &running, &underruns));
        return {running != 0, underruns};
    }

    std::string port_;
    int sampleRate_, channels_;
    std::chrono::milliseconds queueLength_;
    std::chrono::microseconds latency_{};
    Handle handle_;
};

// Records live audio from an SAI. On an SAI whose recording runs on the
// playback clocks (EPM815's I2S2), Start keeps the clocks running: if this
// program has no SaiPlayback on the SAI, one is started that sends silence,
// and it gives way when the program opens its own. Playback and recording
// then must use the same sample rate. Samples are interleaved (channel 0,
// channel 1, channel 0, ...).
class SaiRecording {
public:
    // Opens the SAI for recording; SaiController::Initialize must have been called for it.
    // latency: the SAI's buffer: Read must keep up with it.
    SaiRecording(const std::string& port, int sampleRate = 48000, int channels = 2,
                 std::chrono::milliseconds latency = std::chrono::milliseconds(100))
        : port_(port), sampleRate_(sampleRate), channels_(channels) {
        auto device = Core::SaiController::GetRecordingDeviceName(port);
        auto playbackDevice = Core::SaiController::GetPlaybackDeviceName(port);
        void* handle = nullptr;
        double actual = 0;
        Core::detail::Check(endpoint_sairecording_create(port.c_str(), device.c_str(), playbackDevice.c_str(), sampleRate,
                                                         channels, latency.count() / 1000.0, &handle, &actual));
        handle_ = Handle(handle);
        latency_ = std::chrono::microseconds(static_cast<int64_t>(actual * 1e6));
    }

    // The SAI, for example EPN256::Sai::I2s0
    const std::string& Port() const { return port_; }
    // Frames per second
    int SampleRate() const { return sampleRate_; }
    // 1 or 2; samples are interleaved
    int Channels() const { return channels_; }
    // The SAI's buffer: Read must be called at least this often
    std::chrono::microseconds Latency() const { return latency_; }
    // True from Start to Stop
    bool IsRunning() const { return State().first; }
    // How many times samples were lost because Read was not called soon enough
    int Overruns() const { return State().second; }

    // Starts recording (and the SAI's clocks, if nothing plays)
    void Start() { Core::detail::Check(endpoint_sairecording_start(Get())); }
    // Stops recording; samples not read yet are dropped
    void Stop() { Core::detail::Check(endpoint_sairecording_stop(Get())); }

    // Fills samples with interleaved samples (a whole number of frames),
    // waiting for them as needed. Returns the number of samples read: all of
    // them. Throws TimeoutException when no audio came for a second (the
    // SAI's clocks do not run).
    int Read(std::span<int16_t> samples) {
        Core::detail::Check(endpoint_sairecording_read(Get(), samples.data(), static_cast<int>(samples.size())));
        return static_cast<int>(samples.size());
    }

    // Fills pcm16 with 16-bit little-endian PCM bytes (interleaved, whole frames).
    // Returns the number of bytes read: all of them.
    int Read(std::span<uint8_t> pcm16) {
        if (pcm16.size() % 2 != 0) {
            throw Core::ArgumentException("16-bit samples: an even number of bytes");
        }
        Core::detail::Check(endpoint_sairecording_read(Get(), reinterpret_cast<int16_t*>(pcm16.data()),
                                                       static_cast<int>(pcm16.size() / 2)));
        return static_cast<int>(pcm16.size());
    }

    // Stops and closes the SAI's recording
    void Dispose() { handle_.Reset(); }

private:
    using Handle = Core::detail::Handle<endpoint_sairecording_dispose>;

    void* Get() const { return handle_.Get("SaiRecording"); }

    std::pair<bool, int> State() const {
        int running = 0, overruns = 0;
        Core::detail::Check(endpoint_sairecording_state(Get(), &running, &overruns));
        return {running != 0, overruns};
    }

    std::string port_;
    int sampleRate_, channels_;
    std::chrono::microseconds latency_{};
    Handle handle_;
};

}  // namespace GHIElectronics::Endpoint::Devices::Sai
