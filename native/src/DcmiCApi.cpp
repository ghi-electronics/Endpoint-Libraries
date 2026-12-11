// The hidden C layer (see CApi.h) for the DCMI camera interface: DcmiController

#include <cstdint>
#include <cstring>
#include <string>

#include "CApi.h"
#include "Dcmi.h"
#include "endpoint/BoardSupport.h"

using namespace GHIElectronics::Endpoint::Internal;

// A picture while streaming, on the camera interface's own thread: data as the
// output says, pixelFormat of data (DcmiPixelFormat; Jpeg for JPEG output)
typedef void (*endpoint_dcmi_frame_callback)(void* context, const uint8_t* data, int length, int width, int height,
                                             int pixelFormat);

namespace {

Dcmi::Device* Device(void* handle) {
    if (handle == nullptr) {
        throw EndpointError(ErrorKind::ObjectDisposed, "The DcmiController is disposed");
    }
    return static_cast<Dcmi::Device*>(handle);
}

std::string Text(const char* text) { return text != nullptr ? text : ""; }

auto& Board() { return GHIElectronics::Endpoint::Core::BoardSupport::Current(); }

}  // namespace

// The board's part: pins, drivers, the camera clock pin, the video device
ENDPOINT_API int endpoint_dcmi_initialize(const char* port) {
    return Call([&] { Board().DcmiInitialize(Text(port)); });
}

ENDPOINT_API int endpoint_dcmi_uninitialize(const char* port) {
    return Call([&] { Board().DcmiUnInitialize(Text(port)); });
}

ENDPOINT_API int endpoint_dcmi_connect_clock(const char* port, int connect) {
    return Call([&] { Board().DcmiConnectClock(Text(port), connect != 0); });
}

ENDPOINT_API int endpoint_dcmi_get_device_name(const char* port, char* buffer, int size) {
    return Call([&] {
        auto name = Board().DcmiGetDeviceName(Text(port));
        if (buffer == nullptr || name.size() + 1 > static_cast<size_t>(size)) {
            ThrowArgument("The buffer is too small for the device name");
        }
        std::memcpy(buffer, name.c_str(), name.size() + 1);
    });
}

// The video device of a camera interface by its driver's name, "" if there is none
ENDPOINT_API int endpoint_dcmi_find_device(const char* driver, char* buffer, int size) {
    return Call([&] {
        auto name = Dcmi::FindDevice(Text(driver));
        if (buffer == nullptr || name.size() + 1 > static_cast<size_t>(size)) {
            ThrowArgument("The buffer is too small for the device name");
        }
        std::memcpy(buffer, name.c_str(), name.size() + 1);
    });
}

// The camera interface itself
ENDPOINT_API int endpoint_dcmi_open(const char* deviceName, endpoint_dcmi_frame_callback frame, void* context,
                                    void** dcmi) {
    return Call([&] {
        *dcmi = new Dcmi::Device(Text(deviceName),
                                 [frame, context](const uint8_t* data, size_t length, int width, int height, int format) {
                                     if (frame != nullptr) {
                                         frame(context, data, static_cast<int>(length), width, height, format);
                                     }
                                 });
    });
}

ENDPOINT_API int endpoint_dcmi_close(void* dcmi) {
    return Call([&] { delete Device(dcmi); });
}

ENDPOINT_API int endpoint_dcmi_set_bus(void* dcmi, int hsyncHigh, int vsyncHigh, int pclkRising, int embedded,
                                       int dataWidth) {
    return Call([&] {
        Dcmi::Bus bus;
        bus.hsyncHigh = hsyncHigh != 0;
        bus.vsyncHigh = vsyncHigh != 0;
        bus.pclkRising = pclkRising != 0;
        bus.embedded = embedded != 0;
        bus.dataWidth = dataWidth;
        Device(dcmi)->SetBus(bus);
    });
}

ENDPOINT_API int endpoint_dcmi_get_bus(void* dcmi, int* hsyncHigh, int* vsyncHigh, int* pclkRising, int* embedded,
                                       int* dataWidth) {
    return Call([&] {
        auto bus = Device(dcmi)->GetBus();
        *hsyncHigh = bus.hsyncHigh;
        *vsyncHigh = bus.vsyncHigh;
        *pclkRising = bus.pclkRising;
        *embedded = bus.embedded;
        *dataWidth = bus.dataWidth;
    });
}

// hz 0: off. actual: the rate the clock really runs at
ENDPOINT_API int endpoint_dcmi_set_clock(void* dcmi, int hz, int* actual) {
    return Call([&] { *actual = Device(dcmi)->SetClock(hz); });
}

ENDPOINT_API int endpoint_dcmi_get_clock(void* dcmi, int* hz) {
    return Call([&] { *hz = Device(dcmi)->Clock(); });
}

ENDPOINT_API int endpoint_dcmi_set_format(void* dcmi, int width, int height, int pixelFormat) {
    return Call([&] { Device(dcmi)->SetFormat(width, height, pixelFormat); });
}

ENDPOINT_API int endpoint_dcmi_get_format(void* dcmi, int* width, int* height, int* pixelFormat, int* frameSize) {
    return Call([&] {
        auto d = Device(dcmi);
        *width = d->Width();
        *height = d->Height();
        *pixelFormat = d->Format();
        *frameSize = d->FrameSize();
    });
}

// output 0 raw, 1 JPEG; jpegQuality 1 to 100
ENDPOINT_API int endpoint_dcmi_set_output(void* dcmi, int output, int jpegQuality) {
    return Call([&] {
        auto d = Device(dcmi);
        d->SetJpegQuality(jpegQuality);
        d->SetOutput(output);
    });
}

ENDPOINT_API int endpoint_dcmi_get_output(void* dcmi, int* output, int* jpegQuality) {
    return Call([&] {
        auto d = Device(dcmi);
        *output = d->OutputKind();
        *jpegQuality = d->JpegQuality();
    });
}

// The next picture into buffer (size bytes); length: the bytes it has
ENDPOINT_API int endpoint_dcmi_capture(void* dcmi, uint8_t* buffer, int size, int timeoutMs, int* length) {
    return Call([&] {
        auto picture = Device(dcmi)->Capture(timeoutMs);
        if (buffer == nullptr || picture.size() > static_cast<size_t>(size)) {
            ThrowArgument("The buffer is too small: the picture has " + std::to_string(picture.size()) + " bytes");
        }
        std::memcpy(buffer, picture.data(), picture.size());
        *length = static_cast<int>(picture.size());
    });
}

ENDPOINT_API int endpoint_dcmi_start_streaming(void* dcmi) {
    return Call([&] { Device(dcmi)->StartStreaming(); });
}

ENDPOINT_API int endpoint_dcmi_stop_streaming(void* dcmi) {
    return Call([&] { Device(dcmi)->StopStreaming(); });
}

ENDPOINT_API int endpoint_dcmi_streaming(void* dcmi, int* streaming) {
    return Call([&] { *streaming = Device(dcmi)->Streaming() ? 1 : 0; });
}
