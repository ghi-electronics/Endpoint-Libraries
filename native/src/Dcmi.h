#pragma once

// The DCMI (parallel camera interface) for all three languages: DcmiController.
//
// The firmware names no camera: the application's camera driver (Ov9655Controller
// and the like) sets the camera up over I2C, then tells the DCMI the bus (sync
// polarities, pixel clock edge, data width, separate or embedded sync), the
// clock the board gives the camera (0: the camera has its own), and the size
// and format of the pictures the camera sends.
//
// Pictures come as the camera sends them (Raw: the fastest, nothing is
// converted) or as JPEG (encoded here from RGB565, YUYV or UYVY; a camera that
// sends JPEG itself is passed on). Capture takes the next whole picture; the
// camera interface keeps running for 3 s after it, so the next ones come at
// once. Streaming gives every picture.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace GHIElectronics::Endpoint::Internal::Dcmi {

// What the camera sends (the values of DcmiPixelFormat)
enum PixelFormat : int {
    Rgb565 = 0,
    Yuyv = 1,
    Uyvy = 2,
    Jpeg = 3,
    BayerBggr8 = 4,
    BayerGbrg8 = 5,
    BayerGrbg8 = 6,
    BayerRggb8 = 7,
    PixelFormatCount
};

// What Capture and streaming give (the values of DcmiOutput)
enum Output : int { Raw = 0, JpegOutput = 1 };

struct Bus {
    bool hsyncHigh = false;   // TinyCLR's HorizontalSyncPolarity
    bool vsyncHigh = false;   // TinyCLR's VerticalSyncPolarity
    bool pclkRising = true;   // TinyCLR's PixelClockPolarity
    bool embedded = false;    // sync codes in the data (ITU-R BT.656) instead of HSYNC/VSYNC
    int dataWidth = 8;        // 8, 10, 12 or 14 data lines
};

// A picture while streaming: data as Output says, pixelFormat of data (Jpeg for JPEG output)
using FrameCallback = std::function<void(const uint8_t* data, size_t length, int width, int height, int pixelFormat)>;

// The video device of the camera interface whose driver is driver ("stm32-dcmi"), or "" if none
std::string FindDevice(const std::string& driver);

struct State;

class Device {
public:
    Device(const std::string& devicePath, FrameCallback frame);
    // Stops the camera interface and turns the board's camera clock off
    ~Device();
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    // Not while streaming
    void SetBus(const Bus& bus);
    Bus GetBus() const;
    // The clock the board gives the camera, in Hz (0: off). Returns the rate it really runs at
    int SetClock(int hz);
    int Clock() const;

    // The pictures the camera sends; not while streaming
    void SetFormat(int width, int height, int pixelFormat);
    int Width() const;
    int Height() const;
    int Format() const;
    // Bytes of one raw picture (for JPEG from the camera: the most a picture can have)
    int FrameSize() const;

    int OutputKind() const;
    void SetOutput(int output);
    int JpegQuality() const;
    void SetJpegQuality(int quality);

    // The next whole picture, as Output says
    std::vector<uint8_t> Capture(int timeoutMs);
    void StartStreaming();
    void StopStreaming();
    bool Streaming() const;

private:
    std::shared_ptr<State> state;
};

}  // namespace GHIElectronics::Endpoint::Internal::Dcmi
