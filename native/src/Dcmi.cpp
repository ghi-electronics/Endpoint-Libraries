#include "Dcmi.h"

#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <thread>

#include "Errors.h"
#include "Jpeg.h"

namespace GHIElectronics::Endpoint::Internal::Dcmi {

namespace {

// The controls of the firmware's camera-neutral source (endpoint-camera), on the video device
constexpr unsigned ControlBase = V4L2_CID_USER_BASE + 0x1f00;
constexpr unsigned ControlClock = ControlBase + 0;
constexpr unsigned ControlDataWidth = ControlBase + 1;
constexpr unsigned ControlHsyncHigh = ControlBase + 2;
constexpr unsigned ControlVsyncHigh = ControlBase + 3;
constexpr unsigned ControlPclkRising = ControlBase + 4;
constexpr unsigned ControlEmbedded = ControlBase + 5;

// After the last Capture, the interface keeps running this long so the next picture comes at once
constexpr auto KeepRunning = std::chrono::seconds(3);
constexpr unsigned BufferCount = 3;

constexpr uint32_t Fourcc[PixelFormatCount] = {
    V4L2_PIX_FMT_RGB565, V4L2_PIX_FMT_YUYV,   V4L2_PIX_FMT_UYVY,   V4L2_PIX_FMT_JPEG,
    V4L2_PIX_FMT_SBGGR8, V4L2_PIX_FMT_SGBRG8, V4L2_PIX_FMT_SGRBG8, V4L2_PIX_FMT_SRGGB8,
};

int Ioctl(int fd, unsigned long request, void* argument) {
    int result;
    do {
        result = ioctl(fd, request, argument);
    } while (result < 0 && errno == EINTR);
    return result;
}

int FormatOf(uint32_t fourcc) {
    for (int i = 0; i < PixelFormatCount; i++) {
        if (Fourcc[i] == fourcc) {
            return i;
        }
    }
    return -1;
}

bool CanBeJpeg(int format) { return format == Rgb565 || format == Yuyv || format == Uyvy || format == Jpeg; }

struct Buffer {
    void* start = nullptr;
    size_t length = 0;
};

}  // namespace

struct State {
    int fd = -1;
    int wake = -1;  // an eventfd: wakes the worker to stop
    FrameCallback frame;

    std::mutex lock;
    std::condition_variable captured;
    Bus bus;
    int width = 0, height = 0, format = Rgb565, stride = 0, frameSize = 0;
    int output = Raw, quality = 90;
    bool running = false;    // the interface takes pictures
    bool streaming = false;  // the program streams
    std::vector<Buffer> buffers;
    std::thread worker;
    std::atomic<bool> stop{false};
    // Capture: the worker copies the next picture into picture
    int waiting = 0;
    uint64_t sequence = 0;
    std::vector<uint8_t> picture;
    std::chrono::steady_clock::time_point lastUse;

    void SetControl(unsigned id, int value, const char* what) {
        v4l2_control control{};
        control.id = id;
        control.value = value;
        if (Ioctl(fd, VIDIOC_S_CTRL, &control) != 0) {
            ThrowSystemError(what);
        }
    }

    int GetControl(unsigned id) {
        v4l2_control control{};
        control.id = id;
        if (Ioctl(fd, VIDIOC_G_CTRL, &control) != 0) {
            ThrowSystemError("Cannot read the camera interface's settings");
        }
        return control.value;
    }

    // Stops the interface and frees its picture memory (lock held, worker gone)
    void StopHardware() {
        if (running) {
            int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            Ioctl(fd, VIDIOC_STREAMOFF, &type);
            running = false;
        }
        for (auto& b : buffers) {
            if (b.start != nullptr && b.start != MAP_FAILED) {
                munmap(b.start, b.length);
            }
        }
        if (!buffers.empty()) {
            buffers.clear();
            v4l2_requestbuffers request{};
            request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            request.memory = V4L2_MEMORY_MMAP;
            request.count = 0;
            Ioctl(fd, VIDIOC_REQBUFS, &request);
        }
        uint64_t value;
        while (read(wake, &value, sizeof value) == sizeof value) {
        }
    }

    ~State() {
        if (fd >= 0) {
            StopHardware();
            v4l2_control control{};
            control.id = ControlClock;
            control.value = 0;
            Ioctl(fd, VIDIOC_S_CTRL, &control);  // the board's camera clock off
            close(fd);
        }
        if (wake >= 0) {
            close(wake);
        }
    }
};

namespace {

std::vector<uint8_t> AsJpeg(const uint8_t* data, size_t length, int width, int height, int format, int stride,
                            int quality) {
    switch (format) {
    case Rgb565: return Jpeg::FromRgb565(data, width, height, stride, quality);
    case Yuyv: return Jpeg::FromYuyv(data, width, height, stride, quality);
    case Uyvy: return Jpeg::FromUyvy(data, width, height, stride, quality);
    case Jpeg: return std::vector<uint8_t>(data, data + length);
    default: ThrowNotSupported("JPEG output needs RGB565, YUYV, UYVY or JPEG pictures from the camera");
    }
}

void Work(std::shared_ptr<State> self);

// Starts taking pictures (lock held)
void Start(const std::shared_ptr<State>& self) {
    State& s = *self;
    v4l2_requestbuffers request{};
    request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    request.memory = V4L2_MEMORY_MMAP;
    request.count = BufferCount;
    if (Ioctl(s.fd, VIDIOC_REQBUFS, &request) != 0 || request.count < 2) {
        if (errno == ENOMEM || request.count < 2) {
            ThrowInvalidOperation("Not enough memory for the camera's pictures: use a smaller size");
        }
        ThrowSystemError("Cannot start the camera interface");
    }
    try {
        for (unsigned i = 0; i < request.count; i++) {
            v4l2_buffer b{};
            b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            b.memory = V4L2_MEMORY_MMAP;
            b.index = i;
            if (Ioctl(s.fd, VIDIOC_QUERYBUF, &b) != 0) {
                ThrowSystemError("Cannot start the camera interface");
            }
            Buffer buffer;
            buffer.length = b.length;
            buffer.start = mmap(nullptr, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, s.fd, b.m.offset);
            if (buffer.start == MAP_FAILED) {
                ThrowSystemError("Cannot start the camera interface");
            }
            s.buffers.push_back(buffer);
            if (Ioctl(s.fd, VIDIOC_QBUF, &b) != 0) {
                ThrowSystemError("Cannot start the camera interface");
            }
        }
        int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        if (Ioctl(s.fd, VIDIOC_STREAMON, &type) != 0) {
            ThrowSystemError("Cannot start the camera interface (check the bus settings)");
        }
        s.running = true;
    }
    catch (...) {
        s.StopHardware();
        throw;
    }
    s.stop = false;
    s.lastUse = std::chrono::steady_clock::now();
    s.worker = std::thread(Work, self);
}

// Stops taking pictures, from a program's thread (lock held through lk)
void Stop(State& s, std::unique_lock<std::mutex>& lk) {
    if (!s.running && !s.worker.joinable()) {
        return;
    }
    if (s.worker.joinable() && s.worker.get_id() == std::this_thread::get_id()) {
        ThrowInvalidOperation("Not from FrameReceived: return from it first");
    }
    s.stop = true;
    uint64_t one = 1;
    if (write(s.wake, &one, sizeof one) < 0) {
        // the worker also checks stop every 200 ms
    }
    std::thread worker = std::move(s.worker);
    lk.unlock();
    if (worker.joinable()) {
        worker.join();
    }
    lk.lock();
    s.StopHardware();
    s.stop = false;
}

void Work(std::shared_ptr<State> self) {
    State& s = *self;
    while (!s.stop) {
        pollfd fds[2] = {{s.fd, POLLIN, 0}, {s.wake, POLLIN, 0}};
        int n = poll(fds, 2, 200);
        if (s.stop) {
            return;
        }
        if (n > 0 && (fds[0].revents & POLLIN)) {
            // Take every picture that is ready: the newest is used and the older ones go
            // straight back, so the interface always has buffers to fill (a slow program
            // gets the latest picture, not an old one, and the camera is not stopped).
            v4l2_buffer newest{};
            bool have = false;
            for (;;) {
                v4l2_buffer b{};
                b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
                b.memory = V4L2_MEMORY_MMAP;
                if (Ioctl(s.fd, VIDIOC_DQBUF, &b) != 0) {
                    break;
                }
                // A picture the interface could not take whole (overrun, error) is dropped
                bool whole = !(b.flags & V4L2_BUF_FLAG_ERROR) && b.bytesused > 0 && b.index < s.buffers.size();
                if (!whole) {
                    Ioctl(s.fd, VIDIOC_QBUF, &b);
                    continue;
                }
                if (have) {
                    Ioctl(s.fd, VIDIOC_QBUF, &newest);
                }
                newest = b;
                have = true;
            }
            if (have) {
                auto data = static_cast<const uint8_t*>(s.buffers[newest.index].start);
                size_t length = newest.bytesused;
                bool deliver, queued = false;
                int width, height, format, stride, output, quality;
                {
                    std::lock_guard<std::mutex> guard(s.lock);
                    if (s.waiting > 0) {
                        s.picture.assign(data, data + length);
                        s.sequence++;
                        s.captured.notify_all();
                    }
                    deliver = s.streaming;
                    width = s.width, height = s.height, format = s.format, stride = s.stride;
                    output = s.output, quality = s.quality;
                }
                if (deliver && s.frame) {
                    try {
                        if (output == JpegOutput) {
                            // Encoding takes long: give the buffer back first
                            std::vector<uint8_t> raw(data, data + length);
                            Ioctl(s.fd, VIDIOC_QBUF, &newest);
                            queued = true;
                            auto jpeg = AsJpeg(raw.data(), raw.size(), width, height, format, stride, quality);
                            s.frame(jpeg.data(), jpeg.size(), width, height, Jpeg);
                        }
                        else {
                            s.frame(data, length, width, height, format);
                        }
                    }
                    catch (...) {
                        // a picture that cannot be delivered is dropped; the stream goes on
                    }
                }
                if (!queued) {
                    Ioctl(s.fd, VIDIOC_QBUF, &newest);
                }
            }
        }
        std::lock_guard<std::mutex> guard(s.lock);
        if (!s.stop && !s.streaming && s.waiting == 0 &&
            std::chrono::steady_clock::now() - s.lastUse > KeepRunning) {
            // Nobody needs pictures: stop until the next Capture or StartStreaming
            s.StopHardware();
            s.worker.detach();
            return;
        }
    }
}

}  // namespace

std::string FindDevice(const std::string& driver) {
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator("/dev", error)) {
        auto name = entry.path().filename().string();
        if (name.rfind("video", 0) != 0) {
            continue;
        }
        int fd = open(entry.path().c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            continue;
        }
        v4l2_capability capability{};
        bool match = Ioctl(fd, VIDIOC_QUERYCAP, &capability) == 0 &&
                     driver == reinterpret_cast<const char*>(capability.driver);
        close(fd);
        if (match) {
            return entry.path().string();
        }
    }
    return {};
}

Device::Device(const std::string& devicePath, FrameCallback frame) : state(std::make_shared<State>()) {
    auto& s = *state;
    s.frame = std::move(frame);
    s.fd = open(devicePath.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (s.fd < 0) {
        ThrowSystemError("Cannot open the camera interface");
    }
    s.wake = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (s.wake < 0) {
        ThrowSystemError("Cannot open the camera interface");
    }
    v4l2_format f{};
    f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (Ioctl(s.fd, VIDIOC_G_FMT, &f) == 0 && FormatOf(f.fmt.pix.pixelformat) >= 0) {
        s.width = static_cast<int>(f.fmt.pix.width);
        s.height = static_cast<int>(f.fmt.pix.height);
        s.format = FormatOf(f.fmt.pix.pixelformat);
        s.stride = static_cast<int>(f.fmt.pix.bytesperline);
        s.frameSize = static_cast<int>(f.fmt.pix.sizeimage);
    }
    s.bus.dataWidth = s.GetControl(ControlDataWidth);
    s.bus.hsyncHigh = s.GetControl(ControlHsyncHigh) != 0;
    s.bus.vsyncHigh = s.GetControl(ControlVsyncHigh) != 0;
    s.bus.pclkRising = s.GetControl(ControlPclkRising) != 0;
    s.bus.embedded = s.GetControl(ControlEmbedded) != 0;
}

Device::~Device() {
    auto& s = *state;
    std::unique_lock<std::mutex> lk(s.lock);
    s.streaming = false;
    if (s.worker.joinable() && s.worker.get_id() == std::this_thread::get_id()) {
        // Disposed from FrameReceived: the worker ends after the handler, and the state then closes
        s.stop = true;
        s.worker.detach();
        return;
    }
    Stop(s, lk);
}

void Device::SetBus(const Bus& bus) {
    if (bus.dataWidth != 8 && bus.dataWidth != 10 && bus.dataWidth != 12 && bus.dataWidth != 14) {
        ThrowArgumentOutOfRange("The data width must be 8, 10, 12 or 14 bits");
    }
    if (bus.embedded && bus.dataWidth != 8) {
        ThrowArgument("Embedded synchronization needs an 8-bit data width");
    }
    auto& s = *state;
    std::unique_lock<std::mutex> lk(s.lock);
    if (s.streaming) {
        ThrowInvalidOperation("Stop streaming before changing the settings");
    }
    Stop(s, lk);  // the bus is set when pictures start
    const char* what = "Cannot set the camera interface's bus";
    s.SetControl(ControlDataWidth, bus.dataWidth, what);
    s.SetControl(ControlHsyncHigh, bus.hsyncHigh, what);
    s.SetControl(ControlVsyncHigh, bus.vsyncHigh, what);
    s.SetControl(ControlPclkRising, bus.pclkRising, what);
    s.SetControl(ControlEmbedded, bus.embedded, what);
    s.bus = bus;
}

Bus Device::GetBus() const {
    std::lock_guard<std::mutex> guard(state->lock);
    return state->bus;
}

int Device::SetClock(int hz) {
    if (hz < 0) {
        ThrowArgumentOutOfRange("The camera clock must be 0 (off) or a frequency in Hz");
    }
    auto& s = *state;
    std::lock_guard<std::mutex> guard(s.lock);
    v4l2_control control{};
    control.id = ControlClock;
    control.value = hz;
    if (Ioctl(s.fd, VIDIOC_S_CTRL, &control) != 0) {
        if (errno == ENODEV) {
            ThrowNotSupported("This board cannot give the camera a clock: use a camera with its own clock");
        }
        if (errno == ERANGE || errno == EINVAL) {
            ThrowArgumentOutOfRange("The board cannot give the camera this clock");
        }
        ThrowSystemError("Cannot set the camera clock");
    }
    return s.GetControl(ControlClock);
}

int Device::Clock() const { return state->GetControl(ControlClock); }

void Device::SetFormat(int width, int height, int pixelFormat) {
    if (width <= 0 || height <= 0) {
        ThrowArgumentOutOfRange("The width and height must be more than 0");
    }
    if (pixelFormat < 0 || pixelFormat >= PixelFormatCount) {
        ThrowArgumentOutOfRange("There is no such pixel format");
    }
    auto& s = *state;
    std::unique_lock<std::mutex> lk(s.lock);
    if (s.streaming) {
        ThrowInvalidOperation("Stop streaming before changing the picture format");
    }
    if (s.output == JpegOutput && !CanBeJpeg(pixelFormat)) {
        ThrowNotSupported("JPEG output needs RGB565, YUYV, UYVY or JPEG pictures from the camera: set Output to Raw first");
    }
    Stop(s, lk);
    v4l2_format f{};
    f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    f.fmt.pix.width = static_cast<uint32_t>(width);
    f.fmt.pix.height = static_cast<uint32_t>(height);
    f.fmt.pix.pixelformat = Fourcc[pixelFormat];
    f.fmt.pix.field = V4L2_FIELD_NONE;
    if (Ioctl(s.fd, VIDIOC_S_FMT, &f) != 0) {
        ThrowSystemError("Cannot set the picture format");
    }
    if (f.fmt.pix.pixelformat != Fourcc[pixelFormat]) {
        ThrowNotSupported("The camera interface does not take this pixel format");
    }
    if (static_cast<int>(f.fmt.pix.width) != width || static_cast<int>(f.fmt.pix.height) != height) {
        ThrowArgumentOutOfRange("The camera interface does not take pictures of " + std::to_string(width) + " x " +
                                std::to_string(height));
    }
    s.width = width;
    s.height = height;
    s.format = pixelFormat;
    s.stride = static_cast<int>(f.fmt.pix.bytesperline);
    s.frameSize = static_cast<int>(f.fmt.pix.sizeimage);
}

int Device::Width() const {
    std::lock_guard<std::mutex> guard(state->lock);
    return state->width;
}

int Device::Height() const {
    std::lock_guard<std::mutex> guard(state->lock);
    return state->height;
}

int Device::Format() const {
    std::lock_guard<std::mutex> guard(state->lock);
    return state->format;
}

int Device::FrameSize() const {
    std::lock_guard<std::mutex> guard(state->lock);
    return state->frameSize;
}

int Device::OutputKind() const {
    std::lock_guard<std::mutex> guard(state->lock);
    return state->output;
}

void Device::SetOutput(int output) {
    if (output != Raw && output != JpegOutput) {
        ThrowArgumentOutOfRange("There is no such output");
    }
    std::lock_guard<std::mutex> guard(state->lock);
    if (output == JpegOutput && !CanBeJpeg(state->format)) {
        ThrowNotSupported("JPEG output needs RGB565, YUYV, UYVY or JPEG pictures from the camera");
    }
    state->output = output;
}

int Device::JpegQuality() const {
    std::lock_guard<std::mutex> guard(state->lock);
    return state->quality;
}

void Device::SetJpegQuality(int quality) {
    if (quality < 1 || quality > 100) {
        ThrowArgumentOutOfRange("The JPEG quality must be from 1 to 100");
    }
    std::lock_guard<std::mutex> guard(state->lock);
    state->quality = quality;
}

std::vector<uint8_t> Device::Capture(int timeoutMs) {
    if (timeoutMs <= 0) {
        ThrowArgumentOutOfRange("The timeout must be more than 0 ms");
    }
    auto& s = *state;
    std::vector<uint8_t> picture;
    int width, height, format, stride, output, quality;
    {
        std::unique_lock<std::mutex> lk(s.lock);
        if (s.width == 0) {
            ThrowInvalidOperation("Set the picture format first (the camera's driver does it)");
        }
        if (!s.running) {
            Start(state);
        }
        uint64_t sequence = s.sequence;
        s.waiting++;
        bool got = s.captured.wait_for(lk, std::chrono::milliseconds(timeoutMs), [&] { return s.sequence != sequence; });
        s.waiting--;
        s.lastUse = std::chrono::steady_clock::now();
        if (!got) {
            ThrowTimeout();
        }
        picture = s.picture;
        width = s.width, height = s.height, format = s.format, stride = s.stride;
        output = s.output, quality = s.quality;
    }
    if (output == JpegOutput) {
        return AsJpeg(picture.data(), picture.size(), width, height, format, stride, quality);
    }
    return picture;
}

void Device::StartStreaming() {
    auto& s = *state;
    std::lock_guard<std::mutex> guard(s.lock);
    if (s.width == 0) {
        ThrowInvalidOperation("Set the picture format first (the camera's driver does it)");
    }
    if (!s.running) {
        Start(state);
    }
    s.streaming = true;
}

void Device::StopStreaming() {
    auto& s = *state;
    std::unique_lock<std::mutex> lk(s.lock);
    if (!s.streaming) {
        return;
    }
    s.streaming = false;
    s.lastUse = std::chrono::steady_clock::now();
    if (s.worker.joinable() && s.worker.get_id() == std::this_thread::get_id()) {
        return;  // from FrameReceived: the interface stops by itself after KeepRunning
    }
    Stop(s, lk);
}

bool Device::Streaming() const {
    std::lock_guard<std::mutex> guard(state->lock);
    return state->streaming;
}

}  // namespace GHIElectronics::Endpoint::Internal::Dcmi
