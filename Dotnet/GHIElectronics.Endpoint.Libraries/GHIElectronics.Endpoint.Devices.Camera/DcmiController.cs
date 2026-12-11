using System.Runtime.InteropServices;
using GHIElectronics.Endpoint.Core;
using GHIElectronics.Endpoint.Core.Internal;

namespace GHIElectronics.Endpoint.Devices.Camera {
    /// <summary>
    /// The DCMI: the parallel camera interface. It takes the pictures a camera
    /// sends on its data wires; the camera itself is set up over I2C by its own
    /// driver (for example <c>Ov9655Controller</c>), as on TinyCLR OS.
    /// </summary>
    /// <remarks>
    /// <para>
    /// Creating the controller connects the DCMI's pins (until then they are
    /// free for other uses); disposing it gives them back. The camera's driver
    /// then sets the DCMI up: <see cref="SetActiveSettings"/> (how the camera's
    /// wires behave), <see cref="Enable"/> (the camera clock from the board, if
    /// the camera has none) and <see cref="SetFormat"/> (what the camera sends).
    /// </para>
    /// <para>
    /// <see cref="Capture(byte[], int)"/> takes the next whole picture. The DCMI
    /// keeps running for 3 seconds after it, so the next pictures come at once.
    /// <see cref="StartStreaming"/> gives every picture to
    /// <see cref="FrameReceived"/>, on the DCMI's own thread. <see cref="Output"/>
    /// chooses the pictures as the camera sends them (the default, the fastest)
    /// or as JPEG.
    /// </para>
    /// </remarks>
    /// <example>
    /// <code>
    /// using var dcmi = new DcmiController(EPM815.Dcmi.Dcmi1);
    /// using var camera = new Ov9655Controller(dcmi, EPM815.I2c.I2c6, gpio,
    ///     resetPin: EPM815.Gpio.Pin.PA5, powerDownPin: EPM815.Gpio.Pin.PC13);
    /// camera.SetResolution(Ov9655Controller.Resolution.Vga);
    ///
    /// var picture = new byte[dcmi.FrameSize];
    /// dcmi.Capture(picture, 1000);              // RGB565, ready for the display
    ///
    /// dcmi.Output = DcmiOutput.Jpeg;
    /// File.WriteAllBytes("/data/photo.jpg", dcmi.Capture());
    /// </code>
    /// </example>
    public sealed unsafe class DcmiController : IDisposable {
        private readonly GCHandle self;
        private readonly DcmiFrameReceivedEventArgs frame = new();
        private DcmiSettings settings = new();
        private nint handle;
        private bool clockConnected;
        private DcmiOutput output = DcmiOutput.Raw;
        private int jpegQuality = 90;
        private bool streaming;

        /// <summary>The handler of FrameReceived</summary>
        public delegate void FrameReceivedEventHandler(DcmiController sender, DcmiFrameReceivedEventArgs e);

        /// <summary>
        /// Every picture while streaming, on the DCMI's own thread. A slow handler
        /// gets the newest picture next; the ones in between are skipped.
        /// </summary>
        public event FrameReceivedEventHandler? FrameReceived;

        /// <summary>Connects the DCMI's pins and starts the camera interface.</summary>
        /// <param name="port">The board's DCMI, for example <c>EPM815.Dcmi.Dcmi1</c>.</param>
        public DcmiController(string port) {
            ArgumentNullException.ThrowIfNull(port);
            this.Port = port;
            BoardSupport.Current.DcmiInitialize(port);
            this.self = GCHandle.Alloc(this);
            try {
                var device = BoardSupport.Current.DcmiGetDeviceName(port);
                Libendpoint.Check(Libendpoint.DcmiOpen(device, &Frame, GCHandle.ToIntPtr(this.self), out this.handle));
            }
            catch {
                this.self.Free();
                BoardSupport.Current.DcmiUnInitialize(port);
                throw;
            }
        }

        /// <summary>The DCMI the controller was created with</summary>
        public string Port { get; }

        /// <summary>The settings in use (a copy: change them with <see cref="SetActiveSettings"/>)</summary>
        public DcmiSettings ActiveSettings => this.settings.Copy();

        /// <summary>Whether the DCMI is enabled (the board's camera clock runs, if the settings ask for it)</summary>
        public bool IsEnabled { get; private set; }

        /// <summary>The clock the board gives the camera now, in Hz (0: none)</summary>
        public int SourceClock {
            get {
                Libendpoint.Check(Libendpoint.DcmiGetClock(this.Handle, out var hz));
                return hz;
            }
        }

        /// <summary>
        /// How the camera's wires behave (from the camera's datasheet). Not while
        /// streaming. If the DCMI is enabled, the camera clock changes at once.
        /// </summary>
        public void SetActiveSettings(DcmiSettings settings) {
            ArgumentNullException.ThrowIfNull(settings);
            if (settings.SourceClock < 0) {
                throw new ArgumentOutOfRangeException(nameof(settings), "SourceClock must be 0 (the camera's own clock) or a frequency in Hz");
            }
            var dataWidth = settings.ExtendedDataMode switch {
                ExtendedDataMode.Extended8bit => 8,
                ExtendedDataMode.Extended10bit => 10,
                ExtendedDataMode.Extended12bit => 12,
                ExtendedDataMode.Extended14bit => 14,
                _ => throw new ArgumentOutOfRangeException(nameof(settings), "There is no such ExtendedDataMode"),
            };
            Libendpoint.Check(Libendpoint.DcmiSetBus(this.Handle,
                settings.HorizontalSyncPolarity ? 1 : 0,
                settings.VerticalSyncPolarity ? 1 : 0,
                settings.PixelClockPolarity ? 1 : 0,
                settings.SynchronizationMode == SynchronizationMode.Embedded ? 1 : 0,
                dataWidth));
            this.settings = settings.Copy();
            if (this.IsEnabled) {
                this.ApplyClock();
            }
        }

        /// <summary>
        /// Starts the camera clock from the board (if the settings ask for one).
        /// A camera driver calls it before it sets the camera up: most cameras do
        /// not answer on I2C without their clock.
        /// </summary>
        public void Enable() {
            this.ApplyClock();
            this.IsEnabled = true;
        }

        /// <summary>Stops streaming and the camera clock, and gives the clock pin back</summary>
        public void Disable() {
            this.StopStreaming();
            this.SetClock(0);
            this.IsEnabled = false;
        }

        /// <summary>
        /// What the camera sends: a camera driver sets it together with the camera.
        /// Not while streaming.
        /// </summary>
        public void SetFormat(int width, int height, DcmiPixelFormat pixelFormat) {
            Libendpoint.Check(Libendpoint.DcmiSetFormat(this.Handle, width, height, (int)pixelFormat));
        }

        /// <summary>The width of the pictures, in pixels</summary>
        public int Width => this.Format().Width;

        /// <summary>The height of the pictures, in pixels</summary>
        public int Height => this.Format().Height;

        /// <summary>What the camera sends</summary>
        public DcmiPixelFormat PixelFormat => this.Format().PixelFormat;

        /// <summary>
        /// The bytes of one picture as the camera sends it: the size of the array
        /// for <see cref="Capture(byte[], int)"/>. JPEG pictures are smaller.
        /// </summary>
        public int FrameSize => this.Format().FrameSize;

        /// <summary>
        /// What <see cref="Capture(byte[], int)"/> and <see cref="FrameReceived"/>
        /// give: <see cref="DcmiOutput.Raw"/> (the default) or JPEG.
        /// </summary>
        public DcmiOutput Output {
            get => this.output;
            set {
                Libendpoint.Check(Libendpoint.DcmiSetOutput(this.Handle, (int)value, this.jpegQuality));
                this.output = value;
            }
        }

        /// <summary>The quality of JPEG output, 1 to 100 (90 at first)</summary>
        public int JpegQuality {
            get => this.jpegQuality;
            set {
                Libendpoint.Check(Libendpoint.DcmiSetOutput(this.Handle, (int)this.output, value));
                this.jpegQuality = value;
            }
        }

        /// <summary>Whether <see cref="FrameReceived"/> gets pictures</summary>
        public bool IsStreaming => this.streaming;

        /// <summary>Takes the next whole picture into data.</summary>
        /// <returns>The bytes of the picture.</returns>
        /// <exception cref="TimeoutException">No picture came in time (check the camera and the settings).</exception>
        public int Capture(byte[] data, int timeoutMilliseconds) {
            ArgumentNullException.ThrowIfNull(data);
            return this.Capture(data, 0, data.Length, timeoutMilliseconds);
        }

        /// <summary>Takes the next whole picture into data, from offset, at most count bytes.</summary>
        /// <returns>The bytes of the picture.</returns>
        public int Capture(byte[] data, int offset, int count, int timeoutMilliseconds) {
            ArgumentNullException.ThrowIfNull(data);
            if (offset < 0 || count < 0 || offset + count > data.Length) {
                throw new ArgumentOutOfRangeException(nameof(offset), "offset and count must be inside data");
            }
            fixed (byte* p = data) {
                Libendpoint.Check(Libendpoint.DcmiCapture(this.Handle, p + offset, count, timeoutMilliseconds, out var length));
                return length;
            }
        }

        /// <summary>Takes the next whole picture.</summary>
        public byte[] Capture(int timeoutMilliseconds = 5000) {
            var buffer = new byte[this.FrameSize];
            var length = this.Capture(buffer, timeoutMilliseconds);
            if (length != buffer.Length) {
                Array.Resize(ref buffer, length);
            }
            return buffer;
        }

        /// <summary>Takes the next whole picture and saves it to a file.</summary>
        public void Capture(string path, int timeoutMilliseconds = 5000) => File.WriteAllBytes(path, this.Capture(timeoutMilliseconds));

        /// <summary>Starts giving every picture to <see cref="FrameReceived"/></summary>
        public void StartStreaming() {
            Libendpoint.Check(Libendpoint.DcmiStartStreaming(this.Handle));
            this.streaming = true;
        }

        /// <summary>Stops giving pictures to <see cref="FrameReceived"/></summary>
        public void StopStreaming() {
            if (!this.streaming) {
                return;
            }
            Libendpoint.Check(Libendpoint.DcmiStopStreaming(this.Handle));
            this.streaming = false;
        }

        /// <summary>Stops the DCMI and the camera clock, and gives the pins back</summary>
        public void Dispose() {
            if (this.handle == 0) {
                return;
            }
            Libendpoint.DcmiClose(this.handle);
            this.handle = 0;
            this.self.Free();
            BoardSupport.Current.DcmiUnInitialize(this.Port);
            this.clockConnected = false;
            this.IsEnabled = false;
            this.streaming = false;
        }

        private nint Handle => this.handle != 0 ? this.handle : throw new ObjectDisposedException(nameof(DcmiController));

        private void ApplyClock() => this.SetClock(this.settings.SourceClock);

        private void SetClock(int hz) {
            if (hz > 0 && !this.clockConnected) {
                BoardSupport.Current.DcmiConnectClock(this.Port, true);
                this.clockConnected = true;
            }
            try {
                Libendpoint.Check(Libendpoint.DcmiSetClock(this.Handle, hz, out _));
            }
            catch {
                if (hz > 0) {
                    this.ReleaseClockPin();
                }
                throw;
            }
            if (hz == 0) {
                this.ReleaseClockPin();
            }
        }

        private void ReleaseClockPin() {
            if (this.clockConnected) {
                BoardSupport.Current.DcmiConnectClock(this.Port, false);
                this.clockConnected = false;
            }
        }

        private (int Width, int Height, DcmiPixelFormat PixelFormat, int FrameSize) Format() {
            Libendpoint.Check(Libendpoint.DcmiGetFormat(this.Handle, out var width, out var height, out var pixelFormat, out var frameSize));
            return (width, height, (DcmiPixelFormat)pixelFormat, frameSize);
        }

        [UnmanagedCallersOnly]
        private static void Frame(nint context, byte* data, int length, int width, int height, int pixelFormat) {
            try {
                if (GCHandle.FromIntPtr(context).Target is DcmiController dcmi && dcmi.FrameReceived is { } handler) {
                    var e = dcmi.frame;
                    if (e.Data.Length < length) {
                        e.Data = new byte[length];
                    }
                    new ReadOnlySpan<byte>(data, length).CopyTo(e.Data);
                    e.Length = length;
                    e.Width = width;
                    e.Height = height;
                    e.PixelFormat = (DcmiPixelFormat)pixelFormat;
                    handler(dcmi, e);
                }
            }
            catch (Exception exception) {
                Console.Error.WriteLine($"Unhandled exception in FrameReceived: {exception}");
            }
        }
    }
}
