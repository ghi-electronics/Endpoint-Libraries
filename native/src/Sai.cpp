// SaiPlayback, SaiRecording and the clocks keeper for Python and C++: a port
// of .NET's GHIElectronics.Endpoint.Devices.Sai (SaiPlayback.cs,
// SaiRecording.cs, SaiClocks.cs, Alsa.cs). Keep the two in step: same
// checks, same messages, same behavior.

#include "Sai.h"

#include <dlfcn.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <map>
#include <memory>

#include "Errors.h"

namespace GHIElectronics::Endpoint::Internal::Sai {

namespace {

// ---------------------------------------------------------------- ALSA

// The ALSA calls SaiPlayback and SaiRecording need, from the board's libasound.so.2
struct Alsa {
    int (*pcm_open)(void** pcm, const char* name, int stream, int mode);
    int (*pcm_close)(void* pcm);
    int (*pcm_set_params)(void* pcm, int format, int access, unsigned channels, unsigned rate, int softResample,
                          unsigned latency);
    int (*pcm_get_params)(void* pcm, unsigned long* bufferSize, unsigned long* periodSize);
    long (*pcm_writei)(void* pcm, const void* buffer, unsigned long frames);
    long (*pcm_readi)(void* pcm, void* buffer, unsigned long frames);
    int (*pcm_wait)(void* pcm, int timeout);
    int (*pcm_delay)(void* pcm, long* frames);
    int (*pcm_recover)(void* pcm, int error, int silent);
    int (*pcm_prepare)(void* pcm);
    int (*pcm_start)(void* pcm);
    int (*pcm_drop)(void* pcm);
    const char* (*strerror)(int error);
};

constexpr int StreamPlayback = 0, StreamCapture = 1;
constexpr int FormatS16Le = 2;
constexpr int AccessReadWriteInterleaved = 3;

const Alsa& Library() {
    static Alsa alsa{};
    static std::once_flag loaded;
    static std::string problem;
    std::call_once(loaded, [] {
        void* library = dlopen("libasound.so.2", RTLD_NOW | RTLD_LOCAL);
        if (library == nullptr) {
            problem = "The board has no sound library (libasound.so.2)";
            return;
        }
        auto get = [&](auto& function, const char* name) {
            function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(dlsym(library, name));
            if (function == nullptr && problem.empty()) {
                problem = std::string("The board's sound library has no ") + name;
            }
        };
        get(alsa.pcm_open, "snd_pcm_open");
        get(alsa.pcm_close, "snd_pcm_close");
        get(alsa.pcm_set_params, "snd_pcm_set_params");
        get(alsa.pcm_get_params, "snd_pcm_get_params");
        get(alsa.pcm_writei, "snd_pcm_writei");
        get(alsa.pcm_readi, "snd_pcm_readi");
        get(alsa.pcm_wait, "snd_pcm_wait");
        get(alsa.pcm_delay, "snd_pcm_delay");
        get(alsa.pcm_recover, "snd_pcm_recover");
        get(alsa.pcm_prepare, "snd_pcm_prepare");
        get(alsa.pcm_start, "snd_pcm_start");
        get(alsa.pcm_drop, "snd_pcm_drop");
        get(alsa.strerror, "snd_strerror");
    });
    if (!problem.empty()) {
        ThrowNotSupported(problem);
    }
    return alsa;
}

// "what: ALSA's reason"
[[noreturn]] void ThrowAlsa(const std::string& what, int error) {
    const char* reason = Library().strerror(error);
    ThrowIO(what + ": " + (reason != nullptr ? reason : "error " + std::to_string(error)));
}

// The class name users see in messages: SaiPlayback, SoundRecording, ...
std::string ClassName(Kind kind, bool playback) {
    return std::string(kind == Kind::Sai ? "Sai" : "Sound") + (playback ? "Playback" : "Recording");
}

// The ALSA name to open. A sound card's "hw:1" is the card as it is, which may
// not take the rate or channels asked for; "plughw:1" converts what it needs to
// (the same rule as SoundDevice, Sound.cpp).
std::string PcmName(Kind kind, const std::string& device) {
    return kind == Kind::Sound && device.rfind("hw:", 0) == 0 ? "plug" + device : device;
}

// Opens device for 16-bit interleaved samples. Explains the usual mistakes
// (SAI not initialized, sound card unplugged, device in use).
void* OpenPcm(Kind kind, const std::string& port, const std::string& device, int stream, int sampleRate, int channels,
              double latencySeconds) {
    const Alsa& alsa = Library();
    bool playback = stream == StreamPlayback;
    std::string direction = playback ? "playback" : "recording";
    void* pcm = nullptr;
    int r = alsa.pcm_open(&pcm, PcmName(kind, device).c_str(), stream, 0);
    if (r < 0) {
        if (r == -ENOENT || r == -ENODEV) {
            if (kind == Kind::Sai) {
                ThrowInvalidOperation(port + " has no sound card: call SaiController.Initialize(" + port + ") first");
            }
            ThrowInvalidOperation(port + " is not a sound card on this board (unplugged, or not the name UsbHostController gave)");
        }
        if (r == -EBUSY) {
            ThrowInvalidOperation(port + " " + direction + " is in use by another program (or another " +
                                  ClassName(kind, playback) + ")");
        }
        ThrowAlsa("Cannot open " + port + " " + direction, r);
    }

    auto microseconds = static_cast<unsigned>(std::clamp(latencySeconds * 1e6, 1000.0, 2'000'000.0));
    r = alsa.pcm_set_params(pcm, FormatS16Le, AccessReadWriteInterleaved, static_cast<unsigned>(channels),
                            static_cast<unsigned>(sampleRate), 1, microseconds);
    if (r < 0) {
        alsa.pcm_close(pcm);
        ThrowAlsa(port + " cannot " + (playback ? "play " : "record ") + std::to_string(channels) + " channel(s) at " +
                      std::to_string(sampleRate) + " Hz",
                  r);
    }
    return pcm;
}

void CheckArguments(int sampleRate, int channels) {
    if (sampleRate < 8000 || sampleRate > 192000) {
        ThrowArgumentOutOfRange("sampleRate: 8000 to 192000 Hz (got " + std::to_string(sampleRate) + ")");
    }
    if (channels < 1 || channels > 2) {
        ThrowArgumentOutOfRange("channels: 1 or 2 (got " + std::to_string(channels) + ")");
    }
}

[[noreturn]] void ThrowDisposed(const char* name) {
    throw EndpointError(ErrorKind::ObjectDisposed, std::string("The ") + name + " is disposed");
}

// ---------------------------------------------------------------- Clocks

// Keeps an SAI's clocks running while it records. The SAI's recording runs on
// its playback clocks, which only run while playback runs: when a recording
// starts and nothing plays, this starts a playback of silence, and hands the
// SAI over when the program opens its own SaiPlayback. Within this program only.
namespace Clocks {

struct State {
    Playback* playback = nullptr;      // the program's
    std::unique_ptr<Playback> keeper;  // ours, silence
    int recordings = 0;
    int rate = 0;
    std::string playbackDevice;
};

std::mutex& Gate() {
    static std::mutex gate;
    return gate;
}

State& Get(const std::string& port) {
    static std::map<std::string, State> ports;
    return ports[port];
}

std::unique_ptr<Playback> StartKeeper(const std::string& port, const std::string& device, int rate) {
    auto keeper = std::make_unique<Playback>(port, device, rate, 2, 0, 0.04, true);
    keeper->Start();
    return keeper;
}

// Before a program's SaiPlayback opens the device
void PlaybackOpening(const std::string& port, int rate) {
    std::lock_guard<std::mutex> lock(Gate());
    auto& s = Get(port);
    if (s.playback != nullptr) {
        ThrowInvalidOperation(port + " already has a SaiPlayback: dispose it first");
    }
    if (s.recordings > 0 && s.rate != rate) {
        ThrowInvalidOperation(port + " records at " + std::to_string(s.rate) +
                              " Hz: playback must use the same rate (they share the clocks)");
    }
    s.keeper.reset();
}

// Once a program's SaiPlayback has opened the device
void PlaybackOpened(const std::string& port, Playback* playback) {
    bool start;
    {
        std::lock_guard<std::mutex> lock(Gate());
        auto& s = Get(port);
        s.playback = playback;
        start = s.recordings > 0;
    }
    if (start) {
        playback->Start();  // silence until the program writes: the recording keeps its clocks
    }
}

// When a program's SaiPlayback is disposed, or could not open (nullptr)
void PlaybackClosed(const std::string& port, Playback* playback) {
    std::lock_guard<std::mutex> lock(Gate());
    auto& s = Get(port);
    if (s.playback != playback) {
        return;
    }
    s.playback = nullptr;
    if (s.recordings > 0) {
        s.keeper = StartKeeper(port, s.playbackDevice, s.rate);
    }
}

// Before a recording starts: makes sure the clocks run, at its rate
void RecordingStarting(const std::string& port, int rate, const std::string& playbackDevice) {
    Playback* toStart = nullptr;
    {
        std::lock_guard<std::mutex> lock(Gate());
        auto& s = Get(port);
        int playbackRate = s.playback != nullptr ? s.playback->SampleRate() : (s.recordings > 0 ? s.rate : rate);
        if (playbackRate != rate) {
            ThrowInvalidOperation(port + " plays at " + std::to_string(playbackRate) +
                                  " Hz: recording must use the same rate (they share the clocks)");
        }
        s.rate = rate;
        s.playbackDevice = playbackDevice;
        s.recordings++;
        if (s.playback != nullptr) {
            if (!s.playback->IsRunning()) {
                toStart = s.playback;
            }
        }
        else if (s.keeper == nullptr) {
            try {
                s.keeper = StartKeeper(port, playbackDevice, rate);
            }
            catch (...) {
                s.recordings--;
                throw;
            }
        }
    }
    if (toStart != nullptr) {
        toStart->Start();
    }
}

// When a recording stops
void RecordingStopped(const std::string& port) {
    std::lock_guard<std::mutex> lock(Gate());
    auto& s = Get(port);
    if (s.recordings == 0) {
        return;
    }
    if (--s.recordings == 0) {
        s.keeper.reset();
    }
}

}  // namespace Clocks

}  // namespace

// ---------------------------------------------------------------- Playback

Playback::Playback(const std::string& port, const std::string& device, int sampleRate, int channels, double queueSeconds,
                   double latencySeconds, bool keeper, Kind kind)
    : port(port), sampleRate(sampleRate), channels(channels), keeper(keeper), kind(kind) {
    CheckArguments(sampleRate, channels);
    if (!keeper && (queueSeconds < 0.01 || queueSeconds > 600)) {
        ThrowArgumentOutOfRange("queueLength: 10 ms to 10 minutes");
    }
    queueLength = keeper ? 0 : queueSeconds;
    queue.resize(keeper ? 0 : static_cast<size_t>(static_cast<int64_t>(queueSeconds * sampleRate) * channels));

    // Only an SAI shares its clocks between playback and recording
    bool clocks = !keeper && kind == Kind::Sai;
    if (clocks) {
        Clocks::PlaybackOpening(port, sampleRate);
    }
    try {
        pcm = OpenPcm(kind, port, device, StreamPlayback, sampleRate, channels, latencySeconds);
    }
    catch (...) {
        if (clocks) {
            Clocks::PlaybackClosed(port, nullptr);  // a running recording gets its clocks back
        }
        throw;
    }
    unsigned long bufferFrames = 0, period = 0;
    if (Library().pcm_get_params(pcm, &bufferFrames, &period) < 0 || period == 0) {
        bufferFrames = static_cast<unsigned long>(sampleRate / 25);
        period = bufferFrames / 4;
    }
    periodFrames = static_cast<int>(period);
    latency = static_cast<double>(bufferFrames) / sampleRate;
    if (clocks) {
        Clocks::PlaybackOpened(port, this);
    }
}

Playback::~Playback() {
    try {
        Dispose();
    }
    catch (...) {
    }
}

void Playback::ThrowIfDisposed() const {
    if (disposed) {
        ThrowDisposed(ClassName(kind, true).c_str());
    }
}

void Playback::ThrowIfFailed() const {
    if (!failure.empty()) {
        ThrowIO(failure);
    }
}

void Playback::Start() {
    std::lock_guard<std::mutex> lock(gate);
    ThrowIfDisposed();
    if (running) {
        return;
    }
    if (sender.joinable()) {
        sender.join();  // the sender that stopped on a failure
    }
    committed = sent = heardAtLastCheck = lastPosition = audioEnd = 0;
    lastCheck = std::chrono::steady_clock::now();
    failure.clear();
    int r = Library().pcm_prepare(pcm);
    if (r < 0) {
        ThrowAlsa("Cannot start " + port + " playback", r);
    }
    running = true;
    sender = std::thread([this] { Send(); });
}

void Playback::Stop() {
    std::thread thread;
    bool wasRunning;
    {
        std::lock_guard<std::mutex> lock(gate);
        wasRunning = running;
        running = false;
        thread = std::move(sender);
        changed.notify_all();
    }
    if (thread.joinable()) {
        thread.join();
    }
    if (!wasRunning) {
        return;
    }
    Library().pcm_drop(pcm);
    std::lock_guard<std::mutex> lock(gate);
    head = count = 0;
}

int64_t Playback::Write(const int16_t* samples, size_t length) {
    if (length % static_cast<size_t>(channels) != 0) {
        ThrowArgument("Give whole frames: a multiple of " + std::to_string(channels) + " samples");
    }
    std::unique_lock<std::mutex> lock(gate);
    ThrowIfDisposed();
    ThrowIfFailed();
    int64_t start = committed + static_cast<int64_t>(count) / channels;
    audioEnd = start + static_cast<int64_t>(length) / channels;
    while (length > 0) {
        size_t free = queue.size() - count;
        if (free == 0) {
            if (!running) {
                ThrowInvalidOperation("The queue is full and playback is not running: call Start");
            }
            changed.wait(lock);
            ThrowIfDisposed();
            ThrowIfFailed();
            continue;
        }
        size_t n = std::min(free, length);
        size_t tail = (head + count) % queue.size();
        size_t first = std::min(n, queue.size() - tail);
        std::memcpy(&queue[tail], samples, first * sizeof(int16_t));
        std::memcpy(&queue[0], samples + first, (n - first) * sizeof(int16_t));
        count += n;
        samples += n;
        length -= n;
    }
    return start;
}

void Playback::Clear() {
    std::lock_guard<std::mutex> lock(gate);
    head = count = 0;
    audioEnd = std::min(audioEnd, committed);  // what reached the SAI still plays
    changed.notify_all();
}

int64_t Playback::PositionLocked() {
    if (!running && sent == 0) {
        return 0;
    }
    // The SAI's delay was read after the last write; the time since moves it on
    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - lastCheck).count();
    int64_t position = heardAtLastCheck + static_cast<int64_t>(elapsed * sampleRate);
    position = position < lastPosition ? lastPosition : (position > sent ? sent : position);
    lastPosition = position;
    return position;
}

int64_t Playback::Position() {
    std::lock_guard<std::mutex> lock(gate);
    return PositionLocked();
}

int64_t Playback::EndPosition() {
    std::lock_guard<std::mutex> lock(gate);
    return std::max(committed + static_cast<int64_t>(count) / channels, PositionLocked());
}

double Playback::PendingSeconds() {
    std::lock_guard<std::mutex> lock(gate);
    return static_cast<double>(std::max<int64_t>(0, audioEnd - PositionLocked())) / sampleRate;
}

bool Playback::WaitUntilPlayed(double timeoutSeconds) {
    auto started = std::chrono::steady_clock::now();
    while (true) {
        {
            std::lock_guard<std::mutex> lock(gate);
            ThrowIfFailed();
            if (PositionLocked() >= audioEnd) {  // not the silence sent after it
                return true;
            }
        }
        if (!running || std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() >= timeoutSeconds) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

void Playback::Send() {
    const Alsa& alsa = Library();
    std::vector<int16_t> chunk(static_cast<size_t>(periodFrames) * channels);
    try {
        while (running) {
            {
                std::lock_guard<std::mutex> lock(gate);
                size_t n = std::min(count, chunk.size());
                if (n > 0) {
                    size_t first = std::min(n, queue.size() - head);
                    std::memcpy(chunk.data(), &queue[head], first * sizeof(int16_t));
                    std::memcpy(chunk.data() + first, &queue[0], (n - first) * sizeof(int16_t));
                    head = (head + n) % queue.size();
                    count -= n;
                }
                std::fill(chunk.begin() + static_cast<std::ptrdiff_t>(n), chunk.end(), 0);
                committed += periodFrames;
                changed.notify_all();
            }

            int done = 0;
            while (done < periodFrames && running) {
                long r = alsa.pcm_writei(pcm, chunk.data() + static_cast<size_t>(done) * channels,
                                         static_cast<unsigned long>(periodFrames - done));
                if (r < 0) {
                    if (r == -EPIPE) {
                        underruns++;
                    }
                    int recovered = alsa.pcm_recover(pcm, static_cast<int>(r), 1);
                    if (recovered < 0) {
                        ThrowAlsa(port + " playback stopped", recovered);
                    }
                    continue;
                }
                done += static_cast<int>(r);
            }

            long delay = 0;
            bool hasDelay = alsa.pcm_delay(pcm, &delay) == 0;
            std::lock_guard<std::mutex> lock(gate);
            sent += periodFrames;
            heardAtLastCheck = hasDelay ? sent - std::max<int64_t>(0, delay) : sent - periodFrames;
            lastCheck = std::chrono::steady_clock::now();
        }
    }
    catch (const std::exception& e) {
        std::lock_guard<std::mutex> lock(gate);
        failure = e.what();
        running = false;
        changed.notify_all();
    }
}

void Playback::Dispose() {
    if (disposed) {
        return;
    }
    Stop();
    {
        std::lock_guard<std::mutex> lock(gate);
        disposed = true;
        changed.notify_all();
    }
    if (pcm != nullptr) {
        Library().pcm_close(pcm);
        pcm = nullptr;
    }
    if (!keeper && kind == Kind::Sai) {
        Clocks::PlaybackClosed(port, this);
    }
}

// ---------------------------------------------------------------- Recording

Recording::Recording(const std::string& port, const std::string& device, const std::string& playbackDevice, int sampleRate,
                     int channels, double latencySeconds, Kind kind)
    : port(port), playbackDevice(playbackDevice), sampleRate(sampleRate), channels(channels), kind(kind) {
    CheckArguments(sampleRate, channels);
    pcm = OpenPcm(kind, port, device, StreamCapture, sampleRate, channels, latencySeconds);
    unsigned long bufferFrames = 0, period = 0;
    latency = Library().pcm_get_params(pcm, &bufferFrames, &period) == 0 ? static_cast<double>(bufferFrames) / sampleRate
                                                                          : latencySeconds;
}

Recording::~Recording() {
    try {
        Dispose();
    }
    catch (...) {
    }
}

void Recording::Start() {
    if (disposed) {
        ThrowDisposed(ClassName(kind, false).c_str());
    }
    if (running) {
        return;
    }
    bool clocks = kind == Kind::Sai;  // a sound card records on its own clock
    if (clocks) {
        Clocks::RecordingStarting(port, sampleRate, playbackDevice);
    }
    const Alsa& alsa = Library();
    int r = alsa.pcm_prepare(pcm);
    if (r >= 0) {
        r = alsa.pcm_start(pcm);
    }
    if (r < 0) {
        if (clocks) {
            Clocks::RecordingStopped(port);
        }
        ThrowAlsa("Cannot start " + port + " recording", r);
    }
    running = true;
}

void Recording::Stop() {
    if (!running) {
        return;
    }
    running = false;
    Library().pcm_drop(pcm);
    if (kind == Kind::Sai) {
        Clocks::RecordingStopped(port);
    }
}

void Recording::Read(int16_t* samples, size_t length) {
    if (disposed) {
        ThrowDisposed(ClassName(kind, false).c_str());
    }
    if (!running) {
        ThrowInvalidOperation("Call Start first");
    }
    if (length % static_cast<size_t>(channels) != 0) {
        ThrowArgument("Give whole frames: a multiple of " + std::to_string(channels) + " samples");
    }
    const Alsa& alsa = Library();
    size_t frames = length / static_cast<size_t>(channels);
    size_t done = 0;
    while (done < frames) {
        int ready = alsa.pcm_wait(pcm, 1000);
        if (ready == 0) {
            throw EndpointError(ErrorKind::Timeout, "No audio from " + port + " for 1 s" +
                                                        (kind == Kind::Sai ? ": its clocks do not run" : ""));
        }
        long r = ready < 0 ? ready : alsa.pcm_readi(pcm, samples + done * channels, frames - done);
        if (r < 0) {
            if (r == -EPIPE) {
                overruns++;
            }
            int recovered = alsa.pcm_recover(pcm, static_cast<int>(r), 1);
            if (recovered < 0) {
                ThrowAlsa(port + " recording stopped", recovered);
            }
            alsa.pcm_start(pcm);
            continue;
        }
        done += static_cast<size_t>(r);
    }
}

void Recording::Dispose() {
    if (disposed) {
        return;
    }
    Stop();
    disposed = true;
    if (pcm != nullptr) {
        Library().pcm_close(pcm);
        pcm = nullptr;
    }
}

}  // namespace GHIElectronics::Endpoint::Internal::Sai
