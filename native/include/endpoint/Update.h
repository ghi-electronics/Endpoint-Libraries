// In-field update, with the same API as TinyCLR (and the .NET
// GHIElectronics.Endpoint.Update): installs an update package (.epu) from any
// stream, a network download, a USB drive, an SD card. The package can hold
// the firmware from GHI Electronics, the application, or both; endpoint-cli
// makes application packages ("endpoint-cli pack app").
//
//   using namespace GHIElectronics::Endpoint::Update;
//
//   std::ifstream file("/data/MyProduct-1.2.0.epu", std::ios::binary);
//   InFieldUpdate update;
//   update.Load(file);
//   std::cout << "Installing " << update.VerifyApplication().value_or("") << "\n";
//   update.FlashAndReset();
//
// Load reads and checks the whole package; nothing on the board changes until
// FlashAndReset. After the restart the new version must keep running for 30
// seconds (and the application, if it starts at boot) or the board goes back
// to the previous version by itself.

#pragma once

#include <cstdint>
#include <functional>
#include <istream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "Core.h"
#include "detail/Handle.h"

namespace GHIElectronics::Endpoint::Update {

// The board refused an update package or could not install it. Reason() is
// why: wrong-board, not-enough-space, invalid-signature (firmware not signed
// by GHI Electronics), wrong-key (application not made with this board's
// project key), older-version, firmware-too-old (the application needs newer
// firmware), wrong-base (a changed-files package for another installed
// version), corrupted, or internal.
class InFieldUpdateException : public std::runtime_error {
public:
    InFieldUpdateException(std::string reason, const std::string& message)
        : std::runtime_error(message), reason_(std::move(reason)) {}
    const std::string& Reason() const { return reason_; }

private:
    std::string reason_;
};

class InFieldUpdate {
public:
    // Throws NotImplementedException on a board without in-field update
    InFieldUpdate() {
        void* handle = nullptr;
        Core::detail::Check(endpoint_update_create(&handle));
        handle_ = Handle(handle);
    }

    // Accept a package older than what the board runs (false: refused)
    bool AllowOlderVersion() const { return allowOlder_; }
    void AllowOlderVersion(bool allow) { allowOlder_ = allow; }

    // Reads the whole package from stream and checks it: for this board,
    // enough space, signed by GHI Electronics (firmware), made with the project
    // key when the board holds one (application), newer than what the board
    // runs, not damaged. progress, if given, gets the bytes read and the
    // package size. Throws InFieldUpdateException when the package is refused.
    void Load(std::istream& stream, const std::function<void(int64_t, int64_t)>& progress = {}) {
        loaded_ = false;
        firmware_.reset();
        application_.reset();
        Core::detail::Check(endpoint_update_begin(h(), allowOlder_ ? 1 : 0));
        std::vector<char> buffer(65536);
        int accepted = 1;
        while (accepted && stream) {
            stream.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            auto n = static_cast<int>(stream.gcount());
            if (n <= 0) {
                break;
            }
            Core::detail::Check(endpoint_update_write(h(), buffer.data(), n, &accepted));
            if (progress) {
                int64_t done = 0, total = 0;
                Core::detail::Check(endpoint_update_progress(h(), &done, &total));
                progress(done, total);
            }
        }
        int ok = 0;
        char reason[64], message[512], firmware[64], application[64];
        Core::detail::Check(endpoint_update_finish(h(), &ok, reason, sizeof reason, message, sizeof message, firmware,
                                                   sizeof firmware, application, sizeof application));
        if (!ok) {
            throw InFieldUpdateException(reason, message);
        }
        if (firmware[0]) {
            firmware_ = firmware;
        }
        if (application[0]) {
            application_ = application;
        }
        loaded_ = true;
    }

    // The firmware version that Load loaded, or none
    std::optional<std::string> VerifyFirmware() const { return firmware_; }

    // The application version that Load loaded, or none
    std::optional<std::string> VerifyApplication() const { return application_; }

    // Switches to what Load loaded and restarts the board. Does not return.
    [[noreturn]] void FlashAndReset() {
        if (!loaded_) {
            throw Core::InvalidOperationException("Load a package first.");
        }
        char reason[64] = "internal", message[512] = "The update could not be applied.";
        Core::detail::Check(endpoint_update_apply(reason, sizeof reason, message, sizeof message));
        throw InFieldUpdateException(reason, message);
    }

    void Dispose() { handle_.Reset(); }

private:
    using Handle = Core::detail::Handle<endpoint_update_dispose>;
    void* h() const { return handle_.Get("InFieldUpdate"); }

    Handle handle_;
    bool allowOlder_ = false;
    bool loaded_ = false;
    std::optional<std::string> firmware_;
    std::optional<std::string> application_;
};

}  // namespace GHIElectronics::Endpoint::Update
