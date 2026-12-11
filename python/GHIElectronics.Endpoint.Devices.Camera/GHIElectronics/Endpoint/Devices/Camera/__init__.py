"""Cameras of Endpoint.

Camera: what every camera does, whatever it is connected to. Pictures and
streamed frames come as JPEG. Webcam: a USB webcam, any USB Video Class
camera (the DeviceName of a Webcam from UsbHostController), whether it sends
MJPEG or raw YUYV pictures:

    from GHIElectronics.Endpoint.Devices.Camera import Webcam

    with Webcam(e.DeviceName) as camera:
        camera.Capture("/media/usb0/photo.jpg")      # a JPEG

A program written against Camera works with any camera, so changing the
camera changes only the line that creates it.

DcmiController: the DCMI, the parallel camera interface. The camera on it is set
up over I2C by its own driver (for example OV9655Controller from
GHIElectronics.Endpoint.Drivers.Omnivision.OV9655), as on TinyCLR OS:

    dcmi = DcmiController(EPM815.Dcmi.Dcmi1)
    camera = OV9655Controller(dcmi, EPM815.I2c.I2c6, gpio,
                              resetPin=EPM815.Gpio.Pin.PA5, powerDownPin=EPM815.Gpio.Pin.PC13)
    picture = bytearray(dcmi.FrameSize)
    dcmi.Capture(picture, 1000)                      # RGB565, ready for the display
"""

import ctypes
import os
from enum import IntEnum

from GHIElectronics.Endpoint.Core._event import Event
from GHIElectronics.Endpoint.Core import BoardSupport
from GHIElectronics.Endpoint.Core._native import CameraFrameCallback, DcmiFrameCallback, UnpluggedCallback, native

__all__ = ["Camera", "Webcam", "CameraControl", "CameraControlValue", "CameraFormat", "CameraPixelFormat",
           "FrameReceivedEventArgs", "DcmiController", "DcmiSettings", "DcmiPixelFormat", "DcmiOutput",
           "SynchronizationMode", "ExtendedDataMode", "DcmiFrameReceivedEventArgs"]


class CameraPixelFormat(IntEnum):
    """What a camera sends (pictures always come out as JPEG)"""

    Mjpeg = 0
    """Motion JPEG: small and fast, the way most webcams send large pictures"""
    Yuyv = 1
    """Raw YUYV pictures: every webcam has them; the library makes the JPEG"""


class CameraFormat:
    """A picture size a camera has, what it sends for it, and its highest frame rate"""

    def __init__(self, width, height, pixelFormat, maxFrameRate):
        self.Width = width
        self.Height = height
        self.PixelFormat = pixelFormat
        self.MaxFrameRate = maxFrameRate

    def __repr__(self):
        return f"{self.Width}x{self.Height} {self.PixelFormat.name} {self.MaxFrameRate} fps"


class CameraControl(IntEnum):
    """A camera's picture controls (each camera has some of them)"""

    Brightness = 0
    Contrast = 1
    Saturation = 2
    Hue = 3
    Gamma = 4
    Gain = 5
    Sharpness = 6
    BacklightCompensation = 7
    AutoWhiteBalance = 8
    """1: on, 0: off (then WhiteBalanceTemperature counts)"""
    WhiteBalanceTemperature = 9
    AutoExposure = 10
    """1: on, 0: off (then Exposure counts)"""
    Exposure = 11
    PowerLineFrequency = 12
    """0: off, 1: 50 Hz, 2: 60 Hz (against flicker from lights)"""
    AutoFocus = 13
    """1: on, 0: off (then Focus counts)"""
    Focus = 14
    Zoom = 15
    Pan = 16
    Tilt = 17


class CameraControlValue:
    """A camera control's range and value, in the camera's own units"""

    def __init__(self, control, minimum, maximum, step, defaultValue, value):
        self.Control = control
        self.Minimum = minimum
        self.Maximum = maximum
        self.Step = step
        self.DefaultValue = defaultValue
        self.Value = value

    def __repr__(self):
        return f"{self.Control.name} {self.Value} ({self.Minimum} to {self.Maximum}, default {self.DefaultValue})"


class FrameReceivedEventArgs:
    """A camera's frame while streaming: a JPEG (bytes)"""

    def __init__(self, jpeg, width, height):
        self.Jpeg = jpeg
        self.Width = width
        self.Height = height


class _EventProperty:
    def __init__(self, attribute):
        self.attribute = attribute

    def __get__(self, target, owner=None):
        return self if target is None else getattr(target, self.attribute)

    def __set__(self, target, value):
        if value is not getattr(target, self.attribute, None):
            raise TypeError("Use += and -= to add and remove an event handler")


class Camera:
    """A camera: what every camera does, whatever it is connected to. Pictures and
    streamed frames come as JPEG.

    Webcam is the USB webcam. A program written against Camera works with any of
    them. A camera driver (for example, for a camera chip that is not a webcam)
    derives from this class, calls Camera.__init__(self), implements the members
    that raise NotImplementedError here, and raises frames with OnFrameReceived.

        camera = Webcam(e.DeviceName)
        camera.SetResolution(1280, 720)
        camera.Capture("/media/usb0/photo.jpg")

        camera.FrameReceived += lambda sender, frame: send_to_browser(frame.Jpeg)
        camera.StartStreaming()
    """

    FrameReceived = _EventProperty("_frame_event")
    """A frame while streaming, on the camera's own thread: handler(sender, e) with e.Jpeg (bytes), e.Width, e.Height"""

    def __init__(self):
        self._frame_event = Event()

    def OnFrameReceived(self, jpeg, width, height):
        """Raises FrameReceived with the frame (a JPEG, as bytes or a bytes-like object),
        for camera classes that derive from this one. Nothing is copied when no
        handler is attached."""
        if len(self._frame_event):
            self._frame_event(self, FrameReceivedEventArgs(bytes(jpeg), width, height))

    @property
    def Name(self):
        """The camera's name ("USB 2.0 Camera: USB Camera")"""
        raise NotImplementedError

    @property
    def SupportedFormats(self):
        """The sizes the camera has, with what it sends for each"""
        raise NotImplementedError

    @property
    def Width(self):
        """The picture width in use"""
        raise NotImplementedError

    @property
    def Height(self):
        """The picture height in use"""
        raise NotImplementedError

    @property
    def PixelFormat(self):
        """What the camera sends for the size in use"""
        raise NotImplementedError

    @property
    def FrameRate(self):
        """The frame rate in use (frames per second)"""
        raise NotImplementedError

    @property
    def JpegQuality(self):
        """The JPEG quality (1 to 100) of pictures the library makes from raw pictures (85 at first)"""
        raise NotImplementedError

    @JpegQuality.setter
    def JpegQuality(self, value):
        raise NotImplementedError

    @property
    def IsStreaming(self):
        """Whether StartStreaming is on"""
        raise NotImplementedError

    @property
    def SupportedControls(self):
        """The controls this camera has"""
        raise NotImplementedError

    def SetResolution(self, width, height=None, frameRate=0):
        """A size the camera has: SetResolution(1280, 720), or one of SupportedFormats as
        it is: SetResolution(format). frameRate 0: the camera's highest for that size."""
        raise NotImplementedError

    def Capture(self, path=None, timeout=5000):
        """Takes a picture: a JPEG (bytes), or saved in a file when a path is given. A
        TimeoutException if the camera sends none in timeout milliseconds."""
        raise NotImplementedError

    def StartStreaming(self):
        """Every frame comes as a JPEG in FrameReceived"""
        raise NotImplementedError

    def StopStreaming(self):
        """FrameReceived no longer fires; a frame being delivered finishes first"""
        raise NotImplementedError

    def GetControl(self, control):
        """A control's range and value; a NotSupportedException if the camera does not have it"""
        raise NotImplementedError

    def SetControl(self, control, value):
        """Sets a control, in the camera's own units (GetControl gives its range)"""
        raise NotImplementedError

    def Dispose(self):
        """Stops the camera (a frame being delivered finishes first) and closes it"""

    def __enter__(self):
        return self

    def __exit__(self, *exception):
        self.Dispose()


class Webcam(Camera):
    """A USB webcam: any USB Video Class camera, opened with the DeviceName of a
    Webcam from UsbHostController (the name can change when it is plugged in
    again). The first picture waits until the camera's automatic exposure has
    settled (about a second); while pictures are taken the camera keeps running,
    so the next ones come at once. At first the size is 640x480.

        with Webcam(e.DeviceName) as camera:
            camera.SetResolution(1280, 720)
            camera.Capture("/media/usb0/photo.jpg")

            camera.FrameReceived += lambda sender, frame: send_to_browser(frame.Jpeg)
            camera.StartStreaming()

    The events come on the camera's own thread. A webcam stays alive until it is disposed.
    """

    Disconnected = _EventProperty("_disconnected_event")
    """The webcam was unplugged: handler(sender, e)"""

    def __init__(self, deviceName):
        Camera.__init__(self)
        self._disconnected_event = Event()
        self._handle = None
        self._streaming = False
        self.DeviceName = str(deviceName)
        """What the webcam was opened with: the DeviceName of its UsbHostController event"""
        # The callbacks are kept: the library calls them
        self._frame_callback = CameraFrameCallback(self._frame)
        self._unplugged_callback = UnpluggedCallback(lambda context: self._disconnected_event(self, None))
        handle = native.out_handle()
        native.camera_open(self.DeviceName.encode(), self._frame_callback, self._unplugged_callback, None,
                           native.ref(handle))
        self._handle = handle
        native.keep_alive(self)
        name, connected, count = ctypes.create_string_buffer(256), native.out_int(), native.out_int()
        native.camera_info(handle, name, len(name), native.ref(connected), native.ref(count))
        self._name = name.value.decode(errors="replace")
        formats = []
        for index in range(count.value):
            width, height, pixel, rate = (native.out_int() for _ in range(4))
            native.camera_format(handle, index, native.ref(width), native.ref(height), native.ref(pixel), native.ref(rate))
            formats.append(CameraFormat(width.value, height.value, CameraPixelFormat(pixel.value), rate.value))
        self._formats = tuple(formats)

    def _h(self):
        if self._handle is None:
            raise native.disposed("Webcam")
        return self._handle

    def _frame(self, context, jpeg, length, width, height):
        if len(self._frame_event):
            self._frame_event(self, FrameReceivedEventArgs(ctypes.string_at(jpeg, length), width, height))

    @property
    def Name(self):
        """The camera's name ("USB 2.0 Camera: USB Camera")"""
        return self._name

    @property
    def SupportedFormats(self):
        """The sizes the webcam has, with what it sends for each"""
        return self._formats

    @property
    def Connected(self):
        """True while the webcam is plugged in"""
        if self._handle is None:
            return False
        connected, count = native.out_int(), native.out_int()
        native.camera_info(self._handle, None, 0, native.ref(connected), native.ref(count))
        return bool(connected.value)

    def _resolution(self):
        values = [native.out_int() for _ in range(4)]
        native.camera_get_resolution(self._h(), *[native.ref(v) for v in values])
        return [v.value for v in values]

    @property
    def Width(self):
        return self._resolution()[0]

    @property
    def Height(self):
        return self._resolution()[1]

    @property
    def PixelFormat(self):
        return CameraPixelFormat(self._resolution()[2])

    @property
    def FrameRate(self):
        return self._resolution()[3]

    @property
    def JpegQuality(self):
        """The JPEG quality (1 to 100) of pictures the library makes from raw YUYV pictures (85 at first)"""
        quality = native.out_int()
        native.camera_get_quality(self._h(), native.ref(quality))
        return quality.value

    @JpegQuality.setter
    def JpegQuality(self, value):
        native.camera_set_quality(self._h(), int(value))

    @property
    def IsStreaming(self):
        return self._streaming

    def SetResolution(self, width, height=None, frameRate=0):
        """A size the webcam has: SetResolution(1280, 720) (MJPEG if the webcam has it at that size,
        else YUYV), or one of SupportedFormats as it is: SetResolution(format). frameRate 0: the
        webcam's highest for that size."""
        if isinstance(width, CameraFormat):
            if height is not None:
                frameRate = height
            native.camera_set_resolution(self._h(), width.Width, width.Height, int(frameRate), int(width.PixelFormat))
        else:
            native.camera_set_resolution(self._h(), int(width), int(height), int(frameRate), -1)

    def Capture(self, path=None, timeout=5000):
        """Takes a picture: a JPEG (bytes), or saved in a file when a path is given. A
        TimeoutException if the webcam sends none in timeout milliseconds."""
        data, length = ctypes.POINTER(ctypes.c_uint8)(), native.out_int()
        native.camera_capture(self._h(), int(timeout), ctypes.byref(data), native.ref(length))
        try:
            jpeg = ctypes.string_at(data, length.value)
        finally:
            native.camera_free(data)
        if path is None:
            return jpeg
        with open(os.fspath(path), "wb") as file:
            file.write(jpeg)
        return None

    def StartStreaming(self):
        """Every frame comes as a JPEG in FrameReceived"""
        native.camera_start_streaming(self._h())
        self._streaming = True

    def StopStreaming(self):
        """FrameReceived no longer fires; a frame being delivered finishes first"""
        native.camera_stop_streaming(self._h())
        self._streaming = False

    def _get(self, control):
        values = [native.out_int() for _ in range(6)]
        native.camera_get_control(self._h(), int(control), *[native.ref(v) for v in values])
        supported, minimum, maximum, step, default, value = (v.value for v in values)
        return CameraControlValue(CameraControl(control), minimum, maximum, step, default, value) if supported else None

    @property
    def SupportedControls(self):
        """The controls this webcam has"""
        return [control for control in CameraControl if self._get(control) is not None]

    def GetControl(self, control):
        """A control's range and value; a NotSupportedException if the webcam does not have it"""
        value = self._get(control)
        if value is None:
            from GHIElectronics.Endpoint.Core import NotSupportedException
            raise NotSupportedException(f"The camera has no {CameraControl(control).name} control")
        return value

    def SetControl(self, control, value):
        """Sets a control, in the webcam's own units (GetControl gives its range)"""
        native.camera_set_control(self._h(), int(control), int(value))

    def Dispose(self):
        """Stops the webcam (a frame being delivered finishes first) and closes it"""
        if self._handle is not None:
            native.camera_close(self._handle)
            self._handle = None
            self._streaming = False
            native.let_go(self)

    def __repr__(self):
        return f"Webcam({self.DeviceName!r})"


class SynchronizationMode(IntEnum):
    """How the camera marks lines and frames (as in TinyCLR)"""

    Hardware = 0
    """The camera has HSYNC and VSYNC wires"""
    Embedded = 1
    """No sync wires: the camera puts sync codes in the data (ITU-R BT.656). 8-bit only."""


class ExtendedDataMode(IntEnum):
    """How many data wires carry each sample (as in TinyCLR)"""

    Extended8bit = 0
    """8 data wires (D0 to D7), what most cameras send"""
    Extended10bit = 1
    Extended12bit = 2
    Extended14bit = 3


class DcmiPixelFormat(IntEnum):
    """What the camera sends to the DCMI"""

    Rgb565 = 0
    """16-bit RGB (5 red, 6 green, 5 blue bits), little endian: what the display shows"""
    Yuyv = 1
    """YUV 4:2:2, two pixels in 4 bytes: Y0 U Y1 V"""
    Uyvy = 2
    """YUV 4:2:2, two pixels in 4 bytes: U Y0 V Y1"""
    Jpeg = 3
    """JPEG made by the camera itself"""
    BayerBggr8 = 4
    BayerGbrg8 = 5
    BayerGrbg8 = 6
    BayerRggb8 = 7


class DcmiOutput(IntEnum):
    """What Capture and FrameReceived give"""

    Raw = 0
    """The pictures as the camera sends them: the fastest, nothing is converted"""
    Jpeg = 1
    """JPEG: encoded on the board from RGB565, YUYV or UYVY, or passed on when the camera sends JPEG"""


class DcmiSettings:
    """How the camera's wires behave: TinyCLR's SetActiveSettings, as one object.
    The values come from the camera's datasheet; a camera driver (for example
    OV9655Controller) sets them itself."""

    def __init__(self, HorizontalSyncPolarity=False, VerticalSyncPolarity=False, PixelClockPolarity=True,
                 SynchronizationMode=SynchronizationMode.Hardware, ExtendedDataMode=ExtendedDataMode.Extended8bit,
                 SourceClock=0):
        self.HorizontalSyncPolarity = HorizontalSyncPolarity
        """The HSYNC level that means "between lines" (DCMI's HSPOL): True high, False low"""
        self.VerticalSyncPolarity = VerticalSyncPolarity
        """The VSYNC level that means "between frames" (DCMI's VSPOL): True high, False low"""
        self.PixelClockPolarity = PixelClockPolarity
        """The pixel clock edge the data is taken on: True rising, False falling"""
        self.SynchronizationMode = SynchronizationMode
        """Separate sync wires, or sync codes in the data"""
        self.ExtendedDataMode = ExtendedDataMode
        """How many data wires carry each sample"""
        self.SourceClock = SourceClock
        """The clock the board gives the camera, in Hz, while the DCMI is enabled. 0: the camera has
        its own clock, and the board's clock pin stays free. DcmiController.SourceClock is the rate
        it really runs at (the board divides its clock)."""

    def _copy(self):
        return DcmiSettings(self.HorizontalSyncPolarity, self.VerticalSyncPolarity, self.PixelClockPolarity,
                            self.SynchronizationMode, self.ExtendedDataMode, self.SourceClock)


class DcmiFrameReceivedEventArgs:
    """A picture from DcmiController.FrameReceived"""

    def __init__(self, data, width, height, pixelFormat):
        self.Data = data
        """The picture (bytes)"""
        self.Length = len(data)
        self.Width = width
        self.Height = height
        self.PixelFormat = DcmiPixelFormat(pixelFormat)
        """What Data holds (DcmiPixelFormat.Jpeg for JPEG output)"""


class DcmiController:
    """The DCMI: the parallel camera interface. It takes the pictures a camera sends
    on its data wires; the camera itself is set up over I2C by its own driver
    (for example OV9655Controller), as on TinyCLR OS.

    Creating the controller connects the DCMI's pins (until then they are free for
    other uses); disposing it gives them back. The camera's driver then sets the
    DCMI up: SetActiveSettings (how the camera's wires behave), Enable (the camera
    clock from the board, if the camera has none) and SetFormat (what the camera
    sends).

    Capture takes the next whole picture; the DCMI keeps running for 3 seconds
    after it, so the next pictures come at once. StartStreaming gives every
    picture to FrameReceived, on the DCMI's own thread. Output chooses the pictures
    as the camera sends them (the default, the fastest) or as JPEG."""

    FrameReceived = _EventProperty("_frame_event")
    """Every picture while streaming, on the DCMI's own thread: handler(sender, e) with e.Data,
    e.Width, e.Height, e.PixelFormat. A slow handler gets the newest picture next."""

    def __init__(self, port):
        self._frame_event = Event()
        self._handle = None
        self._settings = DcmiSettings()
        self._clock_connected = False
        self._output = DcmiOutput.Raw
        self._jpeg_quality = 90
        self._streaming = False
        self.IsEnabled = False
        self.Port = str(port)
        """The DCMI the controller was created with"""
        BoardSupport.Current().DcmiInitialize(self.Port)
        try:
            device = BoardSupport.Current().DcmiGetDeviceName(self.Port)
            # The callback is kept: the library calls it
            self._frame_callback = DcmiFrameCallback(self._frame)
            handle = native.out_handle()
            native.dcmi_open(device.encode(), self._frame_callback, None, native.ref(handle))
            self._handle = handle
        except BaseException:
            BoardSupport.Current().DcmiUnInitialize(self.Port)
            raise
        native.keep_alive(self)

    def _h(self):
        if self._handle is None:
            raise native.disposed("DcmiController")
        return self._handle

    def _frame(self, context, data, length, width, height, pixelFormat):
        if len(self._frame_event):
            self._frame_event(self, DcmiFrameReceivedEventArgs(ctypes.string_at(data, length), width, height,
                                                               pixelFormat))

    @property
    def ActiveSettings(self):
        """The settings in use (a copy: change them with SetActiveSettings)"""
        return self._settings._copy()

    @property
    def SourceClock(self):
        """The clock the board gives the camera now, in Hz (0: none)"""
        hz = native.out_int()
        native.dcmi_get_clock(self._h(), native.ref(hz))
        return hz.value

    def SetActiveSettings(self, settings):
        """How the camera's wires behave (from the camera's datasheet). Not while streaming.
        If the DCMI is enabled, the camera clock changes at once."""
        if settings.SourceClock < 0:
            raise ValueError("SourceClock must be 0 (the camera's own clock) or a frequency in Hz")
        width = {ExtendedDataMode.Extended8bit: 8, ExtendedDataMode.Extended10bit: 10,
                 ExtendedDataMode.Extended12bit: 12, ExtendedDataMode.Extended14bit: 14}[ExtendedDataMode(settings.ExtendedDataMode)]
        native.dcmi_set_bus(self._h(), int(bool(settings.HorizontalSyncPolarity)), int(bool(settings.VerticalSyncPolarity)),
                            int(bool(settings.PixelClockPolarity)),
                            int(SynchronizationMode(settings.SynchronizationMode) == SynchronizationMode.Embedded), width)
        self._settings = settings._copy()
        if self.IsEnabled:
            self._set_clock(self._settings.SourceClock)

    def Enable(self):
        """Starts the camera clock from the board (if the settings ask for one). A camera driver
        calls it before it sets the camera up: most cameras do not answer on I2C without their clock."""
        self._set_clock(self._settings.SourceClock)
        self.IsEnabled = True

    def Disable(self):
        """Stops streaming and the camera clock, and gives the clock pin back"""
        self.StopStreaming()
        self._set_clock(0)
        self.IsEnabled = False

    def SetFormat(self, width, height, pixelFormat):
        """What the camera sends: a camera driver sets it together with the camera. Not while streaming."""
        native.dcmi_set_format(self._h(), int(width), int(height), int(pixelFormat))

    def _format(self):
        values = [native.out_int() for _ in range(4)]
        native.dcmi_get_format(self._h(), *[native.ref(v) for v in values])
        return [v.value for v in values]

    @property
    def Width(self):
        """The width of the pictures, in pixels"""
        return self._format()[0]

    @property
    def Height(self):
        """The height of the pictures, in pixels"""
        return self._format()[1]

    @property
    def PixelFormat(self):
        """What the camera sends"""
        return DcmiPixelFormat(self._format()[2])

    @property
    def FrameSize(self):
        """The bytes of one picture as the camera sends it: the size of the buffer for Capture.
        JPEG pictures are smaller."""
        return self._format()[3]

    @property
    def Output(self):
        """What Capture and FrameReceived give: DcmiOutput.Raw (the default) or DcmiOutput.Jpeg"""
        return self._output

    @Output.setter
    def Output(self, value):
        native.dcmi_set_output(self._h(), int(value), self._jpeg_quality)
        self._output = DcmiOutput(value)

    @property
    def JpegQuality(self):
        """The quality of JPEG output, 1 to 100 (90 at first)"""
        return self._jpeg_quality

    @JpegQuality.setter
    def JpegQuality(self, value):
        native.dcmi_set_output(self._h(), int(self._output), int(value))
        self._jpeg_quality = int(value)

    @property
    def IsStreaming(self):
        """Whether FrameReceived gets pictures"""
        return self._streaming

    def Capture(self, target=None, timeout=5000):
        """Takes the next whole picture. target None: returns it (bytes); a bytearray: fills it and
        returns the bytes of the picture (as TinyCLR); a path: saves it to that file.
        A TimeoutException if no picture comes in time (check the camera and the settings)."""
        if target is None or isinstance(target, str):
            buffer = bytearray(self.FrameSize)
            length = self._capture_into(buffer, timeout)
            data = bytes(buffer[:length])
            if target is None:
                return data
            with open(target, "wb") as file:
                file.write(data)
            return None
        return self._capture_into(target, timeout)

    def _capture_into(self, buffer, timeout):
        pointer, size = native.writable(buffer)
        length = native.out_int()
        native.dcmi_capture(self._h(), pointer, size, int(timeout), native.ref(length))
        return length.value

    def StartStreaming(self):
        """Starts giving every picture to FrameReceived"""
        native.dcmi_start_streaming(self._h())
        self._streaming = True

    def StopStreaming(self):
        """Stops giving pictures to FrameReceived"""
        if self._streaming:
            native.dcmi_stop_streaming(self._h())
            self._streaming = False

    def _set_clock(self, hz):
        if hz > 0 and not self._clock_connected:
            BoardSupport.Current().DcmiConnectClock(self.Port, True)
            self._clock_connected = True
        try:
            native.dcmi_set_clock(self._h(), int(hz), native.ref(native.out_int()))
        except BaseException:
            if hz > 0:
                self._release_clock_pin()
            raise
        if hz == 0:
            self._release_clock_pin()

    def _release_clock_pin(self):
        if self._clock_connected:
            BoardSupport.Current().DcmiConnectClock(self.Port, False)
            self._clock_connected = False

    def Dispose(self):
        """Stops the DCMI and the camera clock, and gives the pins back"""
        if self._handle is not None:
            native.dcmi_close(self._handle)
            self._handle = None
            BoardSupport.Current().DcmiUnInitialize(self.Port)
            self._clock_connected = False
            self._streaming = False
            self.IsEnabled = False
            native.let_go(self)

    def __enter__(self):
        return self

    def __exit__(self, *exception):
        self.Dispose()

    def __repr__(self):
        return f"DcmiController({self.Port!r})"
