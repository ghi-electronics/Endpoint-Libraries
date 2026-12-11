// The DCMI: the parallel camera interface of Endpoint. It takes the pictures a
// camera sends on its data wires; the camera itself is set up over I2C by its
// own driver (for example OV9655Controller from the endpoint-drivers), as on
// TinyCLR OS. The same API as .NET's and Python's DcmiController.
//
//   using namespace GHIElectronics::Endpoint;
//   using namespace GHIElectronics::Endpoint::Devices::Camera;
//
//   DcmiController dcmi(Core::EPM815::Dcmi::Dcmi1);
//   OV9655Controller camera(dcmi, Core::EPM815::I2c::I2c6, &gpio, Core::EPM815::Gpio::Pin::PA5,
//                           Core::EPM815::Gpio::Pin::PC13);
//   std::vector<uint8_t> picture(dcmi.FrameSize());
//   dcmi.Capture(picture, 1000);              // RGB565, ready for the display
//
// Creating the controller connects the DCMI's pins (until then they are free
// for other uses); destroying it gives them back. The camera's driver then sets
// the DCMI up: SetActiveSettings (how the camera's wires behave), Enable (the
// camera clock from the board, if the camera has none) and SetFormat (what the
// camera sends). Capture takes the next whole picture; the DCMI keeps running
// for 3 seconds after it, so the next pictures come at once. StartStreaming
// gives every picture to FrameReceived, on the DCMI's own thread. Output
// chooses the pictures as the camera sends them (the default, the fastest) or
// as JPEG.
#pragma once

#include <cstdint>
#include <cstdio>
#include <exception>
#include <fstream>
#include <span>
#include <string>
#include <vector>

#include "BoardSupport.h"
#include "Core.h"

namespace GHIElectronics::Endpoint::Devices::Camera {

// How the camera marks lines and frames (as in TinyCLR)
enum class SynchronizationMode {
    Hardware = 0,  // the camera has HSYNC and VSYNC wires
    Embedded = 1,  // no sync wires: sync codes in the data (ITU-R BT.656), 8-bit only
};

// How many data wires carry each sample (as in TinyCLR)
enum class ExtendedDataMode { Extended8bit = 0, Extended10bit = 1, Extended12bit = 2, Extended14bit = 3 };

// What the camera sends to the DCMI
enum class DcmiPixelFormat {
    Rgb565 = 0,  // 16-bit RGB (5, 6, 5 bits), little endian: what the display shows
    Yuyv = 1,    // YUV 4:2:2, two pixels in 4 bytes: Y0 U Y1 V
    Uyvy = 2,    // YUV 4:2:2, two pixels in 4 bytes: U Y0 V Y1
    Jpeg = 3,    // JPEG made by the camera itself
    BayerBggr8 = 4,
    BayerGbrg8 = 5,
    BayerGrbg8 = 6,
    BayerRggb8 = 7,
};

// What Capture and FrameReceived give
enum class DcmiOutput {
    Raw = 0,   // the pictures as the camera sends them: the fastest, nothing is converted
    Jpeg = 1,  // JPEG: encoded on the board from RGB565, YUYV or UYVY, or passed on from the camera
};

// How the camera's wires behave: TinyCLR's SetActiveSettings, as one object. The
// values come from the camera's datasheet; a camera driver sets them itself.
struct DcmiSettings {
    // The HSYNC level that means "between lines" (DCMI's HSPOL): true high, false low
    bool HorizontalSyncPolarity = false;
    // The VSYNC level that means "between frames" (DCMI's VSPOL): true high, false low
    bool VerticalSyncPolarity = false;
    // The pixel clock edge the data is taken on: true rising, false falling
    bool PixelClockPolarity = true;
    // Separate sync wires, or sync codes in the data
    ::GHIElectronics::Endpoint::Devices::Camera::SynchronizationMode SynchronizationMode =
        ::GHIElectronics::Endpoint::Devices::Camera::SynchronizationMode::Hardware;
    // How many data wires carry each sample
    ::GHIElectronics::Endpoint::Devices::Camera::ExtendedDataMode ExtendedDataMode =
        ::GHIElectronics::Endpoint::Devices::Camera::ExtendedDataMode::Extended8bit;
    // The clock the board gives the camera, in Hz, while the DCMI is enabled. 0: the
    // camera has its own clock, and the board's clock pin stays free. SourceClock()
    // of the controller is the rate it really runs at (the board divides its clock).
    int SourceClock = 0;
};

// A picture from FrameReceived
class DcmiFrameReceivedEventArgs {
public:
    DcmiFrameReceivedEventArgs(std::span<const uint8_t> data, int width, int height, DcmiPixelFormat pixelFormat)
        : data_(data), width_(width), height_(height), pixelFormat_(pixelFormat) {}
    // Valid during the event: copy it to keep it
    std::span<const uint8_t> Data() const { return data_; }
    int Width() const { return width_; }
    int Height() const { return height_; }
    // What Data holds (DcmiPixelFormat::Jpeg for JPEG output)
    DcmiPixelFormat PixelFormat() const { return pixelFormat_; }

private:
    std::span<const uint8_t> data_;
    int width_;
    int height_;
    DcmiPixelFormat pixelFormat_;
};

class DcmiController {
public:
    // Connects the DCMI's pins and starts the camera interface (port: for example EPM815::Dcmi::Dcmi1)
    explicit DcmiController(const std::string& port) : port_(port) {
        Core::BoardSupport::Current().DcmiInitialize(port);
        try {
            auto device = Core::BoardSupport::Current().DcmiGetDeviceName(port);
            Core::detail::Check(endpoint_dcmi_open(device.c_str(), &Frame, this, &handle_));
        }
        catch (...) {
            Core::BoardSupport::Current().DcmiUnInitialize(port);
            throw;
        }
    }
    // Stops the DCMI and the camera clock, and gives the pins back
    ~DcmiController() { Dispose(); }
    DcmiController(const DcmiController&) = delete;
    DcmiController& operator=(const DcmiController&) = delete;

    // Every picture while streaming, on the DCMI's own thread. A slow handler gets
    // the newest picture next; the ones in between are skipped.
    Core::Event<DcmiController&, const DcmiFrameReceivedEventArgs&> FrameReceived;

    // The DCMI the controller was created with
    const std::string& Port() const { return port_; }

    // The settings in use
    DcmiSettings ActiveSettings() const { return settings_; }

    // How the camera's wires behave (from the camera's datasheet). Not while
    // streaming. If the DCMI is enabled, the camera clock changes at once.
    void SetActiveSettings(const DcmiSettings& settings) {
        if (settings.SourceClock < 0) {
            throw Core::ArgumentOutOfRangeException("SourceClock must be 0 (the camera's own clock) or a frequency in Hz");
        }
        int dataWidth = 8 + 2 * static_cast<int>(settings.ExtendedDataMode);
        Core::detail::Check(endpoint_dcmi_set_bus(Get(), settings.HorizontalSyncPolarity, settings.VerticalSyncPolarity,
                                                  settings.PixelClockPolarity,
                                                  settings.SynchronizationMode == SynchronizationMode::Embedded, dataWidth));
        settings_ = settings;
        if (enabled_) {
            SetClock(settings_.SourceClock);
        }
    }

    // Starts the camera clock from the board (if the settings ask for one). A camera
    // driver calls it before it sets the camera up: most cameras do not answer on
    // I2C without their clock.
    void Enable() {
        SetClock(settings_.SourceClock);
        enabled_ = true;
    }

    // Stops streaming and the camera clock, and gives the clock pin back
    void Disable() {
        StopStreaming();
        SetClock(0);
        enabled_ = false;
    }

    bool IsEnabled() const { return enabled_; }

    // The clock the board gives the camera now, in Hz (0: none)
    int SourceClock() const {
        int hz = 0;
        Core::detail::Check(endpoint_dcmi_get_clock(Get(), &hz));
        return hz;
    }

    // What the camera sends: a camera driver sets it together with the camera. Not while streaming.
    void SetFormat(int width, int height, DcmiPixelFormat pixelFormat) {
        Core::detail::Check(endpoint_dcmi_set_format(Get(), width, height, static_cast<int>(pixelFormat)));
    }

    int Width() const { return Format().width; }
    int Height() const { return Format().height; }
    DcmiPixelFormat PixelFormat() const { return static_cast<DcmiPixelFormat>(Format().pixelFormat); }
    // The bytes of one picture as the camera sends it: the size of the buffer for
    // Capture. JPEG pictures are smaller.
    int FrameSize() const { return Format().frameSize; }

    // What Capture and FrameReceived give: DcmiOutput::Raw (the default) or JPEG
    DcmiOutput Output() const { return output_; }
    void Output(DcmiOutput output) {
        Core::detail::Check(endpoint_dcmi_set_output(Get(), static_cast<int>(output), jpegQuality_));
        output_ = output;
    }

    // The quality of JPEG output, 1 to 100 (90 at first)
    int JpegQuality() const { return jpegQuality_; }
    void JpegQuality(int quality) {
        Core::detail::Check(endpoint_dcmi_set_output(Get(), static_cast<int>(output_), quality));
        jpegQuality_ = quality;
    }

    bool IsStreaming() const { return streaming_; }

    // Takes the next whole picture into data; returns its bytes. A TimeoutException
    // if no picture comes in time (check the camera and the settings).
    int Capture(std::span<uint8_t> data, int timeoutMs) {
        int length = 0;
        Core::detail::Check(endpoint_dcmi_capture(Get(), data.data(), static_cast<int>(data.size()), timeoutMs, &length));
        return length;
    }

    // Takes the next whole picture
    std::vector<uint8_t> Capture(int timeoutMs = 5000) {
        std::vector<uint8_t> picture(static_cast<size_t>(FrameSize()));
        picture.resize(static_cast<size_t>(Capture(picture, timeoutMs)));
        return picture;
    }

    // Takes the next whole picture and saves it to a file
    void Capture(const std::string& path, int timeoutMs = 5000) {
        auto picture = Capture(timeoutMs);
        std::ofstream file(path, std::ios::binary);
        if (!file) {
            throw Core::IOException("Cannot write " + path);
        }
        file.write(reinterpret_cast<const char*>(picture.data()), static_cast<std::streamsize>(picture.size()));
    }

    // Starts giving every picture to FrameReceived
    void StartStreaming() {
        Core::detail::Check(endpoint_dcmi_start_streaming(Get()));
        streaming_ = true;
    }

    // Stops giving pictures to FrameReceived
    void StopStreaming() {
        if (!streaming_) {
            return;
        }
        Core::detail::Check(endpoint_dcmi_stop_streaming(Get()));
        streaming_ = false;
    }

    // Stops the DCMI and the camera clock, and gives the pins back (the destructor does it too)
    void Dispose() {
        if (handle_ == nullptr) {
            return;
        }
        endpoint_dcmi_close(handle_);
        handle_ = nullptr;
        try {
            Core::BoardSupport::Current().DcmiUnInitialize(port_);
        }
        catch (const std::exception&) {
            // the pins are given back as far as possible
        }
        clockConnected_ = false;
        streaming_ = false;
        enabled_ = false;
    }

private:
    struct FormatInfo {
        int width = 0, height = 0, pixelFormat = 0, frameSize = 0;
    };

    void* Get() const {
        if (handle_ == nullptr) {
            throw Core::ObjectDisposedException("The DcmiController is disposed");
        }
        return handle_;
    }

    FormatInfo Format() const {
        FormatInfo f;
        Core::detail::Check(endpoint_dcmi_get_format(Get(), &f.width, &f.height, &f.pixelFormat, &f.frameSize));
        return f;
    }

    void SetClock(int hz) {
        if (hz > 0 && !clockConnected_) {
            Core::BoardSupport::Current().DcmiConnectClock(port_, true);
            clockConnected_ = true;
        }
        int actual = 0;
        int result = endpoint_dcmi_set_clock(Get(), hz, &actual);
        if (result != 0 && hz > 0) {
            ReleaseClockPin();
        }
        Core::detail::Check(result);
        if (hz == 0) {
            ReleaseClockPin();
        }
    }

    void ReleaseClockPin() {
        if (clockConnected_) {
            Core::BoardSupport::Current().DcmiConnectClock(port_, false);
            clockConnected_ = false;
        }
    }

    // From the DCMI's thread
    static void Frame(void* context, const uint8_t* data, int length, int width, int height, int pixelFormat) {
        auto self = static_cast<DcmiController*>(context);
        try {
            self->FrameReceived(*self, DcmiFrameReceivedEventArgs({data, static_cast<size_t>(length)}, width, height,
                                                                  static_cast<DcmiPixelFormat>(pixelFormat)));
        }
        catch (const std::exception& error) {
            std::fprintf(stderr, "Unhandled exception in FrameReceived: %s\n", error.what());
        }
    }

    std::string port_;
    DcmiSettings settings_;
    DcmiOutput output_ = DcmiOutput::Raw;
    int jpegQuality_ = 90;
    bool enabled_ = false;
    bool streaming_ = false;
    bool clockConnected_ = false;
    void* handle_ = nullptr;
};

}  // namespace GHIElectronics::Endpoint::Devices::Camera
