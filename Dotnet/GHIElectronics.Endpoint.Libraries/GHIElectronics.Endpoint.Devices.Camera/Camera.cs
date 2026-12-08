namespace GHIElectronics.Endpoint.Devices.Camera {
    /// <summary>What a camera sends (pictures always come out as JPEG).</summary>
    public enum CameraPixelFormat {
        /// <summary>Motion JPEG: small and fast, the way most webcams send large pictures.</summary>
        Mjpeg = 0,

        /// <summary>Raw YUYV pictures: every webcam has them; the library makes the JPEG.</summary>
        Yuyv = 1,
    }

    /// <summary>A picture size a camera has, what it sends for it, and its highest frame rate.</summary>
    public sealed class CameraFormat {
        /// <summary>Describes a picture size; cameras list theirs in <see cref="Camera.SupportedFormats"/>.</summary>
        /// <param name="width">Picture width in pixels.</param>
        /// <param name="height">Picture height in pixels.</param>
        /// <param name="pixelFormat">What the camera sends for this size.</param>
        /// <param name="maxFrameRate">The highest frame rate for this size, in frames per second.</param>
        public CameraFormat(int width, int height, CameraPixelFormat pixelFormat, int maxFrameRate) {
            this.Width = width;
            this.Height = height;
            this.PixelFormat = pixelFormat;
            this.MaxFrameRate = maxFrameRate;
        }

        /// <summary>Picture width in pixels.</summary>
        public int Width { get; }
        /// <summary>Picture height in pixels.</summary>
        public int Height { get; }
        /// <summary>What the camera sends for this size.</summary>
        public CameraPixelFormat PixelFormat { get; }

        /// <summary>The highest frame rate for this size, in frames per second.</summary>
        public int MaxFrameRate { get; }

        /// <summary>Returns a human-readable description like "640x480 Mjpeg 30 fps".</summary>
        public override string ToString() => $"{this.Width}x{this.Height} {this.PixelFormat} {this.MaxFrameRate} fps";
    }

    /// <summary>A camera's picture controls (each camera has some of them).</summary>
    public enum CameraControl {
        /// <summary>Overall picture brightness.</summary>
        Brightness,
        /// <summary>Difference between dark and light areas.</summary>
        Contrast,
        /// <summary>Colour intensity (0 is grayscale).</summary>
        Saturation,
        /// <summary>Colour shift around the colour wheel.</summary>
        Hue,
        /// <summary>Non-linear brightness correction.</summary>
        Gamma,
        /// <summary>Sensor amplification; higher means brighter but noisier.</summary>
        Gain,
        /// <summary>Edge-enhancement strength.</summary>
        Sharpness,
        /// <summary>Compensates when the subject is backlit.</summary>
        BacklightCompensation,

        /// <summary>1: on, 0: off (then WhiteBalanceTemperature counts)</summary>
        AutoWhiteBalance,
        /// <summary>White-balance colour temperature in kelvin; used when <see cref="AutoWhiteBalance"/> is off.</summary>
        WhiteBalanceTemperature,

        /// <summary>1: on, 0: off (then Exposure counts)</summary>
        AutoExposure,
        /// <summary>Shutter time in the camera's own units; used when <see cref="AutoExposure"/> is off.</summary>
        Exposure,

        /// <summary>0: off, 1: 50 Hz, 2: 60 Hz (against flicker from lights)</summary>
        PowerLineFrequency,

        /// <summary>1: on, 0: off (then Focus counts)</summary>
        AutoFocus,
        /// <summary>Lens focus position; used when <see cref="AutoFocus"/> is off.</summary>
        Focus,
        /// <summary>Digital or optical zoom (if the camera has one).</summary>
        Zoom,
        /// <summary>Horizontal camera-head position (motorised cameras only).</summary>
        Pan,
        /// <summary>Vertical camera-head position (motorised cameras only).</summary>
        Tilt,
    }

    /// <summary>A camera control's range and value, in the camera's own units.</summary>
    public sealed class CameraControlValue {
        /// <summary>Describes a control; cameras return these from <see cref="Camera.GetControl"/>.</summary>
        /// <param name="control">Which control this value describes.</param>
        /// <param name="minimum">Lowest value the camera accepts.</param>
        /// <param name="maximum">Highest value the camera accepts.</param>
        /// <param name="step">Granularity between accepted values.</param>
        /// <param name="defaultValue">Camera's own default for this control.</param>
        /// <param name="value">Current value.</param>
        public CameraControlValue(CameraControl control, int minimum, int maximum, int step, int defaultValue, int value) {
            this.Control = control;
            this.Minimum = minimum;
            this.Maximum = maximum;
            this.Step = step;
            this.DefaultValue = defaultValue;
            this.Value = value;
        }

        /// <summary>Which control this value describes.</summary>
        public CameraControl Control { get; }
        /// <summary>Lowest value the camera accepts.</summary>
        public int Minimum { get; }
        /// <summary>Highest value the camera accepts.</summary>
        public int Maximum { get; }
        /// <summary>Granularity between accepted values.</summary>
        public int Step { get; }
        /// <summary>Camera's own default for this control.</summary>
        public int DefaultValue { get; }
        /// <summary>Current value.</summary>
        public int Value { get; }

        /// <summary>Returns a human-readable description like "Brightness 128 (0 to 255, default 128)".</summary>
        public override string ToString() => $"{this.Control} {this.Value} ({this.Minimum} to {this.Maximum}, default {this.DefaultValue})";
    }

    /// <summary>A camera's frame while streaming: a JPEG.</summary>
    public sealed class FrameReceivedEventArgs : EventArgs {
        /// <summary>A frame, as <see cref="Camera.FrameReceived"/> gives it.</summary>
        /// <param name="jpeg">The frame as a JPEG byte buffer.</param>
        /// <param name="width">Frame width in pixels.</param>
        /// <param name="height">Frame height in pixels.</param>
        public FrameReceivedEventArgs(byte[] jpeg, int width, int height) {
            this.Jpeg = jpeg;
            this.Width = width;
            this.Height = height;
        }

        /// <summary>The frame as a JPEG byte buffer.</summary>
        public byte[] Jpeg { get; }
        /// <summary>Frame width in pixels.</summary>
        public int Width { get; }
        /// <summary>Frame height in pixels.</summary>
        public int Height { get; }
    }

    /// <summary>
    /// A camera: what every camera does, whatever it is connected to. Pictures
    /// and streamed frames come as JPEG.
    /// </summary>
    /// <remarks>
    /// <see cref="Webcam"/> is the USB webcam. A program written against
    /// <see cref="Camera"/> works with any of them, so changing the camera
    /// changes only the line that creates it. A camera driver (for example,
    /// for a camera chip that is not a webcam) derives from this class and
    /// raises frames with <see cref="OnFrameReceived"/>.
    /// </remarks>
    /// <example>
    /// <code>
    /// Camera camera = new Webcam(e.DeviceName);
    /// camera.SetResolution(1280, 720);
    /// camera.Capture("/media/usb0/photo.jpg");
    ///
    /// camera.FrameReceived += (sender, frame) => SendToBrowser(frame.Jpeg);
    /// camera.StartStreaming();
    /// </code>
    /// </example>
    public abstract class Camera : IDisposable {
        /// <summary>For camera classes that derive from this one.</summary>
        protected Camera() {
        }

        /// <summary>The handler of FrameReceived</summary>
        public delegate void FrameReceivedEventHandler(Camera sender, FrameReceivedEventArgs e);

        /// <summary>A frame while streaming (<see cref="StartStreaming"/>), on the camera's own thread.</summary>
        public event FrameReceivedEventHandler? FrameReceived;

        /// <summary>The camera's name ("USB 2.0 Camera: USB Camera")</summary>
        public abstract string Name { get; }

        /// <summary>The sizes the camera has, with what it sends for each</summary>
        public abstract IReadOnlyList<CameraFormat> SupportedFormats { get; }

        /// <summary>The picture width in use</summary>
        public abstract int Width { get; }

        /// <summary>The picture height in use</summary>
        public abstract int Height { get; }

        /// <summary>What the camera sends for the size in use</summary>
        public abstract CameraPixelFormat PixelFormat { get; }

        /// <summary>The frame rate in use (frames per second)</summary>
        public abstract int FrameRate { get; }

        /// <summary>The JPEG quality (1 to 100) of pictures the library makes from raw pictures. Defaults to 85.</summary>
        public abstract int JpegQuality { get; set; }

        /// <summary>Whether <see cref="StartStreaming"/> is on</summary>
        public abstract bool IsStreaming { get; }

        /// <summary>The controls this camera has</summary>
        public abstract IReadOnlyList<CameraControl> SupportedControls { get; }

        /// <summary>Uses a size the camera has.</summary>
        /// <param name="width">The width, one of <see cref="SupportedFormats"/>'.</param>
        /// <param name="height">The height.</param>
        /// <param name="frameRate">Frames per second; 0: the camera's highest for that size.</param>
        public abstract void SetResolution(int width, int height, int frameRate = 0);

        /// <summary>Uses one of <see cref="SupportedFormats"/>, as it is.</summary>
        /// <param name="format">One of <see cref="SupportedFormats"/>.</param>
        /// <param name="frameRate">Frames per second; 0: the camera's highest for that size.</param>
        public abstract void SetResolution(CameraFormat format, int frameRate = 0);

        /// <summary>Takes a picture: a JPEG.</summary>
        /// <param name="timeout">How long to wait for the camera, in milliseconds (the first picture also waits for the exposure).</param>
        /// <exception cref="TimeoutException">The camera sent no picture in time.</exception>
        public abstract byte[] Capture(int timeout = 5000);

        /// <summary>Takes a picture and saves it as a JPEG file.</summary>
        /// <param name="path">The file to write.</param>
        public void Capture(string path) {
            ArgumentNullException.ThrowIfNull(path);
            File.WriteAllBytes(path, this.Capture());
        }

        /// <summary>Starts streaming: every frame comes as a JPEG in <see cref="FrameReceived"/>.</summary>
        public abstract void StartStreaming();

        /// <summary>Stops streaming; <see cref="FrameReceived"/> no longer fires. A frame being delivered finishes first.</summary>
        public abstract void StopStreaming();

        /// <summary>A control's range and value.</summary>
        /// <exception cref="NotSupportedException">The camera does not have this control.</exception>
        public abstract CameraControlValue GetControl(CameraControl control);

        /// <summary>Sets a control, in the camera's own units (<see cref="GetControl"/> gives its range).</summary>
        public abstract void SetControl(CameraControl control, int value);

        /// <summary>
        /// Raises <see cref="FrameReceived"/> with a copy of the frame. The
        /// frame is copied only when a handler is attached.
        /// </summary>
        /// <param name="jpeg">The frame as a JPEG.</param>
        /// <param name="width">Frame width in pixels.</param>
        /// <param name="height">Frame height in pixels.</param>
        protected void OnFrameReceived(ReadOnlySpan<byte> jpeg, int width, int height) {
            if (this.FrameReceived is { } handler) {
                handler(this, new FrameReceivedEventArgs(jpeg.ToArray(), width, height));
            }
        }

        /// <summary>Stops the camera (a frame being delivered finishes first) and closes it</summary>
        public void Dispose() {
            this.Dispose(true);
            GC.SuppressFinalize(this);
        }

        /// <summary>Stops and closes the camera.</summary>
        /// <param name="disposing">True from <see cref="Dispose()"/>, false from a finalizer.</param>
        protected virtual void Dispose(bool disposing) {
        }
    }
}
