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
// to the previous version by itself. The application can end that wait early
// with InFieldUpdate::Confirm().
//
// IndicatorPin shows a board's update without a screen: the LED blinks while
// Load makes progress, goes on when the update fails or is stuck for 10 s,
// and is off otherwise (also during FlashAndReset and after the restart).

#pragma once

#include <cstdint>
#include <functional>
#include <istream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "Core.h"
#include "Gpio.h"
#include "detail/Handle.h"

namespace GHIElectronics::Endpoint::Update {

// The board refused an update package or could not install it. Reason() is
// why: wrong-board, not-enough-space, invalid-signature (firmware not signed
// by GHI Electronics), wrong-key (application not made with this board's
// project key), firmware-too-old (the application needs newer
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

    // A pin with an LED that shows the update (none: no LED, the default): it
    // blinks while Load makes progress, goes on when the update fails or is
    // stuck for 10 s, and is off otherwise. The pin must be free: Load throws
    // when it is in use. The application must not use it during the update.
    std::optional<int> IndicatorPin() const { return indicatorPin_; }
    void IndicatorPin(std::optional<int> pin) { indicatorPin_ = pin; }

    // The pin's value that lights the LED (default: High)
    Devices::Gpio::PinValue IndicatorActiveState() const { return indicatorActiveState_; }
    void IndicatorActiveState(Devices::Gpio::PinValue value) { indicatorActiveState_ = value; }

    // Reads the whole package from stream and checks it: for this board,
    // enough space, signed by GHI Electronics (firmware), made with the project
    // key when the board holds one (application), not damaged. Any version
    // installs: newer, the same, or older than what the board runs. progress, if given, gets the bytes read and the
    // package size. Throws InFieldUpdateException when the package is refused.
    void Load(std::istream& stream, const std::function<void(int64_t, int64_t)>& progress = {}) {
        loaded_ = false;
        firmware_.reset();
        application_.reset();
        Core::detail::Check(endpoint_update_set_indicator(
            h(), indicatorPin_.value_or(-1), indicatorActiveState_ == Devices::Gpio::PinValue::High ? 1 : 0));
        // Any version installs: newer, the same, or older than what the board runs
        Core::detail::Check(endpoint_update_begin(h(), 1));
        std::vector<char> buffer(65536);
        int accepted = 1;
        int ok = 0;
        char reason[64], message[512], firmware[64], application[64];
        auto finish = [&] {
            return endpoint_update_finish(h(), &ok, reason, sizeof reason, message, sizeof message, firmware,
                                          sizeof firmware, application, sizeof application);
        };
        try {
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
        } catch (...) {
            // The stream or progress failed: end the board's side now (it refuses
            // the cut package, frees the update for others, and the LED shows it)
            finish();
            throw;
        }
        Core::detail::Check(finish());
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

    // After an update, tells the board that the new version works: the board
    // keeps it now instead of after its 30-second check. Call it once the
    // application has checked what matters to it (network, sensors...); if it
    // never does, the board keeps the old rule. Returns false when no update
    // waits to be confirmed, so it is safe to call at every start.
    static bool Confirm() {
        int waiting = 0;
        Core::detail::Check(endpoint_update_confirm(&waiting));
        return waiting != 0;
    }

    // Switches to what Load loaded and restarts the board. Does not return.
    [[noreturn]] void FlashAndReset() {
        if (!loaded_) {
            throw Core::InvalidOperationException("Load a package first.");
        }
        char reason[64] = "internal", message[512] = "The update could not be applied.";
        Core::detail::Check(endpoint_update_apply(reason, sizeof reason, message, sizeof message));
        endpoint_update_show_failure(h());
        throw InFieldUpdateException(reason, message);
    }

    void Dispose() { handle_.Reset(); }

private:
    using Handle = Core::detail::Handle<endpoint_update_dispose>;
    void* h() const { return handle_.Get("InFieldUpdate"); }

    Handle handle_;
    std::optional<int> indicatorPin_;
    Devices::Gpio::PinValue indicatorActiveState_ = Devices::Gpio::PinValue::High;
    bool loaded_ = false;
    std::optional<std::string> firmware_;
    std::optional<std::string> application_;
};

}  // namespace GHIElectronics::Endpoint::Update
