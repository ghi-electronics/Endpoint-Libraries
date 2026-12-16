#nullable enable
// System.Drawing.Imaging.PixelFormat lives in System.Drawing.Common and is
// annotated as Windows-only, but we only read the enum values (ints) - we
// never touch the GDI+ Bitmap types that actually need Windows. Silence the
// lint for the whole file.
#pragma warning disable CA1416
using System;
using System.IO;
using System.Text.Json;
using System.Text.Json.Nodes;

using GHIElectronics.Endpoint.Core.Internal;

namespace GHIElectronics.Endpoint.Devices.Display {
    using PixelFormat = System.Drawing.Imaging.PixelFormat;

    /// <summary>
    /// A display on the board. This class is abstract: the library ships one
    /// concrete subclass, <see cref="ParallelDisplayController"/>, for the
    /// built-in parallel RGB panel. Customers wiring any
    /// other kind of panel (SPI, I2C, custom) subclass this directly and drive
    /// the hardware through the Core <c>Spi</c>/<c>I2c</c>/<c>Gpio</c> APIs.
    /// The abstract contract is: open the panel on <see cref="Enable"/>,
    /// close it on <see cref="Disable"/>, push pixels on
    /// <see cref="Flush(ReadOnlySpan{byte})"/>.
    /// </summary>
    /// <example>
    /// <code>
    /// using var display = DisplayController.GetDefault();
    /// if (display != null) {
    ///     display.Enable();
    ///     display.ShowLogo();                              // optional
    ///     display.Flush(bitmapBytes, PixelFormat.Format32bppArgb);
    /// }
    /// </code>
    /// </example>
    public abstract class DisplayController : IDisposable {
        private const string ConfigPath = "/config/display.json";
        private const string SplashPath = "/config/splash.env";

        // This program's settings (a whole display.json): the saved settings
        // until SetSettings changes them.
        private static readonly object settingsLock = new();
        private static JsonObject? current;

        private static JsonObject Current {
            get {
                lock (settingsLock) {
                    return current ??= LoadConfig();
                }
            }
        }

        /// <summary>This program's settings as JSON text, for the native Enable.</summary>
        private protected static string CurrentJson {
            get {
                lock (settingsLock) {
                    return (current ??= LoadConfig()).ToJsonString();
                }
            }
        }

        /// <summary>Visible width of the panel in pixels.</summary>
        public abstract int Width { get; }

        /// <summary>Visible height of the panel in pixels.</summary>
        public abstract int Height { get; }

        /// <summary>True once the panel driver / init path has run and the panel is ready to receive pixels.</summary>
        public abstract bool IsEnabled { get; }

        /// <summary>
        /// Loads the panel driver / runs the init sequence. Throws if the
        /// apply fails.
        /// </summary>
        public abstract void Enable();

        /// <summary>Reverse of <see cref="Enable"/>. Safe to call when nothing is enabled.</summary>
        public abstract void Disable();

        /// <summary>
        /// Push a full-screen frame. Pixel format defaults to
        /// <see cref="PixelFormat.Format16bppRgb565"/>.
        /// </summary>
        public void Flush(ReadOnlySpan<byte> pixels) =>
            Flush(pixels, PixelFormat.Format16bppRgb565);

        /// <summary>Push a full-screen frame in the given format.</summary>
        public void Flush(ReadOnlySpan<byte> pixels, PixelFormat format) =>
            Flush(pixels, format, 0, 0, Width, Height);

        /// <summary>Push a region of the panel. The subclass handles any pixel-format conversion.</summary>
        public abstract void Flush(ReadOnlySpan<byte> pixels, PixelFormat format,
                                    int x, int y, int width, int height);

        /// <summary>
        /// Reads the <c>logo</c> filename from <c>/config/display.json</c>,
        /// decodes the 24-bit BMP file from <c>/config</c>, and calls
        /// <see cref="Flush(ReadOnlySpan{byte},PixelFormat,int,int,int,int)"/>
        /// with it. No-op if the file is missing or not a 24-bit uncompressed BMP.
        /// Virtual so a subclass can replace the behaviour (e.g. pre-convert
        /// to the panel's native format once instead of on every call).
        /// </summary>
        public virtual void ShowLogo() {
            string? name = GetSettings().Logo;
            if (string.IsNullOrEmpty(name)) return;
            if (!BmpReader.TryRead24bppBgr(Path.Combine("/config", name),
                                           out byte[] pixels, out int w, out int h)) return;
            // A logo larger than the panel shows its top-left part
            int cw = Math.Min(w, Width), ch = Math.Min(h, Height);
            if (cw <= 0 || ch <= 0) return;
            if (cw != w || ch != h) {
                var cropped = new byte[cw * ch * 3];
                for (int row = 0; row < ch; row++) {
                    Buffer.BlockCopy(pixels, row * w * 3, cropped, row * cw * 3, cw * 3);
                }
                pixels = cropped;
            }
            Flush(pixels, PixelFormat.Format24bppRgb, 0, 0, cw, ch);
        }

        /// <summary>Calls <see cref="Disable"/> and releases any resources the subclass holds.</summary>
        public abstract void Dispose();

        /// <summary>
        /// This program's settings for the built-in display: the saved
        /// settings (<c>/config/display.json</c>) until <see cref="SetSettings"/>
        /// changes them. Changes to the returned object do nothing until
        /// passed back to <see cref="SetSettings"/>.
        /// </summary>
        public static DisplaySettings GetSettings() {
            var config = Current;
            return new DisplaySettings {
                Type = ParseType(config["type"]?.GetValue<string>()),
                EnableAtBoot = config["enableAtBoot"]?.GetValue<bool>() ?? false,
                Logo = config["logo"]?.GetValue<string>(),
                Backlight = ReadBacklight(config["backlight"]?.AsObject()),
                Parallel = ReadParallel(config["parallel"]?.AsObject()),
            };
        }

        /// <summary>
        /// Changes this program's settings, for example other timings.
        /// Nothing is applied until <see cref="Enable"/>, and nothing is
        /// saved until <see cref="Save"/>: without Save, the board starts
        /// again with the saved settings.
        /// </summary>
        public static void SetSettings(DisplaySettings settings) {
            ArgumentNullException.ThrowIfNull(settings);

            var config = (JsonObject)Current.DeepClone();
            config["version"] = 1;
            config["enableAtBoot"] = settings.EnableAtBoot;
            config["type"] = TypeToString(settings.Type);
            config["logo"] = settings.Logo;
            config["backlight"] = WriteBacklight(settings.Backlight);
            config["parallel"] = WriteParallel(settings.Parallel);

            // Drop keys from older firmware schemas so the file stays tidy.
            config.Remove("nativeLcd");
            config.Remove("spi");
            config.Remove("i2c");
            config.Remove("touch");

            lock (settingsLock) {
                current = config;
            }
        }

        /// <summary>
        /// Saves this program's settings to <c>/config/display.json</c>, so
        /// the board starts with them and later programs read them.
        /// </summary>
        public static void Save() {
            JsonObject config;
            lock (settingsLock) {
                config = (JsonObject)(current ??= LoadConfig()).DeepClone();
            }
            SaveConfig(config);
            SaveSplashEnv(GetSettings());
        }

        /// <summary>
        /// The built-in display controller for this board, or null if
        /// <c>/config/display.json</c> says the type is <see cref="DisplayType.None"/>.
        /// Customers using a custom (SPI/I2C/other) panel instantiate their
        /// own subclass of <see cref="DisplayController"/> directly instead.
        /// </summary>
        public static DisplayController? GetDefault() {
            var s = GetSettings();
            return s.Type == DisplayType.Parallel ? new ParallelDisplayController() : null;
        }

        // ------- helpers -------

        private static JsonObject LoadConfig() {
            if (!File.Exists(ConfigPath)) {
                return new JsonObject { ["version"] = 1 };
            }
            using var stream = File.OpenRead(ConfigPath);
            var node = JsonNode.Parse(stream);
            return node?.AsObject() ?? new JsonObject { ["version"] = 1 };
        }

        private static void SaveConfig(JsonObject config) {
            var tmp = ConfigPath + ".tmp";
            var options = new JsonSerializerOptions { WriteIndented = true };
            File.WriteAllText(tmp, config.ToJsonString(options));
            File.Move(tmp, ConfigPath, overwrite: true);
        }

        private static DisplayType ParseType(string? s) => s?.ToLowerInvariant() switch {
            "parallel" => DisplayType.Parallel,
            _ => DisplayType.None,
        };

        private static string TypeToString(DisplayType t) => t switch {
            DisplayType.Parallel => "parallel",
            _ => "none",
        };

        private static BacklightSettings? ReadBacklight(JsonObject? o) {
            if (o == null) return null;
            // New schema: a single packed "pin" (chip-neutral EPM/EPN pin number).
            int? pin = o["pin"]?.GetValue<int?>();
            // Legacy schema from 0.3.x: "gpioChip" ("gpiochipN") + "gpioPin" (line).
            // We can't losslessly reverse those to a packed pin without the
            // original chip's port ordering, so we leave Pin = -1 and rely on
            // the next SetSettings call (migration-on-write) to put the new
            // keys in place. The user's live backlight continues to work
            // because the native Display.cpp still reads the legacy keys as
            // a fallback.
            var legacyChip = o["gpioChip"]?.GetValue<string>();
            var legacyPin = o["gpioPin"]?.GetValue<int?>();
            if (pin == null && legacyChip == null && legacyPin == null) return null;
            return new BacklightSettings {
                Pin = pin ?? -1,
                ActivePolarity = ParsePolarity(o["activePolarity"]?.GetValue<string>()),
            };
        }

        private static JsonObject WriteBacklight(BacklightSettings? b) {
            var o = new JsonObject {
                ["activePolarity"] = PolarityToString(b?.ActivePolarity ?? SignalPolarity.ActiveHigh),
            };
            if (b != null && b.Pin >= 0) {
                // Resolve the packed pin into gpiochip + line via the chip
                // detected at startup; the native Display.cpp reads these.
                o["pin"] = b.Pin;
                o["chip"] = PeripheralPins.ChipGetChipId(b.Pin);
                o["line"] = PeripheralPins.ChipGetLineId(b.Pin);
            }
            return o;
        }

        // U-Boot paints the boot logo, and it has no JSON parser, so the three
        // values it needs are mirrored into a key=value file it reads with
        // "env import -t". Same file name and same keys on EPM815 and EPN.
        private static void SaveSplashEnv(DisplaySettings settings) {
            var logo = settings.Logo;
            // The name goes into U-Boot's environment verbatim, so anything
            // outside a plain filename is dropped rather than escaped.
            if (!string.IsNullOrEmpty(logo) && logo.IndexOfAny(UnsafeLogoChars) >= 0) logo = null;

            var text = new System.Text.StringBuilder();
            text.Append("splash=").Append(settings.EnableAtBoot && logo != null ? "on" : "off").Append('\n');
            if (logo != null) text.Append("splash_logo=").Append(logo).Append('\n');

            var b = settings.Backlight;
            if (b != null && b.Pin >= 0) {
                // U-Boot names each 16-line GPIO bank gpioa, gpiob, ... in chip
                // order, so the bank letter is the chip index.
                int chip = PeripheralPins.ChipGetChipId(b.Pin);
                int line = PeripheralPins.ChipGetLineId(b.Pin);
                text.Append("splash_backlight=gpio").Append((char)('a' + chip)).Append(line).Append('\n');
                text.Append("splash_backlight_on=")
                    .Append(b.ActivePolarity == SignalPolarity.ActiveLow ? '0' : '1').Append('\n');
            }

            var tmp = SplashPath + ".tmp";
            File.WriteAllText(tmp, text.ToString());
            File.Move(tmp, SplashPath, overwrite: true);
        }

        private static readonly char[] UnsafeLogoChars = { '\n', '\r', '=', '\0', '/', '\\' };

        private static SignalPolarity ParsePolarity(string? s) =>
            s?.ToLowerInvariant() == "activelow" ? SignalPolarity.ActiveLow : SignalPolarity.ActiveHigh;

        private static string PolarityToString(SignalPolarity p) =>
            p == SignalPolarity.ActiveLow ? "activeLow" : "activeHigh";

        private static ParallelLcdSettings? ReadParallel(JsonObject? o) {
            if (o == null) return null;
            return new ParallelLcdSettings {
                Width = o["width"]?.GetValue<int>() ?? 0,
                Height = o["height"]?.GetValue<int>() ?? 0,
                PixelClockHz = o["pixelClockHz"]?.GetValue<int>() ?? 0,
                HFrontPorch = o["hFrontPorch"]?.GetValue<int>() ?? 0,
                HBackPorch = o["hBackPorch"]?.GetValue<int>() ?? 0,
                HSync = o["hSync"]?.GetValue<int>() ?? 0,
                VFrontPorch = o["vFrontPorch"]?.GetValue<int>() ?? 0,
                VBackPorch = o["vBackPorch"]?.GetValue<int>() ?? 0,
                VSync = o["vSync"]?.GetValue<int>() ?? 0,
                BitsPerPixel = o["bitsPerPixel"]?.GetValue<int>() ?? 16,
                DataEnablePolarity = (o["deActiveLow"]?.GetValue<bool>() ?? false)
                    ? SignalPolarity.ActiveLow : SignalPolarity.ActiveHigh,
                PixelClockEdge = (o["pixelClockFalling"]?.GetValue<bool>() ?? false)
                    ? ClockEdge.Falling : ClockEdge.Rising,
            };
        }

        private static JsonObject WriteParallel(ParallelLcdSettings? p) {
            p ??= new ParallelLcdSettings();
            return new JsonObject {
                ["width"] = p.Width,
                ["height"] = p.Height,
                ["pixelClockHz"] = p.PixelClockHz,
                ["hFrontPorch"] = p.HFrontPorch,
                ["hBackPorch"] = p.HBackPorch,
                ["hSync"] = p.HSync,
                ["vFrontPorch"] = p.VFrontPorch,
                ["vBackPorch"] = p.VBackPorch,
                ["vSync"] = p.VSync,
                ["bitsPerPixel"] = p.BitsPerPixel,
                ["deActiveLow"] = p.DataEnablePolarity == SignalPolarity.ActiveLow,
                ["pixelClockFalling"] = p.PixelClockEdge == ClockEdge.Falling,
            };
        }
    }

    // The SoC's parallel RGB LCD controller (DRM "DPI"): Enable opens /dev/fb0,
    // the real framebuffer stride is used, and Flush converts the source pixel
    // format to the panel's bit depth.
    /// <summary>
    /// The built-in parallel RGB display. <see cref="Enable"/> turns it on;
    /// <see cref="Flush(System.ReadOnlySpan{byte},System.Drawing.Imaging.PixelFormat,int,int,int,int)"/>
    /// shows pixels in any of the supported pixel formats.
    /// </summary>
    public sealed unsafe partial class ParallelDisplayController : DisplayController {
        // /dev/fb0 mapped into memory. Pixels are written through the mapping,
        // not with write(): on EPN256 the kernel keeps /dev/fb0 as a shadow
        // copy and only copies changes made through a mapping to the screen.
        private Microsoft.Win32.SafeHandles.SafeFileHandle? framebuffer;
        private byte* memory;
        private nuint memorySize;
        private int stride;
        private int targetBpp = 16;
        private int width;
        private int height;

        /// <inheritdoc />
        public override int Width => this.width == 0
            ? GetSettings().Parallel?.Width ?? 0 : this.width;
        /// <inheritdoc />
        public override int Height => this.height == 0
            ? GetSettings().Parallel?.Height ?? 0 : this.height;

        /// <inheritdoc />
        public override bool IsEnabled {
            get {
                Libendpoint.Check(Libendpoint.DisplayIsEnabled(out int r));
                return r != 0;
            }
        }

        // Opens /dev/fb0 and reads the live stride and bits-per-pixel from
        // /sys/class/graphics/fb0 (they win over display.json if the kernel
        // pinned a different format).
        /// <summary>
        /// Turns the display on with the settings in <c>/config/display.json</c>.
        /// </summary>
        public override void Enable() {
            Libendpoint.Check(Libendpoint.DisplayEnableJson(CurrentJson));
            var p = GetSettings().Parallel ?? new ParallelLcdSettings();
            this.width = p.Width;
            this.height = p.Height;
            this.targetBpp = p.BitsPerPixel == 0 ? 16 : p.BitsPerPixel;
            // MA35D1 DCUltra pins fb0 at 32 bpp BGRX8888 regardless of what
            // display.json's BitsPerPixel says; trust the kernel.
            try {
                var b = File.ReadAllText("/sys/class/graphics/fb0/bits_per_pixel").Trim();
                if (int.TryParse(b, out int parsedBpp) && parsedBpp > 0) this.targetBpp = parsedBpp;
            } catch { /* keep the configured value */ }
            this.stride = this.width * (this.targetBpp / 8);
            try {
                var s = File.ReadAllText("/sys/class/graphics/fb0/stride").Trim();
                if (int.TryParse(s, out int parsed) && parsed > 0) this.stride = parsed;
            } catch { /* keep the fallback */ }
            this.Unmap();
            this.framebuffer = File.OpenHandle("/dev/fb0", FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite);
            this.memorySize = (nuint)((long)this.stride * this.height);
            const int ProtReadWrite = 3, MapShared = 1;
            var mapped = Mmap(0, this.memorySize, ProtReadWrite, MapShared, (int)this.framebuffer.DangerousGetHandle(), 0);
            if (mapped == -1) {
                this.Unmap();
                throw new IOException("Cannot map /dev/fb0");
            }
            this.memory = (byte*)mapped;
        }

        private void Unmap() {
            if (this.memory != null) {
                _ = Munmap((nint)this.memory, this.memorySize);
                this.memory = null;
            }
            this.framebuffer?.Dispose();
            this.framebuffer = null;
        }

        [System.Runtime.InteropServices.LibraryImport("libc", EntryPoint = "mmap")]
        private static partial nint Mmap(nint address, nuint length, int protection, int flags, int fd, nint offset);

        [System.Runtime.InteropServices.LibraryImport("libc", EntryPoint = "munmap")]
        private static partial int Munmap(nint address, nuint length);

        /// <summary>Turns the display off.</summary>
        public override void Disable() {
            this.Unmap();
            Libendpoint.Check(Libendpoint.DisplayDisable());
        }

        /// <summary>
        /// Writes <paramref name="pixels"/> to the region (<paramref name="x"/>, <paramref name="y"/>,
        /// <paramref name="width"/>, <paramref name="height"/>), converting from <paramref name="format"/>
        /// to the framebuffer's native depth (16, 24, or 32 bpp) one row at a time.
        /// </summary>
        /// <param name="pixels">Source pixels in <paramref name="format"/>, laid out row by row with no padding.</param>
        /// <param name="format">Source pixel format: Rgb565, Rgb24, Rgb32 or Argb32.</param>
        /// <param name="x">Left edge of the target region in pixels.</param>
        /// <param name="y">Top edge of the target region in pixels.</param>
        /// <param name="width">Region width in pixels.</param>
        /// <param name="height">Region height in pixels.</param>
        /// <exception cref="InvalidOperationException">Called before <see cref="Enable"/>.</exception>
        /// <exception cref="ArgumentException">The region extends outside the panel or the buffer is too small.</exception>
        /// <exception cref="NotSupportedException">The requested source-to-target format conversion is not implemented.</exception>
        public override void Flush(ReadOnlySpan<byte> pixels, PixelFormat format,
                                    int x, int y, int width, int height) {
            if (this.memory == null) {
                throw new InvalidOperationException("Flush called before Enable");
            }
            if (x < 0 || y < 0 || width <= 0 || height <= 0
                || x + width > this.width || y + height > this.height) {
                throw new ArgumentException("Flush region outside the panel");
            }
            int targetBytesPerPixel = this.targetBpp / 8;
            int sourceStride = format switch {
                PixelFormat.Format16bppRgb565 => width * 2,
                PixelFormat.Format24bppRgb    => width * 3,
                PixelFormat.Format32bppRgb or PixelFormat.Format32bppArgb => width * 4,
                _ => throw new NotSupportedException($"Unsupported source pixel format: {format}"),
            };
            if (pixels.Length < sourceStride * height) {
                throw new ArgumentException("Pixel buffer is smaller than the region");
            }

            // Converted straight into the mapped screen memory, one row at a time
            int rowBytes = width * targetBytesPerPixel;
            for (int r = 0; r < height; r++) {
                var src = pixels.Slice(r * sourceStride, sourceStride);
                var dst = new Span<byte>(this.memory + (long)(y + r) * this.stride + (long)x * targetBytesPerPixel, rowBytes);
                ConvertRow(src, dst, format, this.targetBpp, width);
            }
        }

        /// <summary>Calls <see cref="Disable"/> (best-effort - swallows any exception).</summary>
        public override void Dispose() {
            try { Disable(); } catch { /* best effort */ }
        }

        private static void ConvertRow(ReadOnlySpan<byte> src, Span<byte> dst,
                                       PixelFormat format, int targetBpp, int pixels) {
            if (format == PixelFormat.Format16bppRgb565 && targetBpp == 16) {
                src.Slice(0, pixels * 2).CopyTo(dst);
                return;
            }
            if (targetBpp == 16) {
                int srcBpp = format switch {
                    PixelFormat.Format24bppRgb => 3,
                    PixelFormat.Format32bppRgb or PixelFormat.Format32bppArgb => 4,
                    _ => throw new NotSupportedException($"Cannot convert {format} to RGB565"),
                };
                for (int p = 0; p < pixels; p++) {
                    byte b = src[p * srcBpp + 0];
                    byte g = src[p * srcBpp + 1];
                    byte re = src[p * srcBpp + 2];
                    ushort v = (ushort)(((re >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
                    dst[p * 2 + 0] = (byte)(v & 0xFF);
                    dst[p * 2 + 1] = (byte)(v >> 8);
                }
                return;
            }
            if (targetBpp == 24) {
                if (format == PixelFormat.Format24bppRgb) {
                    src.Slice(0, pixels * 3).CopyTo(dst);
                    return;
                }
                if (format is PixelFormat.Format32bppRgb or PixelFormat.Format32bppArgb) {
                    for (int p = 0; p < pixels; p++) {
                        dst[p * 3 + 0] = src[p * 4 + 0];
                        dst[p * 3 + 1] = src[p * 4 + 1];
                        dst[p * 3 + 2] = src[p * 4 + 2];
                    }
                    return;
                }
            }
            if (targetBpp == 32) {
                // BGRX8888 target (MA35D1 DCUltra default). Source bytes are
                // {B, G, R} / {B, G, R, A} little-endian; destination is
                // {B, G, R, X}. Unpack RGB565 by replicating the top bits down.
                if (format == PixelFormat.Format16bppRgb565) {
                    for (int p = 0; p < pixels; p++) {
                        byte lo = src[p * 2 + 0], hi = src[p * 2 + 1];
                        int r5 = (hi >> 3) & 0x1F;
                        int g6 = ((hi & 0x07) << 3) | ((lo >> 5) & 0x07);
                        int b5 = lo & 0x1F;
                        dst[p * 4 + 0] = (byte)((b5 << 3) | (b5 >> 2));
                        dst[p * 4 + 1] = (byte)((g6 << 2) | (g6 >> 4));
                        dst[p * 4 + 2] = (byte)((r5 << 3) | (r5 >> 2));
                        dst[p * 4 + 3] = 0;
                    }
                    return;
                }
                if (format == PixelFormat.Format24bppRgb) {
                    for (int p = 0; p < pixels; p++) {
                        dst[p * 4 + 0] = src[p * 3 + 0];
                        dst[p * 4 + 1] = src[p * 3 + 1];
                        dst[p * 4 + 2] = src[p * 3 + 2];
                        dst[p * 4 + 3] = 0;
                    }
                    return;
                }
                if (format is PixelFormat.Format32bppRgb or PixelFormat.Format32bppArgb) {
                    src.Slice(0, pixels * 4).CopyTo(dst);
                    return;
                }
            }
            throw new NotSupportedException($"Cannot convert {format} to {targetBpp}bpp");
        }
    }

    /// <summary>Minimal 24-bit uncompressed BMP reader for ShowLogo.</summary>
    internal static class BmpReader {
        public static bool TryRead24bppBgr(string path, out byte[] pixels, out int width, out int height) {
            pixels = Array.Empty<byte>();
            width = height = 0;
            if (!File.Exists(path)) return false;
            using var f = File.OpenRead(path);
            Span<byte> header = stackalloc byte[54];
            if (f.Read(header) != 54) return false;
            if (header[0] != (byte)'B' || header[1] != (byte)'M') return false;
            uint dataOffset = BitConverter.ToUInt32(header[10..14]);
            int w = BitConverter.ToInt32(header[18..22]);
            int h = BitConverter.ToInt32(header[22..26]);
            ushort bpp = BitConverter.ToUInt16(header[28..30]);
            uint compression = BitConverter.ToUInt32(header[30..34]);
            if (bpp != 24 || compression != 0 || w <= 0) return false;

            bool flipY = h > 0;
            int absHeight = flipY ? h : -h;
            int rowBytes = w * 3;
            int rowPad = (4 - (rowBytes & 3)) & 3;

            f.Seek(dataOffset, SeekOrigin.Begin);
            pixels = new byte[rowBytes * absHeight];
            Span<byte> pad = stackalloc byte[4];
            for (int r = 0; r < absHeight; r++) {
                int destRow = flipY ? absHeight - 1 - r : r;
                if (f.Read(pixels, destRow * rowBytes, rowBytes) != rowBytes) return false;
                if (rowPad > 0) f.Read(pad.Slice(0, rowPad));
            }
            width = w;
            height = absHeight;
            return true;
        }
    }
}
