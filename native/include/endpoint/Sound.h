// Sound for Endpoint, with the API of .NET IoT's SoundDevice (Iot.Device.Media):
// play WAV and MP3, record WAV, volume and mute, on any sound card of the board.
//
//   using namespace GHIElectronics::Endpoint::Devices::Sound;
//
//   auto sound = SoundDevice::Create(SoundConnectionSettings());   // the first sound card
//   sound.Play("/media/usb0/beep.wav");
//   sound.PlayMp3("/media/usb0/song.mp3");
//   sound.Record(5, "/data/voice.wav");                            // 5 s from the microphone
//
// A USB sound card is "hw:1" (the DeviceName of its UsbHostController event):
// with more than one card, give it as PlaybackDeviceName, RecordingDeviceName
// and MixerDeviceName ("hw:" names are opened as "plughw:", which converts any
// WAV to what the card plays). Play, PlayMp3 and Record wait until they are
// done. Volumes are in the card's own units, as on .NET.
//
// For live audio (a stream of samples, such as speech recognition from the
// microphone or speech as it arrives), SoundPlayback and SoundRecording below.
#pragma once

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <istream>
#include <iterator>
#include <ostream>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "detail/Handle.h"

namespace GHIElectronics::Endpoint::Devices::Sound {

// Which sound card plays, records and has the volume controls, and how recordings sound
struct SoundConnectionSettings {
    std::string PlaybackDeviceName = "default";
    std::string RecordingDeviceName = "default";
    std::string MixerDeviceName = "default";
    uint32_t RecordingSampleRate = 8000;
    uint16_t RecordingChannels = 2;
    uint16_t RecordingBitsPerSample = 16;
};

class SoundDevice {
public:
    // unmute: turn the sound on (playback and recording), as .NET does
    static SoundDevice Create(const SoundConnectionSettings& settings, bool unmute = true) {
        return SoundDevice(settings, unmute);
    }

    SoundDevice(const SoundConnectionSettings& settings, bool unmute = true) : settings_(settings) {
        void* handle = nullptr;
        Core::detail::Check(endpoint_sound_create(settings.PlaybackDeviceName.c_str(), settings.RecordingDeviceName.c_str(),
                                                  settings.MixerDeviceName.c_str(), static_cast<int>(settings.RecordingSampleRate),
                                                  settings.RecordingChannels, settings.RecordingBitsPerSample, unmute ? 1 : 0,
                                                  &handle));
        handle_ = Handle(handle);
    }

    const SoundConnectionSettings& Settings() const { return settings_; }

    // The card's volumes, in its own units, and mute switches
    long PlaybackVolume() const { return GetVolume(0); }
    void PlaybackVolume(long volume) { Core::detail::Check(endpoint_sound_set_volume(Get(), 0, volume)); }
    bool PlaybackMute() const { return GetMute(0); }
    void PlaybackMute(bool mute) { Core::detail::Check(endpoint_sound_set_mute(Get(), 0, mute ? 1 : 0)); }
    long RecordingVolume() const { return GetVolume(1); }
    void RecordingVolume(long volume) { Core::detail::Check(endpoint_sound_set_volume(Get(), 1, volume)); }
    bool RecordingMute() const { return GetMute(1); }
    void RecordingMute(bool mute) { Core::detail::Check(endpoint_sound_set_mute(Get(), 1, mute ? 1 : 0)); }

    // Plays a WAV file, or a WAV from a stream (read to its end first)
    void Play(const std::string& wavPath) { Core::detail::Check(endpoint_sound_play_file(Get(), wavPath.c_str(), 0)); }
    void Play(std::istream& wavStream) { PlayBytes(ReadAll(wavStream), 0); }
    void Play(std::span<const uint8_t> wav) { PlayBytes(wav, 0); }

    // Plays an MP3 file, or an MP3 from a stream (read to its end first)
    void PlayMp3(const std::string& mp3Path) { Core::detail::Check(endpoint_sound_play_file(Get(), mp3Path.c_str(), 1)); }
    void PlayMp3(std::istream& mp3Stream) { PlayBytes(ReadAll(mp3Stream), 1); }
    void PlayMp3(std::span<const uint8_t> mp3) { PlayBytes(mp3, 1); }

    // Records a WAV for the given seconds, with the recording settings
    void Record(uint32_t recordTimeSeconds, const std::string& outputFilePath) {
        Core::detail::Check(endpoint_sound_record_file(Get(), static_cast<int>(recordTimeSeconds), outputFilePath.c_str()));
    }
    void Record(uint32_t recordTimeSeconds, std::ostream& outputStream) {
        std::vector<uint8_t> wav(44 + static_cast<size_t>(recordTimeSeconds) * settings_.RecordingSampleRate *
                                          settings_.RecordingChannels * settings_.RecordingBitsPerSample / 8);
        int length = 0;
        Core::detail::Check(endpoint_sound_record_buffer(Get(), static_cast<int>(recordTimeSeconds), wav.data(),
                                                         static_cast<int>(wav.size()), &length));
        outputStream.write(reinterpret_cast<const char*>(wav.data()), length);
    }

    // Records a WAV file in the background until StopRecording
    void StartRecording(const std::string& outputFilePath) {
        Core::detail::Check(endpoint_sound_start_recording(Get(), outputFilePath.c_str()));
    }
    void StopRecording() { Core::detail::Check(endpoint_sound_stop_recording(Get())); }

    void Dispose() { handle_.Reset(); }

private:
    using Handle = Core::detail::Handle<endpoint_sound_dispose>;

    void* Get() const { return handle_.Get("SoundDevice"); }

    long GetVolume(int capture) const {
        int64_t volume = 0;
        Core::detail::Check(endpoint_sound_get_volume(Get(), capture, &volume));
        return static_cast<long>(volume);
    }

    bool GetMute(int capture) const {
        int mute = 0;
        Core::detail::Check(endpoint_sound_get_mute(Get(), capture, &mute));
        return mute != 0;
    }

    void PlayBytes(std::span<const uint8_t> data, int mp3) {
        Core::detail::Check(endpoint_sound_play_buffer(Get(), data.data(), static_cast<int>(data.size()), mp3));
    }

    static std::vector<uint8_t> ReadAll(std::istream& stream) {
        return std::vector<uint8_t>(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }

    SoundConnectionSettings settings_;
    Handle handle_;
};

// Plays live audio on a sound card, such as a USB one: 16-bit samples, written
// as they come (SoundDevice plays whole files). The same class as .NET's and
// Python's SoundPlayback, and the same behavior as Sai::SaiPlayback.
//
//   SoundPlayback playback("hw:1", 48000, 2);       // DeviceName of the UsbHostController event
//   playback.Start();
//   int64_t heardAt = playback.Write(samples);      // queued; heard when Position() reaches heardAt
//   playback.WaitUntilPlayed(std::chrono::seconds(5));
//
// Write queues samples and returns at once (it waits only while the queue is
// full). From Start until Stop the card plays without a break: queued samples,
// or silence while the queue is empty, so there are no clicks when the program
// is late. Positions are frames (one sample per channel) counted from Start:
// Write returns the position at which the written audio will be heard and
// Position is the frame being heard now. Clear drops what is queued.
namespace detail {
inline int GetVolume(const std::string& deviceName, int capture) {
    int percent = 0;
    Core::detail::Check(endpoint_soundcard_get_volume(deviceName.c_str(), capture, &percent));
    return percent;
}
}  // namespace detail

class SoundPlayback {
public:
    // Opens the sound card for playback. deviceName: "hw:1" (the DeviceName of
    // its UsbHostController event) or another ALSA name. sampleRate and channels
    // (1 or 2): what the card does not take itself is converted.
    // queueLength: audio the queue can hold. latency: the card's buffer: less is
    // heard sooner, more is safer when the program is busy.
    SoundPlayback(const std::string& deviceName, int sampleRate = 48000, int channels = 2,
                  std::chrono::milliseconds queueLength = std::chrono::seconds(10),
                  std::chrono::milliseconds latency = std::chrono::milliseconds(40))
        : deviceName_(deviceName), sampleRate_(sampleRate), channels_(channels), queueLength_(queueLength) {
        void* handle = nullptr;
        double actual = 0;
        Core::detail::Check(endpoint_soundplayback_create(deviceName.c_str(), sampleRate, channels,
                                                          queueLength.count() / 1000.0, latency.count() / 1000.0,
                                                          &handle, &actual));
        handle_ = Handle(handle);
        latency_ = std::chrono::microseconds(static_cast<int64_t>(actual * 1e6));
    }

    // The sound card, as given
    const std::string& DeviceName() const { return deviceName_; }
    // Frames per second
    int SampleRate() const { return sampleRate_; }
    // 1 (mono) or 2 (stereo); samples are interleaved
    int Channels() const { return channels_; }
    // The card's own buffer: audio given to it is heard this much later
    std::chrono::microseconds Latency() const { return latency_; }
    // How much audio the queue holds; Write waits while it is full
    std::chrono::milliseconds QueueLength() const { return queueLength_; }
    // True from Start to Stop
    bool IsRunning() const { return State().first; }
    // How many times the card ran out of samples (the program could not keep up)
    int Underruns() const { return State().second; }
    // The card's own playback volume, 0 to 100 % (its first playback volume
    // control, as amixer's %). The card keeps it until it is unplugged or the board restarts.
    int Volume() const { return detail::GetVolume(deviceName_, 0); }
    void Volume(int percent) { Core::detail::Check(endpoint_soundcard_set_volume(deviceName_.c_str(), 0, percent)); }

    // Starts playing: queued audio, then silence while nothing is queued. Positions count from here.
    void Start() { Core::detail::Check(endpoint_saiplayback_start(Get())); }
    // Stops playing at once and empties the queue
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

    // Drops the queued audio that has not reached the card (at most Latency more is heard)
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

    // Written audio not heard yet (in the queue and the card's buffer). Zero once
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

    // Stops and closes the card's playback
    void Dispose() { handle_.Reset(); }

private:
    using Handle = Core::detail::Handle<endpoint_saiplayback_dispose>;

    void* Get() const { return handle_.Get("SoundPlayback"); }

    std::pair<bool, int> State() const {
        int running = 0, underruns = 0;
        Core::detail::Check(endpoint_saiplayback_state(Get(), &running, &underruns));
        return {running != 0, underruns};
    }

    std::string deviceName_;
    int sampleRate_, channels_;
    std::chrono::milliseconds queueLength_;
    std::chrono::microseconds latency_{};
    Handle handle_;
};

// Records live audio from a sound card, such as a USB one: 16-bit samples,
// read as they come (SoundDevice records whole files). The same class as
// .NET's and Python's SoundRecording. Samples are interleaved (channel 0,
// channel 1, channel 0, ...).
//
//   SoundRecording recording("hw:1", 16000, 1);
//   recording.Start();
//   std::vector<int16_t> buffer(160);               // 10 ms
//   recording.Read(buffer);
class SoundRecording {
public:
    // Opens the sound card for recording. deviceName: "hw:1" (the DeviceName of
    // its UsbHostController event) or another ALSA name. sampleRate and channels
    // (1 or 2): what the card does not give itself is converted.
    // latency: the card's buffer: Read must keep up with it.
    SoundRecording(const std::string& deviceName, int sampleRate = 48000, int channels = 2,
                   std::chrono::milliseconds latency = std::chrono::milliseconds(100))
        : deviceName_(deviceName), sampleRate_(sampleRate), channels_(channels) {
        void* handle = nullptr;
        double actual = 0;
        Core::detail::Check(endpoint_soundrecording_create(deviceName.c_str(), sampleRate, channels,
                                                           latency.count() / 1000.0, &handle, &actual));
        handle_ = Handle(handle);
        latency_ = std::chrono::microseconds(static_cast<int64_t>(actual * 1e6));
    }

    // The sound card, as given
    const std::string& DeviceName() const { return deviceName_; }
    // Frames per second
    int SampleRate() const { return sampleRate_; }
    // 1 or 2; samples are interleaved
    int Channels() const { return channels_; }
    // The card's buffer: Read must be called at least this often
    std::chrono::microseconds Latency() const { return latency_; }
    // True from Start to Stop
    bool IsRunning() const { return State().first; }
    // How many times samples were lost because Read was not called soon enough
    int Overruns() const { return State().second; }
    // The card's own recording volume (the microphone's gain), 0 to 100 % (its
    // first recording volume control, as amixer's %). The card keeps it until it
    // is unplugged or the board restarts.
    int Volume() const { return detail::GetVolume(deviceName_, 1); }
    void Volume(int percent) { Core::detail::Check(endpoint_soundcard_set_volume(deviceName_.c_str(), 1, percent)); }

    // Starts recording
    void Start() { Core::detail::Check(endpoint_sairecording_start(Get())); }
    // Stops recording; samples not read yet are dropped
    void Stop() { Core::detail::Check(endpoint_sairecording_stop(Get())); }

    // Fills samples with interleaved samples (a whole number of frames),
    // waiting for them as needed. Returns the number of samples read: all of
    // them. Throws TimeoutException when no audio came for a second (the card
    // was unplugged).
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

    // Stops and closes the card's recording
    void Dispose() { handle_.Reset(); }

private:
    using Handle = Core::detail::Handle<endpoint_sairecording_dispose>;

    void* Get() const { return handle_.Get("SoundRecording"); }

    std::pair<bool, int> State() const {
        int running = 0, overruns = 0;
        Core::detail::Check(endpoint_sairecording_state(Get(), &running, &overruns));
        return {running != 0, overruns};
    }

    std::string deviceName_;
    int sampleRate_, channels_;
    std::chrono::microseconds latency_{};
    Handle handle_;
};

}  // namespace GHIElectronics::Endpoint::Devices::Sound
