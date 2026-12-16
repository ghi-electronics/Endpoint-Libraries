// Low power and restart of Endpoint, with the same API as TinyCLR's Power
// (and the .NET GHIElectronics.Endpoint.Native):
//
//   using namespace GHIElectronics::Endpoint::Core;
//   using namespace GHIElectronics::Endpoint::Native;
//
//   if (Power::GetResetSource() == ResetSource::LowPowerRtc) {
//       // woken by the RTC
//   }
//
//   Power::WakeupEdge = WakeupEdge::Falling;
//   Power::Shutdown(EPDomino24::WakeupPin::PA0, std::chrono::system_clock::now() + std::chrono::minutes(10));
//
// The board's USB connection to the PC ends while the board sleeps or is off,
// so a debugging session ends too. The RESET button always starts the board
// again. To keep the RTC's time while the board is off, charge its backup
// supercapacitor with RtcController::SetChargeMode.
//
// DeviceInformation tells the firmware version and what starts at boot:
//
//   std::cout << "Firmware " << DeviceInformation::Version() << "\n";
//   DeviceInformation::EnableAutoRun("/data/apps/MyApp/MyApp");
#pragma once

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <optional>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include "Core.h"

namespace GHIElectronics::Endpoint::Native {

// Reasons reported by Power::GetResetSource
enum class ResetSource : uint32_t {
    Other = 0,
    PowerOn = 1,             // power was connected
    ResetPin = 2,            // the RESET button, also to wake the board from Power::Shutdown
    BrownoutReset = 4,       // the supply dipped below the brown-out threshold
    SystemReset = 8,         // a software restart, for example Power::Reset
    WatchdogReset = 16,      // the watchdog expired without being reset
    LowPowerRtc = 32,        // woken from Power::Shutdown by the RTC at the wakeup time
    LowPowerWakeupPin = 64,  // woken from Power::Shutdown by a wakeup pin
};

// Polarity of the wakeup pins
enum class WakeupEdge : uint32_t {
    Falling = 0,  // the pin gets a pull-up
    Rising = 1,   // the pin gets a pull-down
};

class Power {
public:
    using TimePoint = std::chrono::system_clock::time_point;

    // Polarity used by Shutdown when waking from a pin. Applies to every pin in the wakeup mask.
    static inline Native::WakeupEdge WakeupEdge = Native::WakeupEdge::Falling;

    // Restarts the board. The program runs again if it is set to start at boot.
    static void Reset() { Core::detail::Check(endpoint_power_reset()); }

    // Pauses the board in low power until a watched GPIO pin changes (one with
    // a callback or WaitForEvent for its edge). Then returns, with the program
    // and its state as they were.
    static void Sleep() { Sleep(TimePoint::max()); }

    // The same, or until the wakeup time, within a month; TimePoint::max() for pins only
    static void Sleep(TimePoint wakeupTime) { Core::detail::Check(endpoint_power_sleep(Milliseconds(wakeupTime))); }

    // Powers the board off until one of the wakeup pins changes with
    // Power::WakeupEdge or the RTC reaches the wakeup time. The board then
    // starts again from the beginning: GetResetSource tells which woke it.
    // Does not return.
    //
    // wakeupPins: OR-combined WakeupPin values of the board, for example
    // EPM815::WakeupPin::PA0 | EPM815::WakeupPin::PC13, or 0 for the RTC only.
    // wakeupTime: when the RTC starts the board, within a month;
    // TimePoint::max() for pins only.
    //
    // Throws ArgumentException when there is no wakeup source, or when
    // wakeupPins has a value that is not a WakeupPin.
    static void Shutdown(int wakeupPins, TimePoint wakeupTime) {
        Core::detail::Check(
            endpoint_power_shutdown(wakeupPins, static_cast<int>(Power::WakeupEdge), Milliseconds(wakeupTime)));
    }

    // Why the board started this time
    static ResetSource GetResetSource() {
        int source = 0;
        Core::detail::Check(endpoint_power_get_reset_source(&source));
        return static_cast<ResetSource>(source);
    }

private:
    static int64_t Milliseconds(TimePoint time) {
        if (time == TimePoint::max()) {
            return -1;
        }
        return std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count();
    }
};

// Board identity, firmware version, and what starts at boot (the same as .NET's
// and Python's DeviceInformation)
class DeviceInformation {
public:
    // Firmware version, for example 0.5.8.0. Empty if the firmware did not stamp one.
    static std::string Version() { return OsRelease("VERSION_ID"); }

    // Date the firmware was built, as yyyy-MM-dd. Empty if the firmware did not stamp one.
    static std::string Build() { return OsRelease("BUILD_ID"); }

    // Makes the given program start at boot, in its own folder. Replaces any
    // program already set. path: the full path on the board, for example
    // /data/apps/MyApp/MyApp.
    static void EnableAutoRun(const std::string& path) {
        mkdir("/data/config", 0755);
        auto slash = path.rfind('/');
        std::string folder = slash == std::string::npos || slash == 0 ? "/" : path.substr(0, slash);
        std::string text = "{\"path\":\"" + Escape(path) + "\",\"args\":[],\"env\":{},\"cwd\":\"" + Escape(folder) + "\"}";
        std::string temp = std::string(AutoRunFile) + ".tmp";
        int fd = open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (fd < 0) {
            throw Core::IOException("Cannot write " + temp);
        }
        bool written = write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size());
        fsync(fd);  // on the card now: a reset right after keeps it
        close(fd);
        if (!written || rename(temp.c_str(), AutoRunFile) != 0) {
            throw Core::IOException(std::string("Cannot write ") + AutoRunFile);
        }
        sync();
    }

    // Stops any program from starting at boot.
    static void DisableAutoRun() {
        unlink(AutoRunFile);
        sync();  // on the card now: a reset right after keeps it
    }

    // The program set to start at boot, or none.
    static std::optional<std::string> AutoRun() {
        std::ifstream file(AutoRunFile);
        if (!file) {
            return std::nullopt;
        }
        std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        // {"path": "...", ...}: the value of "path", with \" and \\ undone
        auto key = text.find("\"path\"");
        auto colon = key == std::string::npos ? key : text.find(':', key);
        auto quote = colon == std::string::npos ? colon : text.find('"', colon);
        if (quote == std::string::npos) {
            return std::nullopt;
        }
        std::string value;
        for (size_t i = quote + 1; i < text.size() && text[i] != '"'; i++) {
            if (text[i] == '\\' && i + 1 < text.size()) {
                i++;
            }
            value += text[i];
        }
        return value;
    }

    // True when the board started from a removable SD card, false when it
    // started from the on-board eMMC.
    static bool SdBoot() {
        // The card holding the board's storage (the root is a system image file)
        std::string source = MountSource("/storage");
        if (source.empty()) {
            source = MountSource("/");
        }
        if (source.rfind("/dev/", 0) != 0) {
            return false;
        }
        std::string partition = source.substr(5);
        DIR* dir = opendir("/sys/block");
        if (!dir) {
            return false;
        }
        std::string disk;
        while (dirent* entry = readdir(dir)) {
            std::string name = entry->d_name;
            struct stat st;
            if (name == partition || stat(("/sys/block/" + name + "/" + partition).c_str(), &st) == 0) {
                disk = name;
                break;
            }
        }
        closedir(dir);
        std::ifstream type("/sys/block/" + disk + "/device/type");
        std::string text;
        return !disk.empty() && std::getline(type, text) && text.rfind("SD", 0) == 0;
    }

private:
    static constexpr const char* AutoRunFile = "/data/config/autostart.json";

    static std::string OsRelease(const std::string& key) {
        std::ifstream file("/etc/os-release");
        std::string line;
        while (std::getline(file, line)) {
            if (line.rfind(key + "=", 0) == 0) {
                std::string value = line.substr(key.size() + 1);
                return value.size() >= 2 && value.front() == '"' ? value.substr(1, value.size() - 2) : value;
            }
        }
        return "";
    }

    static std::string MountSource(const std::string& point) {
        std::ifstream mounts("/proc/mounts");
        std::string device, where, rest;
        while (mounts >> device >> where && std::getline(mounts, rest)) {
            if (where == point) {
                return device;
            }
        }
        return "";
    }

    static std::string Escape(const std::string& text) {
        std::string out;
        for (char c : text) {
            if (c == '"' || c == '\\') {
                out += '\\';
            }
            out += c;
        }
        return out;
    }
};

}  // namespace GHIElectronics::Endpoint::Native
