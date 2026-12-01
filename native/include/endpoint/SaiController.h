// Chip-neutral entry point for SAI (serial audio interface: I2S and TDM)
// setup. Call once before playing or recording on the SAI: it connects the
// SAI's pins and makes its sound card appear. Until then the pins are free.
// Dispatches via BoardSupport::Current().
//
// The SAI is a normal Linux sound card, so Devices::Sound::SoundDevice plays
// and records WAV files on it: give it GetPlaybackDeviceName and
// GetRecordingDeviceName. For live audio (a stream of samples, with low
// latency) use Devices::Sai::SaiPlayback and SaiRecording (endpoint/Sai.h).
//
//   using namespace GHIElectronics::Endpoint;
//   Core::SaiController::Initialize(Core::EPM815::Sai::I2s2);
//   Devices::Sound::SoundConnectionSettings settings;
//   settings.PlaybackDeviceName = Core::SaiController::GetPlaybackDeviceName(Core::EPM815::Sai::I2s2);
//   settings.RecordingDeviceName = Core::SaiController::GetRecordingDeviceName(Core::EPM815::Sai::I2s2);
//   auto sound = Devices::Sound::SoundDevice::Create(settings);
//   sound.Play("/data/hello.wav");
//
// Mirrors .NET's GHIElectronics.Endpoint.Core.SaiController.
#pragma once

#include <string>

#include "BoardSupport.h"

namespace GHIElectronics::Endpoint::Core {

struct SaiController {
    // Connects the SAI's pins and starts its sound card. Only the SAI's own
    // pins are claimed.
    static void Initialize(const std::string& port) { BoardSupport::Current().SaiInitialize(port); }

    // Gives the SAI's pins back, as they were before Initialize. Stop
    // playback and recording on it first.
    static void UnInitialize(const std::string& port) { BoardSupport::Current().SaiUnInitialize(port); }

    // The sound device that plays on the SAI, for SoundConnectionSettings::PlaybackDeviceName.
    // It converts any WAV format to what the SAI sends.
    static std::string GetPlaybackDeviceName(const std::string& port) {
        return BoardSupport::Current().SaiGetPlaybackDeviceName(port);
    }

    // The sound device that records from the SAI, for SoundConnectionSettings::RecordingDeviceName.
    // On an SAI whose recording runs on the playback clocks (EPM815's I2S2),
    // recording only gets data while something plays: use SaiRecording, which
    // keeps the clocks running by itself, or play at the same time.
    static std::string GetRecordingDeviceName(const std::string& port) {
        return BoardSupport::Current().SaiGetRecordingDeviceName(port);
    }

    // Sets the output volume of the codec on the SAI (headphone and speaker),
    // 0 (off) to 100 %. Initialize must have been called. On an SAI whose codec
    // is not part of the board (EPM815's I2S2), set the volume with the codec's
    // own driver (for example ES8311Controller::Volume).
    static void SetVolume(const std::string& port, int percent) { BoardSupport::Current().SaiSetVolume(port, percent); }

    // The output volume of the codec on the SAI, 0 to 100 %
    static int GetVolume(const std::string& port) { return BoardSupport::Current().SaiGetVolume(port); }

    // Sets the microphone gain of the codec on the SAI, in dB. Values outside the
    // codec's range are limited to it (EPN256's NAU8822: -12 to +35.25 dB).
    static void SetMicrophoneGainDb(const std::string& port, double decibels) {
        BoardSupport::Current().SaiSetMicrophoneGainDb(port, decibels);
    }
};

}  // namespace GHIElectronics::Endpoint::Core
