// Cameras for Endpoint.
//
// Camera: what every camera does, whatever it is connected to. Pictures and
// streamed frames come as JPEG. Webcam: a USB webcam, any USB Video Class
// camera (the DeviceName of a Webcam from UsbHostController), whether it
// sends MJPEG or raw YUYV:
//
//   using namespace GHIElectronics::Endpoint::Devices::Camera;
//
//   std::unique_ptr<Camera> camera = std::make_unique<Webcam>(e.DeviceName());
//   camera->SetResolution(1280, 720);
//   camera->Capture("/media/usb0/photo.jpg");
//   camera->FrameReceived += [](Camera&, const FrameReceivedEventArgs& frame) { Send(frame.Jpeg()); };
//   camera->StartStreaming();
//
// A program written against Camera works with any camera, so changing the
// camera changes only the line that creates it. The first webcam picture
// waits until its automatic exposure has settled (about a second); while
// pictures are taken the camera keeps running, so the next ones come at once.
// The events come on the camera's own thread.
#pragma once

#include <cstdint>
#include <cstdio>
#include <exception>
#include <fstream>
#include <span>
#include <string>
#include <vector>

#include "detail/Handle.h"

namespace GHIElectronics::Endpoint::Devices::Camera {

// What a camera sends (pictures always come out as JPEG)
enum class CameraPixelFormat { Mjpeg = 0, Yuyv = 1 };

// A picture size a camera has, what it sends for it, and its highest frame rate
struct CameraFormat {
    int Width = 0;
    int Height = 0;
    CameraPixelFormat PixelFormat = CameraPixelFormat::Mjpeg;
    int MaxFrameRate = 0;  // frames per second
};

// A camera's picture controls (each camera has some of them)
enum class CameraControl {
    Brightness, Contrast, Saturation, Hue, Gamma, Gain, Sharpness, BacklightCompensation,
    AutoWhiteBalance,         // 1: on, 0: off (then WhiteBalanceTemperature counts)
    WhiteBalanceTemperature,
    AutoExposure,             // 1: on, 0: off (then Exposure counts)
    Exposure,
    PowerLineFrequency,       // 0: off, 1: 50 Hz, 2: 60 Hz (against flicker from lights)
    AutoFocus,                // 1: on, 0: off (then Focus counts)
    Focus, Zoom, Pan, Tilt,
};

// A camera control's range and value, in the camera's own units
struct CameraControlValue {
    CameraControl Control;
    int Minimum = 0;
    int Maximum = 0;
    int Step = 1;
    int DefaultValue = 0;
    int Value = 0;
};

// A frame while streaming: a JPEG
class FrameReceivedEventArgs {
public:
    FrameReceivedEventArgs(std::span<const uint8_t> jpeg, int width, int height) : jpeg_(jpeg), width_(width), height_(height) {}
    // Valid during the event: copy it to keep it
    std::span<const uint8_t> Jpeg() const { return jpeg_; }
    int Width() const { return width_; }
    int Height() const { return height_; }

private:
    std::span<const uint8_t> jpeg_;
    int width_;
    int height_;
};

// A camera: what every camera does. A camera driver (for example, for a camera
// chip that is not a webcam) derives from it, implements the pure virtual
// members, and raises frames with OnFrameReceived. Cameras cannot be copied or
// moved: keep one in a std::unique_ptr (or a variable that lives long enough).
class Camera {
public:
    virtual ~Camera() = default;
    Camera(const Camera&) = delete;
    Camera& operator=(const Camera&) = delete;

    // The camera's name ("USB 2.0 Camera: USB Camera")
    virtual const std::string& Name() const = 0;
    // The sizes the camera has, with what it sends for each
    virtual const std::vector<CameraFormat>& SupportedFormats() const = 0;

    // The size in use, what the camera sends for it, and the frame rate in use
    virtual int Width() const = 0;
    virtual int Height() const = 0;
    virtual CameraPixelFormat PixelFormat() const = 0;
    virtual int FrameRate() const = 0;

    // The JPEG quality (1 to 100) of pictures the library makes from raw pictures (85 at first)
    virtual int JpegQuality() const = 0;
    virtual void JpegQuality(int quality) = 0;

    // A size the camera has; frameRate 0: its highest for that size
    virtual void SetResolution(int width, int height, int frameRate = 0) = 0;
    // One of SupportedFormats, as it is
    virtual void SetResolution(const CameraFormat& format, int frameRate = 0) = 0;

    // Takes a picture: a JPEG; a TimeoutException if the camera sends none in timeoutMs
    virtual std::vector<uint8_t> Capture(int timeoutMs = 5000) = 0;
    // Takes a picture and saves it as a JPEG file
    void Capture(const std::string& path) {
        auto picture = Capture();
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char*>(picture.data()), static_cast<std::streamsize>(picture.size()));
        if (!file) {
            throw Core::IOException("Cannot write " + path);
        }
    }

    // A frame while streaming. += gives an id for -=.
    Core::Event<Camera&, const FrameReceivedEventArgs&> FrameReceived;

    // Every frame comes as a JPEG in FrameReceived
    virtual void StartStreaming() = 0;
    // FrameReceived no longer fires; a frame being delivered finishes first
    virtual void StopStreaming() = 0;
    virtual bool IsStreaming() const = 0;

    // The controls this camera has
    virtual std::vector<CameraControl> SupportedControls() const = 0;
    // A control's range and value; a NotSupportedException if the camera does not have it
    virtual CameraControlValue GetControl(CameraControl control) const = 0;
    // Sets a control, in the camera's own units (GetControl gives its range)
    virtual void SetControl(CameraControl control, int value) = 0;

    // Stops the camera (a frame being delivered finishes first) and closes it
    virtual void Dispose() = 0;

protected:
    Camera() = default;

    // Raises FrameReceived. A handler's error must not stop the frames: it is
    // printed, as .NET prints an unhandled exception.
    void OnFrameReceived(std::span<const uint8_t> jpeg, int width, int height) {
        try {
            FrameReceived(*this, FrameReceivedEventArgs(jpeg, width, height));
        }
        catch (const std::exception& error) {
            std::fprintf(stderr, "Unhandled exception in FrameReceived: %s\n", error.what());
        }
    }
};

// A USB webcam: any USB Video Class camera.
class Webcam : public Camera {
public:
    // The webcam UsbHostController reported (the name can change when it is plugged in again)
    explicit Webcam(const std::string& deviceName) : deviceName_(deviceName) {
        Core::detail::Check(endpoint_camera_open(deviceName.c_str(), &Frame, &Unplugged, this, &handle_));
        char name[256];
        int connected = 0, count = 0;
        Core::detail::Check(endpoint_camera_info(handle_, name, sizeof name, &connected, &count));
        name_ = name;
        for (int i = 0; i < count; i++) {
            int width, height, pixelFormat, rate;
            Core::detail::Check(endpoint_camera_format(handle_, i, &width, &height, &pixelFormat, &rate));
            formats_.push_back({width, height, static_cast<CameraPixelFormat>(pixelFormat), rate});
        }
    }
    ~Webcam() override { Dispose(); }

    // What the webcam was opened with: the DeviceName of its UsbHostController event
    const std::string& DeviceName() const { return deviceName_; }
    const std::string& Name() const override { return name_; }
    const std::vector<CameraFormat>& SupportedFormats() const override { return formats_; }

    // True while the webcam is plugged in
    bool Connected() const {
        if (handle_ == nullptr) {
            return false;
        }
        int connected = 0, count = 0;
        Core::detail::Check(endpoint_camera_info(handle_, nullptr, 0, &connected, &count));
        return connected != 0;
    }

    int Width() const override { return Resolution().Width; }
    int Height() const override { return Resolution().Height; }
    CameraPixelFormat PixelFormat() const override { return Resolution().PixelFormat; }
    int FrameRate() const override { return Resolution().MaxFrameRate; }

    // The JPEG quality (1 to 100) of pictures the library makes from raw YUYV pictures (85 at first)
    int JpegQuality() const override {
        int quality = 0;
        Core::detail::Check(endpoint_camera_get_quality(Get(), &quality));
        return quality;
    }
    void JpegQuality(int quality) override { Core::detail::Check(endpoint_camera_set_quality(Get(), quality)); }

    // A size the webcam has (MJPEG if the webcam has it at that size, else YUYV); frameRate 0: its highest
    void SetResolution(int width, int height, int frameRate = 0) override {
        Core::detail::Check(endpoint_camera_set_resolution(Get(), width, height, frameRate, -1));
    }
    // One of SupportedFormats, as it is (YUYV too)
    void SetResolution(const CameraFormat& format, int frameRate = 0) override {
        Core::detail::Check(endpoint_camera_set_resolution(Get(), format.Width, format.Height, frameRate,
                                                           static_cast<int>(format.PixelFormat)));
    }

    using Camera::Capture;  // Capture(path) too
    std::vector<uint8_t> Capture(int timeoutMs = 5000) override {
        uint8_t* jpeg = nullptr;
        int length = 0;
        Core::detail::Check(endpoint_camera_capture(Get(), timeoutMs, &jpeg, &length));
        std::vector<uint8_t> picture(jpeg, jpeg + length);
        endpoint_camera_free(jpeg);
        return picture;
    }

    // The webcam was unplugged. += gives an id for -=.
    Core::Event<Webcam&> Disconnected;

    void StartStreaming() override {
        Core::detail::Check(endpoint_camera_start_streaming(Get()));
        streaming_ = true;
    }
    void StopStreaming() override {
        Core::detail::Check(endpoint_camera_stop_streaming(Get()));
        streaming_ = false;
    }
    bool IsStreaming() const override { return streaming_; }

    std::vector<CameraControl> SupportedControls() const override {
        std::vector<CameraControl> controls;
        for (int c = 0; c <= static_cast<int>(CameraControl::Tilt); c++) {
            CameraControlValue value;
            if (TryGet(static_cast<CameraControl>(c), value)) {
                controls.push_back(static_cast<CameraControl>(c));
            }
        }
        return controls;
    }
    CameraControlValue GetControl(CameraControl control) const override {
        CameraControlValue value;
        if (!TryGet(control, value)) {
            throw Core::NotSupportedException("The camera does not have this control");
        }
        return value;
    }
    void SetControl(CameraControl control, int value) override {
        Core::detail::Check(endpoint_camera_set_control(Get(), static_cast<int>(control), value));
    }

    void Dispose() override {
        if (handle_ != nullptr) {
            endpoint_camera_close(handle_);
            handle_ = nullptr;
            streaming_ = false;
        }
    }

private:
    void* Get() const {
        if (handle_ == nullptr) {
            throw Core::ObjectDisposedException("The Webcam is disposed");
        }
        return handle_;
    }

    CameraFormat Resolution() const {
        int width = 0, height = 0, pixelFormat = 0, rate = 0;
        Core::detail::Check(endpoint_camera_get_resolution(Get(), &width, &height, &pixelFormat, &rate));
        return {width, height, static_cast<CameraPixelFormat>(pixelFormat), rate};
    }

    bool TryGet(CameraControl control, CameraControlValue& value) const {
        int supported = 0;
        value.Control = control;
        Core::detail::Check(endpoint_camera_get_control(Get(), static_cast<int>(control), &supported, &value.Minimum,
                                                        &value.Maximum, &value.Step, &value.DefaultValue, &value.Value));
        return supported != 0;
    }

    // From the camera's threads
    static void Frame(void* context, const uint8_t* jpeg, int length, int width, int height) {
        static_cast<Webcam*>(context)->OnFrameReceived({jpeg, static_cast<size_t>(length)}, width, height);
    }

    static void Unplugged(void* context) {
        auto self = static_cast<Webcam*>(context);
        try {
            self->Disconnected(*self);
        }
        catch (const std::exception& error) {
            std::fprintf(stderr, "Unhandled exception in Disconnected: %s\n", error.what());
        }
    }

    std::string deviceName_;
    std::string name_;
    std::vector<CameraFormat> formats_;
    bool streaming_ = false;
    void* handle_ = nullptr;
};

}  // namespace GHIElectronics::Endpoint::Devices::Camera
