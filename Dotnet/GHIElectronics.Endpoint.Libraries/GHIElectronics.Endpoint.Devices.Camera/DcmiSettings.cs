namespace GHIElectronics.Endpoint.Devices.Camera {
    /// <summary>How the camera marks lines and frames (as in TinyCLR)</summary>
    public enum SynchronizationMode {
        /// <summary>The camera has HSYNC and VSYNC wires</summary>
        Hardware = 0,
        /// <summary>No sync wires: the camera puts sync codes in the data (ITU-R BT.656). 8-bit only.</summary>
        Embedded = 1,
    }

    /// <summary>How many data wires carry each sample (as in TinyCLR)</summary>
    public enum ExtendedDataMode {
        /// <summary>8 data wires (D0 to D7), what most cameras send</summary>
        Extended8bit = 0,
        /// <summary>10 data wires</summary>
        Extended10bit = 1,
        /// <summary>12 data wires</summary>
        Extended12bit = 2,
        /// <summary>14 data wires</summary>
        Extended14bit = 3,
    }

    /// <summary>What the camera sends to the DCMI</summary>
    public enum DcmiPixelFormat {
        /// <summary>16-bit RGB (5 red, 6 green, 5 blue bits), little endian: what the display shows</summary>
        Rgb565 = 0,
        /// <summary>YUV 4:2:2, two pixels in 4 bytes: Y0 U Y1 V</summary>
        Yuyv = 1,
        /// <summary>YUV 4:2:2, two pixels in 4 bytes: U Y0 V Y1</summary>
        Uyvy = 2,
        /// <summary>JPEG made by the camera itself</summary>
        Jpeg = 3,
        /// <summary>Raw 8-bit Bayer, blue-green / green-red rows</summary>
        BayerBggr8 = 4,
        /// <summary>Raw 8-bit Bayer, green-blue / red-green rows</summary>
        BayerGbrg8 = 5,
        /// <summary>Raw 8-bit Bayer, green-red / blue-green rows</summary>
        BayerGrbg8 = 6,
        /// <summary>Raw 8-bit Bayer, red-green / green-blue rows</summary>
        BayerRggb8 = 7,
    }

    /// <summary>What Capture and FrameReceived give</summary>
    public enum DcmiOutput {
        /// <summary>The pictures as the camera sends them: the fastest, nothing is converted</summary>
        Raw = 0,
        /// <summary>JPEG: encoded on the board from RGB565, YUYV or UYVY, or passed on when the camera sends JPEG</summary>
        Jpeg = 1,
    }

    /// <summary>
    /// How the camera's wires behave: TinyCLR's SetActiveSettings, as one object.
    /// The values come from the camera's datasheet; a camera driver (for example
    /// <c>Ov9655Controller</c>) sets them itself.
    /// </summary>
    public sealed class DcmiSettings {
        /// <summary>The HSYNC level that means "between lines" (DCMI's HSPOL): true high, false low</summary>
        public bool HorizontalSyncPolarity { get; set; }

        /// <summary>The VSYNC level that means "between frames" (DCMI's VSPOL): true high, false low</summary>
        public bool VerticalSyncPolarity { get; set; }

        /// <summary>The pixel clock edge the data is taken on: true rising, false falling</summary>
        public bool PixelClockPolarity { get; set; } = true;

        /// <summary>Separate sync wires, or sync codes in the data</summary>
        public SynchronizationMode SynchronizationMode { get; set; } = SynchronizationMode.Hardware;

        /// <summary>How many data wires carry each sample</summary>
        public ExtendedDataMode ExtendedDataMode { get; set; } = ExtendedDataMode.Extended8bit;

        /// <summary>
        /// The clock the board gives the camera, in Hz, while the DCMI is enabled.
        /// 0: the camera has its own clock, and the board's clock pin stays free.
        /// The board makes it by dividing its clock, so the rate it really runs at
        /// (<see cref="DcmiController.SourceClock"/>) can differ a little.
        /// </summary>
        public int SourceClock { get; set; }

        internal DcmiSettings Copy() => (DcmiSettings)this.MemberwiseClone();
    }

    /// <summary>A picture from <see cref="DcmiController.FrameReceived"/></summary>
    public sealed class DcmiFrameReceivedEventArgs : EventArgs {
        internal DcmiFrameReceivedEventArgs() { }

        /// <summary>
        /// The picture in its first <see cref="Length"/> bytes. The array is used
        /// again for the next picture: copy what you keep after the handler returns.
        /// </summary>
        public byte[] Data { get; internal set; } = Array.Empty<byte>();

        /// <summary>The bytes of the picture in <see cref="Data"/></summary>
        public int Length { get; internal set; }

        /// <summary>The picture's width in pixels</summary>
        public int Width { get; internal set; }

        /// <summary>The picture's height in pixels</summary>
        public int Height { get; internal set; }

        /// <summary>What <see cref="Data"/> holds (<see cref="DcmiPixelFormat.Jpeg"/> for JPEG output)</summary>
        public DcmiPixelFormat PixelFormat { get; internal set; }
    }
}
