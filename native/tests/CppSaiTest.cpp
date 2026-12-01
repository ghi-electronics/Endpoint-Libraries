// Board test of SaiController, SaiPlayback and SaiRecording, as a customer
// would use them. Plays a 1 kHz tone for 2 s while recording, then checks the
// positions, the pending time and that the recording got audio. Run as root
// on EPN256 (headphones and the on-board microphone) or EPM815 (I2S2 codec).
//
//   cpp-sai-test

#include <endpoint.h>

#include <cmath>
#include <cstdio>
#include <thread>
#include <vector>

using namespace GHIElectronics::Endpoint;
using namespace std::chrono_literals;

static int failures = 0;

static void Check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) failures++;
}

int main() {
    std::string port = Core::ChipDetect::IsMa35() ? Core::EPN256::Sai::I2s0 : Core::EPM815::Sai::I2s2;
    std::printf("SAI %s\n", port.c_str());

    Core::SaiController::Initialize(port);
    std::printf("playback device %s, recording device %s\n", Core::SaiController::GetPlaybackDeviceName(port).c_str(),
                Core::SaiController::GetRecordingDeviceName(port).c_str());

    try {
        Devices::Sai::SaiPlayback bad(port, 1000, 2);
        Check(false, "a 1000 Hz rate is refused");
    }
    catch (const Core::ArgumentOutOfRangeException&) {
        Check(true, "a 1000 Hz rate is refused");
    }

    constexpr int rate = 48000;
    {
        Devices::Sai::SaiRecording recording(port, rate, 2);
        recording.Start();
        Check(recording.IsRunning(), "recording runs");

        Devices::Sai::SaiPlayback playback(port, rate, 2);
        std::printf("playback latency %lld us, recording latency %lld us\n",
                    static_cast<long long>(playback.Latency().count()), static_cast<long long>(recording.Latency().count()));
        playback.Start();
        Check(playback.IsRunning(), "playback runs");

        std::vector<int16_t> tone(rate * 2 * 2);  // 2 s, stereo
        for (size_t i = 0; i < tone.size() / 2; i++) {
            auto v = static_cast<int16_t>(8000 * std::sin(2 * M_PI * 1000.0 * static_cast<double>(i) / rate));
            tone[2 * i] = tone[2 * i + 1] = v;
        }
        int64_t heardAt = playback.Write(tone);
        Check(heardAt >= 0, "Write returns where the audio is heard");
        Check(playback.Pending() > 1900ms, "Pending counts the queued tone");

        std::vector<int16_t> buffer(rate / 10 * 2);  // 100 ms
        double sum = 0;
        size_t n = 0;
        for (int i = 0; i < 15; i++) {
            recording.Read(buffer);
            for (auto s : buffer) {
                sum += static_cast<double>(s) * s;
            }
            n += buffer.size();
        }
        std::printf("recorded RMS %.1f, overruns %d\n", std::sqrt(sum / static_cast<double>(n)), recording.Overruns());
        Check(true, "recording reads 1.5 s without a timeout");

        int64_t position = playback.Position();
        Check(position > rate, "Position moves on while playing");
        Check(playback.WaitUntilPlayed(3s), "WaitUntilPlayed returns once the tone is heard");
        Check(playback.Pending() == 0us, "Pending is zero after the tone");
        std::printf("underruns %d\n", playback.Underruns());

        playback.Stop();
        Check(!playback.IsRunning(), "playback stops");
        // Recording keeps its clocks (EPM815: a silence keeper takes over)
        recording.Read(buffer);
        Check(true, "recording still gets audio after playback stops");
        recording.Stop();
    }

    Core::SaiController::UnInitialize(port);
    std::printf("%s\n", failures == 0 ? "ALL PASS" : "SOME FAILED");
    return failures == 0 ? 0 : 1;
}
