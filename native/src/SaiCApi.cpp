// The hidden C layer (see CApi.h) for the SAI: EPM815's SAI setup, and
// SaiPlayback / SaiRecording (Python, C++). Times are in seconds. Also
// SoundPlayback / SoundRecording (.NET, Python, C++), the same engine on any sound card.

#include <cstdint>
#include <cstring>
#include <memory>

#include "CApi.h"
#include "Epm815.h"
#include "Sai.h"

using namespace GHIElectronics::Endpoint::Internal;

namespace {

Sai::Playback* Playback(void* handle) {
    if (handle == nullptr) {
        throw EndpointError(ErrorKind::ObjectDisposed, "The SaiPlayback is disposed");
    }
    return static_cast<Sai::Playback*>(handle);
}

Sai::Recording* Recording(void* handle) {
    if (handle == nullptr) {
        throw EndpointError(ErrorKind::ObjectDisposed, "The SaiRecording is disposed");
    }
    return static_cast<Sai::Recording*>(handle);
}

std::string Text(const char* text) { return text != nullptr ? text : ""; }

// Copies text into buffer (size bytes, always ends with 0)
void Copy(const std::string& text, char* buffer, int size) {
    if (text.size() + 1 > static_cast<size_t>(size)) {
        ThrowArgument("The buffer is too small for \"" + text + "\"");
    }
    std::memcpy(buffer, text.c_str(), text.size() + 1);
}

}  // namespace

// ---------------------------------------------------------------- EPM815 setup

ENDPOINT_API int endpoint_sai_initialize(const char* port) { return Call([&] { Epm815::Sai::Initialize(Text(port)); }); }

ENDPOINT_API int endpoint_sai_uninitialize(const char* port) {
    return Call([&] { Epm815::Sai::UnInitialize(Text(port)); });
}

// The ALSA device names, in buffer (size bytes)
ENDPOINT_API int endpoint_sai_get_playback_device_name(const char* port, char* buffer, int size) {
    return Call([&] { Copy(Epm815::Sai::GetPlaybackDeviceName(Text(port)), buffer, size); });
}

ENDPOINT_API int endpoint_sai_get_recording_device_name(const char* port, char* buffer, int size) {
    return Call([&] { Copy(Epm815::Sai::GetRecordingDeviceName(Text(port)), buffer, size); });
}

// ---------------------------------------------------------------- SaiPlayback

// latency: the SAI's buffer as it came out; queue: what the queue holds
ENDPOINT_API int endpoint_saiplayback_create(const char* port, const char* device, int sampleRate, int channels,
                                             double queueSeconds, double latencySeconds, void** playback,
                                             double* actualLatency) {
    return Call([&] {
        auto p = new Sai::Playback(Text(port), Text(device), sampleRate, channels, queueSeconds, latencySeconds);
        *playback = p;
        *actualLatency = p->LatencySeconds();
    });
}

ENDPOINT_API int endpoint_saiplayback_dispose(void* playback) {
    return Call([&] {
        std::unique_ptr<Sai::Playback> p(Playback(playback));
        p->Dispose();  // reports a failure; deleted either way
    });
}

ENDPOINT_API int endpoint_saiplayback_start(void* playback) { return Call([&] { Playback(playback)->Start(); }); }

ENDPOINT_API int endpoint_saiplayback_stop(void* playback) { return Call([&] { Playback(playback)->Stop(); }); }

// count: samples (all channels); position: where the first one will be heard
ENDPOINT_API int endpoint_saiplayback_write(void* playback, const int16_t* samples, int count, int64_t* position) {
    return Call([&] { *position = Playback(playback)->Write(samples, static_cast<size_t>(count)); });
}

ENDPOINT_API int endpoint_saiplayback_clear(void* playback) { return Call([&] { Playback(playback)->Clear(); }); }

ENDPOINT_API int endpoint_saiplayback_position(void* playback, int64_t* position) {
    return Call([&] { *position = Playback(playback)->Position(); });
}

ENDPOINT_API int endpoint_saiplayback_end_position(void* playback, int64_t* position) {
    return Call([&] { *position = Playback(playback)->EndPosition(); });
}

ENDPOINT_API int endpoint_saiplayback_pending(void* playback, double* seconds) {
    return Call([&] { *seconds = Playback(playback)->PendingSeconds(); });
}

ENDPOINT_API int endpoint_saiplayback_wait_until_played(void* playback, double timeoutSeconds, int* played) {
    return Call([&] { *played = Playback(playback)->WaitUntilPlayed(timeoutSeconds) ? 1 : 0; });
}

ENDPOINT_API int endpoint_saiplayback_state(void* playback, int* running, int* underruns) {
    return Call([&] {
        auto p = Playback(playback);
        *running = p->IsRunning() ? 1 : 0;
        *underruns = p->Underruns();
    });
}

// ---------------------------------------------------------------- SaiRecording

ENDPOINT_API int endpoint_sairecording_create(const char* port, const char* device, const char* playbackDevice,
                                              int sampleRate, int channels, double latencySeconds, void** recording,
                                              double* actualLatency) {
    return Call([&] {
        auto r = new Sai::Recording(Text(port), Text(device), Text(playbackDevice), sampleRate, channels, latencySeconds);
        *recording = r;
        *actualLatency = r->LatencySeconds();
    });
}

ENDPOINT_API int endpoint_sairecording_dispose(void* recording) {
    return Call([&] {
        std::unique_ptr<Sai::Recording> r(Recording(recording));
        r->Dispose();  // reports a failure; deleted either way
    });
}

ENDPOINT_API int endpoint_sairecording_start(void* recording) { return Call([&] { Recording(recording)->Start(); }); }

ENDPOINT_API int endpoint_sairecording_stop(void* recording) { return Call([&] { Recording(recording)->Stop(); }); }

// count: samples (all channels) to fill; waits for all of them
ENDPOINT_API int endpoint_sairecording_read(void* recording, int16_t* samples, int count) {
    return Call([&] { Recording(recording)->Read(samples, static_cast<size_t>(count)); });
}

ENDPOINT_API int endpoint_sairecording_state(void* recording, int* running, int* overruns) {
    return Call([&] {
        auto r = Recording(recording);
        *running = r->IsRunning() ? 1 : 0;
        *overruns = r->Overruns();
    });
}

// ---------------------------------------------------------------- SoundPlayback, SoundRecording

// Any sound card by its name ("hw:1" from UsbHostController). The handles are the
// same objects as SaiPlayback's and SaiRecording's: the endpoint_saiplayback_* and
// endpoint_sairecording_* calls work on them.
ENDPOINT_API int endpoint_soundplayback_create(const char* device, int sampleRate, int channels, double queueSeconds,
                                               double latencySeconds, void** playback, double* actualLatency) {
    return Call([&] {
        auto name = Text(device);
        if (name.empty()) {
            ThrowArgument("deviceName is empty: give the sound card's name, for example \"hw:1\" from UsbHostController");
        }
        auto p = new Sai::Playback(name, name, sampleRate, channels, queueSeconds, latencySeconds, false, Sai::Kind::Sound);
        *playback = p;
        *actualLatency = p->LatencySeconds();
    });
}

ENDPOINT_API int endpoint_soundrecording_create(const char* device, int sampleRate, int channels, double latencySeconds,
                                                void** recording, double* actualLatency) {
    return Call([&] {
        auto name = Text(device);
        if (name.empty()) {
            ThrowArgument("deviceName is empty: give the sound card's name, for example \"hw:1\" from UsbHostController");
        }
        auto r = new Sai::Recording(name, name, "", sampleRate, channels, latencySeconds, Sai::Kind::Sound);
        *recording = r;
        *actualLatency = r->LatencySeconds();
    });
}
