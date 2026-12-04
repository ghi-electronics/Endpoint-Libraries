#pragma once

// Live audio for Python and C++ on an SAI (I2S and TDM): the same classes as
// .NET's GHIElectronics.Endpoint.Devices.Sai (SaiPlayback, SaiRecording), with
// the same behavior. The board's Sai class (EPM815.Sai, EPN256.Sai) connects
// the pins and starts the sound card; these play and record on it through the
// board's ALSA library (libasound.so.2), loaded the first time a program uses them.
//
// The same engine plays and records on any other sound card, such as a USB one
// (SoundPlayback, SoundRecording in all three languages, .NET included): Kind::Sound
// opens the device by its name and leaves out what is SAI-only (the clocks keeper).

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace GHIElectronics::Endpoint::Internal::Sai {

// Sai: an SAI, named by its port (EPN256.Sai.I2s0); its recording may need the clocks keeper.
// Sound: any other sound card, named by its device ("hw:1" from UsbHostController); no keeper.
enum class Kind { Sai, Sound };

// Plays 16-bit samples, written as they come. From Start until Stop the SAI
// sends without a break: queued samples, or silence while the queue is empty.
// Positions are frames counted from Start.
class Playback {
public:
    // Kind::Sai: port is the SAI, device its playback device (SaiController.GetPlaybackDeviceName).
    // Kind::Sound: port and device are both the sound card's name, as the user gave it.
    // keeper: our own silence that keeps a recording's clocks running (no queue).
    Playback(const std::string& port, const std::string& device, int sampleRate, int channels, double queueSeconds,
             double latencySeconds, bool keeper = false, Kind kind = Kind::Sai);
    ~Playback();
    Playback(const Playback&) = delete;
    Playback& operator=(const Playback&) = delete;

    void Start();
    void Stop();
    // Queues interleaved samples (whole frames); waits only while the queue is full.
    // Returns the position at which the first sample will be heard.
    int64_t Write(const int16_t* samples, size_t count);
    void Clear();
    int64_t Position();
    int64_t EndPosition();
    double PendingSeconds();
    bool WaitUntilPlayed(double timeoutSeconds);
    void Dispose();

    const std::string& Port() const { return port; }
    int SampleRate() const { return sampleRate; }
    int Channels() const { return channels; }
    double LatencySeconds() const { return latency; }
    double QueueSeconds() const { return queueLength; }
    bool IsRunning() const { return running; }
    int Underruns() const { return underruns; }

private:
    void Send();
    void ThrowIfDisposed() const;
    void ThrowIfFailed() const;
    int64_t PositionLocked();

    std::string port;
    int sampleRate, channels;
    bool keeper;
    Kind kind;
    double queueLength = 0, latency = 0;
    std::vector<int16_t> queue;
    int periodFrames = 0;
    void* pcm = nullptr;

    std::mutex gate;
    std::condition_variable changed;
    size_t head = 0, count = 0;     // queued samples in the ring
    int64_t committed = 0;          // frames handed to the sender (audio and silence)
    int64_t audioEnd = 0;           // position just after the last written sample
    int64_t sent = 0;               // frames given to the SAI
    int64_t heardAtLastCheck = 0;   // sent - SAI delay, at lastCheck
    std::chrono::steady_clock::time_point lastCheck;
    int64_t lastPosition = 0;
    std::thread sender;
    std::atomic<bool> running{false};
    std::atomic<int> underruns{0};
    std::string failure;            // why the sender stopped, empty if it did not fail
    bool disposed = false;
};

// Records 16-bit samples, read as they come. On an SAI whose recording runs
// on the playback clocks (EPM815's I2S2), Start keeps the clocks running.
class Recording {
public:
    // device: the recording device; playbackDevice: the SAI's playback device,
    // for the silence that keeps the clocks running when nothing plays (Kind::Sai only)
    Recording(const std::string& port, const std::string& device, const std::string& playbackDevice, int sampleRate,
              int channels, double latencySeconds, Kind kind = Kind::Sai);
    ~Recording();
    Recording(const Recording&) = delete;
    Recording& operator=(const Recording&) = delete;

    void Start();
    void Stop();
    // Fills samples (whole frames), waiting for them as needed
    void Read(int16_t* samples, size_t count);
    void Dispose();

    const std::string& Port() const { return port; }
    int SampleRate() const { return sampleRate; }
    int Channels() const { return channels; }
    double LatencySeconds() const { return latency; }
    bool IsRunning() const { return running; }
    int Overruns() const { return overruns; }

private:
    std::string port, playbackDevice;
    int sampleRate, channels;
    Kind kind;
    double latency = 0;
    void* pcm = nullptr;
    bool running = false;
    bool disposed = false;
    int overruns = 0;
};

}  // namespace GHIElectronics::Endpoint::Internal::Sai
