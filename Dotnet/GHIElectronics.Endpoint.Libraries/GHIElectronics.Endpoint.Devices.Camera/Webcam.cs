using System.Runtime.InteropServices;
using GHIElectronics.Endpoint.Core.Internal;

namespace GHIElectronics.Endpoint.Devices.Camera {
    /// <summary>
    /// A USB webcam: any USB Video Class camera. Pictures come as JPEG files,
    /// whether the camera sends MJPEG or raw YUYV pictures.
    /// </summary>
    /// <remarks>
    /// Open it with the DeviceName of a Webcam from <c>UsbHostController</c>
    /// (the name can change when the webcam is plugged in again). The first
    /// picture waits until the camera's automatic exposure has settled (about
    /// a second); while pictures are taken the camera keeps running, so the
    /// next ones come at once. At first the size is 640x480. The events come
    /// on the camera's own thread. A webcam stays alive until it is disposed.
    /// </remarks>
    /// <example>
    /// <code>
    /// using var camera = new Webcam(e.DeviceName);
    /// camera.SetResolution(1280, 720);
    /// camera.Capture("/media/usb0/photo.jpg");
    ///
    /// camera.FrameReceived += (sender, frame) => SendToBrowser(frame.Jpeg);
    /// camera.StartStreaming();
    /// </code>
    /// </example>
    public sealed unsafe class Webcam : Camera {
        private readonly GCHandle self;
        private nint handle;
        private bool streaming;

        /// <summary>The handler of Disconnected</summary>
        public delegate void DisconnectedEventHandler(Webcam sender, EventArgs e);

        /// <summary>The webcam was unplugged</summary>
        public event DisconnectedEventHandler? Disconnected;

        /// <summary>Opens the webcam that UsbHostController reported.</summary>
        /// <param name="deviceName">The DeviceName of the Webcam event.</param>
        public Webcam(string deviceName) {
            ArgumentNullException.ThrowIfNull(deviceName);
            this.DeviceName = deviceName;
            this.self = GCHandle.Alloc(this);
            try {
                Libendpoint.Check(Libendpoint.CameraOpen(deviceName, &Frame, &Unplugged, GCHandle.ToIntPtr(this.self), out this.handle));
                var name = stackalloc byte[256];
                Libendpoint.Check(Libendpoint.CameraInfo(this.handle, name, 256, out _, out var count));
                this.Name = Marshal.PtrToStringUTF8((nint)name) ?? "";
                var formats = new List<CameraFormat>();
                for (var i = 0; i < count; i++) {
                    Libendpoint.Check(Libendpoint.CameraFormat(this.handle, i, out var width, out var height, out var pixelFormat, out var rate));
                    formats.Add(new CameraFormat(width, height, (CameraPixelFormat)pixelFormat, rate));
                }
                this.SupportedFormats = formats;
            }
            catch {
                if (this.handle != 0) {
                    Libendpoint.CameraClose(this.handle);
                    this.handle = 0;
                }
                this.self.Free();
                throw;
            }
        }

        /// <summary>What the webcam was opened with: the DeviceName of its UsbHostController event</summary>
        public string DeviceName { get; }

        /// <inheritdoc/>
        public override string Name { get; }

        /// <inheritdoc/>
        public override IReadOnlyList<CameraFormat> SupportedFormats { get; }

        /// <summary><c>true</c> while the webcam is plugged in.</summary>
        public bool Connected {
            get {
                var camera = this.handle;
                if (camera == 0) {
                    return false;
                }
                Libendpoint.Check(Libendpoint.CameraInfo(camera, null, 0, out var connected, out _));
                return connected != 0;
            }
        }

        /// <inheritdoc/>
        public override int Width => this.Resolution().Width;

        /// <inheritdoc/>
        public override int Height => this.Resolution().Height;

        /// <inheritdoc/>
        public override CameraPixelFormat PixelFormat => this.Resolution().PixelFormat;

        /// <inheritdoc/>
        public override int FrameRate => this.Resolution().FrameRate;

        /// <summary>The JPEG quality (1 to 100) of pictures the library makes from raw YUYV pictures. Defaults to 85.</summary>
        public override int JpegQuality {
            get {
                Libendpoint.Check(Libendpoint.CameraGetQuality(this.Handle(), out var quality));
                return quality;
            }
            set => Libendpoint.Check(Libendpoint.CameraSetQuality(this.Handle(), value));
        }

        /// <inheritdoc/>
        public override bool IsStreaming => this.streaming;

        /// <inheritdoc/>
        public override IReadOnlyList<CameraControl> SupportedControls =>
            Enum.GetValues<CameraControl>().Where(control => this.Get(control) != null).ToList();

        /// <summary>Uses a size the webcam has (MJPEG if the webcam has it at that size, else YUYV).</summary>
        /// <param name="width">The width, one of SupportedFormats'.</param>
        /// <param name="height">The height.</param>
        /// <param name="frameRate">Frames per second; 0: the webcam's highest for that size.</param>
        public override void SetResolution(int width, int height, int frameRate = 0) =>
            Libendpoint.Check(Libendpoint.CameraSetResolution(this.Handle(), width, height, frameRate, -1));

        /// <summary>Uses one of SupportedFormats, as it is (YUYV too).</summary>
        /// <param name="format">One of SupportedFormats.</param>
        /// <param name="frameRate">Frames per second; 0: the webcam's highest for that size.</param>
        public override void SetResolution(CameraFormat format, int frameRate = 0) {
            ArgumentNullException.ThrowIfNull(format);
            Libendpoint.Check(Libendpoint.CameraSetResolution(this.Handle(), format.Width, format.Height, frameRate, (int)format.PixelFormat));
        }

        /// <inheritdoc/>
        public override byte[] Capture(int timeout = 5000) {
            Libendpoint.Check(Libendpoint.CameraCapture(this.Handle(), timeout, out var jpeg, out var length));
            try {
                return new ReadOnlySpan<byte>(jpeg, length).ToArray();
            }
            finally {
                Libendpoint.CameraFree(jpeg);
            }
        }

        /// <inheritdoc/>
        public override void StartStreaming() {
            Libendpoint.Check(Libendpoint.CameraStartStreaming(this.Handle()));
            this.streaming = true;
        }

        /// <inheritdoc/>
        public override void StopStreaming() {
            Libendpoint.Check(Libendpoint.CameraStopStreaming(this.Handle()));
            this.streaming = false;
        }

        /// <inheritdoc/>
        public override CameraControlValue GetControl(CameraControl control) =>
            this.Get(control) ?? throw new NotSupportedException($"The camera has no {control} control");

        /// <inheritdoc/>
        public override void SetControl(CameraControl control, int value) =>
            Libendpoint.Check(Libendpoint.CameraSetControl(this.Handle(), (int)control, value));

        /// <inheritdoc/>
        protected override void Dispose(bool disposing) {
            var old = Interlocked.Exchange(ref this.handle, 0);
            if (old != 0) {
                Libendpoint.CameraClose(old);
                this.self.Free();
                this.streaming = false;
            }
            base.Dispose(disposing);
        }

        private CameraControlValue? Get(CameraControl control) {
            Libendpoint.Check(Libendpoint.CameraGetControl(this.Handle(), (int)control, out var supported, out var minimum, out var maximum,
                                                           out var step, out var defaultValue, out var value));
            return supported != 0 ? new CameraControlValue(control, minimum, maximum, step, defaultValue, value) : null;
        }

        private (int Width, int Height, CameraPixelFormat PixelFormat, int FrameRate) Resolution() {
            Libendpoint.Check(Libendpoint.CameraGetResolution(this.Handle(), out var width, out var height, out var pixelFormat, out var rate));
            return (width, height, (CameraPixelFormat)pixelFormat, rate);
        }

        private nint Handle() => this.handle != 0 ? this.handle : throw new ObjectDisposedException(nameof(Webcam));

        // From the camera's thread. A handler's exception must not stop the
        // frames (it cannot go back into the library): it is printed.
        [UnmanagedCallersOnly]
        private static void Frame(nint context, byte* jpeg, int length, int width, int height) {
            try {
                if (GCHandle.FromIntPtr(context).Target is Webcam camera) {
                    camera.OnFrameReceived(new ReadOnlySpan<byte>(jpeg, length), width, height);
                }
            }
            catch (Exception exception) {
                Console.Error.WriteLine($"Unhandled exception in FrameReceived: {exception}");
            }
        }

        [UnmanagedCallersOnly]
        private static void Unplugged(nint context) {
            try {
                if (GCHandle.FromIntPtr(context).Target is Webcam camera) {
                    camera.Disconnected?.Invoke(camera, EventArgs.Empty);
                }
            }
            catch (Exception exception) {
                Console.Error.WriteLine($"Unhandled exception in Disconnected: {exception}");
            }
        }
    }
}
