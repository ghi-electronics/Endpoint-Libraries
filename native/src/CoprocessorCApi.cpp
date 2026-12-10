// The hidden C layer (see CApi.h) for the coprocessor (the chip's Cortex-M4)

#include <cstdint>
#include <cstring>
#include <string>

#include "CApi.h"
#include "Coprocessor.h"

using namespace GHIElectronics::Endpoint::Internal;

namespace {

void CopyText(const std::string& text, char* buffer, int size) {
    if (buffer == nullptr || size <= 0) {
        ThrowArgument("buffer");
    }
    std::strncpy(buffer, text.c_str(), static_cast<std::size_t>(size) - 1);
    buffer[size - 1] = '\0';
}

}  // namespace

// The version of the coprocessor firmware this library carries ("0.1.0").
// Does not start the coprocessor.
ENDPOINT_API int endpoint_coprocessor_firmware_version(char* buffer, int size) {
    return Call([&] { CopyText(Coprocessor::FirmwareVersion(), buffer, size); });
}

// Starts the coprocessor when needed, opens this process's channel and says
// HELLO. Gives the running firmware's version and its timer clock.
ENDPOINT_API int endpoint_coprocessor_hello(char* version, int size, uint32_t* timerClockHz) {
    return Call([&] {
        const auto& info = Coprocessor::Channel::Open().Info();
        CopyText(info.Version(), version, size);
        if (timerClockHz != nullptr) {
            *timerClockHz = info.timerClockHz;
        }
    });
}
