// C API over stb_image (JPG/PNG/BMP/GIF/TGA decode; JPEG goes through the
// firmware's libjpeg-turbo when it has one, see Jpeg.h) and stb_truetype
// (TTF parse + glyph rasterization). Exposed to the .NET / Python / C++
// wrappers as endpoint_image_* and endpoint_font_* so customers hand us raw
// file bytes and never see "convert to RGB565 first" — the library handles
// decoding + format conversion internally.
//
// Memory ownership:
//   - endpoint_image_decode   returns a malloc'd RGB888 buffer; free with
//                             endpoint_image_free.
//   - endpoint_font_rasterize returns a malloc'd 8-bit alpha bitmap; free
//                             with endpoint_image_free (same free()).
//   - endpoint_font_init      copies the TTF bytes into a heap-owned
//                             FontHandle; the caller's buffer can be
//                             released as soon as init returns.

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "CApi.h"
#include "Errors.h"
#include "Jpeg.h"

extern "C" {
#include "stb/stb_image.h"
#include "stb/stb_truetype.h"
}

using namespace GHIElectronics::Endpoint::Internal;

namespace {

struct FontHandle {
    std::vector<unsigned char> bytes;  // owns the TTF data (stbtt holds a raw pointer)
    stbtt_fontinfo info;
};

}  // namespace

// ----------------------------------------------------------------- image

ENDPOINT_API int endpoint_image_decode(const uint8_t* data, int length,
                                       uint8_t** pixels, int* width, int* height) {
    return Call([&] {
        if (data == nullptr || length <= 0) {
            throw EndpointError(ErrorKind::Argument, "image bytes are empty");
        }
        int w = 0, h = 0, channels = 0;
        if (length > 2 && data[0] == 0xFF && data[1] == 0xD8) {
            if (uint8_t* turbo = Jpeg::Decode(data, length, w, h)) {
                *pixels = turbo;
                *width = w;
                *height = h;
                return;
            }
        }
        unsigned char* result = stbi_load_from_memory(data, length, &w, &h, &channels, 3);
        if (result == nullptr) {
            const char* why = stbi_failure_reason();
            throw EndpointError(ErrorKind::IO, why != nullptr ? why : "image decode failed");
        }
        *pixels = result;
        *width  = w;
        *height = h;
    });
}

ENDPOINT_API void endpoint_image_free(uint8_t* pixels) {
    if (pixels != nullptr) stbi_image_free(pixels);
}

// RGB888 -> RGB565 little-endian, into a buffer the caller owns.
//
// The loop itself is trivial, but it runs once per pixel: a 1024x600 wallpaper
// is 614,400 iterations. Interpreted that is about eleven seconds on the
// board, so Python (and any other wrapper without a JIT) calls in here
// instead and gets the same wallpaper in milliseconds.
ENDPOINT_API int endpoint_image_rgb888_to_rgb565(const uint8_t* source, int pixelCount,
                                                 uint8_t* destination) {
    return Call([&] {
        if (source == nullptr || destination == nullptr || pixelCount <= 0) {
            throw EndpointError(ErrorKind::Argument,
                                "rgb888 to rgb565 needs a source, a destination and a pixel count");
        }
        for (int i = 0; i < pixelCount; i++) {
            const uint32_t r = source[i * 3 + 0];
            const uint32_t g = source[i * 3 + 1];
            const uint32_t b = source[i * 3 + 2];
            const uint16_t px = static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
            destination[i * 2 + 0] = static_cast<uint8_t>(px & 0xFF);
            destination[i * 2 + 1] = static_cast<uint8_t>(px >> 8);
        }
    });
}

// Pixels from a source format to a display's bits per pixel (16, 24 or 32),
// into a buffer the caller owns. sourceFormat is System.Drawing.Imaging's
// PixelFormat value: Format16bppRgb565, Format24bppRgb (B, G, R),
// Format32bppRgb or Format32bppArgb (B, G, R, A). The targets are RGB565
// little-endian, B G R, and B G R X.
//
// Here for the same reason as the conversion above: a 1920x1080 HDMI frame
// is two million pixels, many seconds in interpreted Python.
ENDPOINT_API int endpoint_pixels_convert(const uint8_t* source, int sourceFormat, uint8_t* target,
                                         int targetBpp, int pixelCount) {
    return Call([&] {
        if (source == nullptr || target == nullptr || pixelCount <= 0) {
            throw EndpointError(ErrorKind::Argument, "Converting pixels needs a source, a target and a pixel count");
        }
        constexpr int Rgb565 = 0x21006, Rgb24 = 0x21808, Rgb32 = 0x22009, Argb32 = 0x26200A;
        int sourceBytes;
        switch (sourceFormat) {
            case Rgb565: sourceBytes = 2; break;
            case Rgb24: sourceBytes = 3; break;
            case Rgb32:
            case Argb32: sourceBytes = 4; break;
            default: throw EndpointError(ErrorKind::NotSupported, "Unsupported source pixel format");
        }
        if (targetBpp != 16 && targetBpp != 24 && targetBpp != 32) {
            throw EndpointError(ErrorKind::NotSupported, "The display must have 16, 24 or 32 bits per pixel");
        }
        const int targetBytes = targetBpp / 8;
        if (sourceBytes == targetBytes && (sourceBytes != 4 || targetBpp == 32)) {
            std::memcpy(target, source, static_cast<size_t>(pixelCount) * sourceBytes);
            return;
        }
        for (int i = 0; i < pixelCount; i++) {
            const uint8_t* s = source + static_cast<size_t>(i) * sourceBytes;
            uint8_t* t = target + static_cast<size_t>(i) * targetBytes;
            uint32_t r, g, b;
            if (sourceBytes == 2) {
                const uint32_t lo = s[0], hi = s[1];
                const uint32_t r5 = hi >> 3, g6 = ((hi & 0x07) << 3) | (lo >> 5), b5 = lo & 0x1F;
                r = (r5 << 3) | (r5 >> 2);
                g = (g6 << 2) | (g6 >> 4);
                b = (b5 << 3) | (b5 >> 2);
            } else {
                b = s[0];
                g = s[1];
                r = s[2];
            }
            if (targetBpp == 16) {
                const uint16_t px = static_cast<uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
                t[0] = static_cast<uint8_t>(px & 0xFF);
                t[1] = static_cast<uint8_t>(px >> 8);
            } else {
                t[0] = static_cast<uint8_t>(b);
                t[1] = static_cast<uint8_t>(g);
                t[2] = static_cast<uint8_t>(r);
                if (targetBpp == 32) {
                    t[3] = 0;
                }
            }
        }
    });
}

// ----------------------------------------------------------------- font

ENDPOINT_API int endpoint_font_init(const uint8_t* ttfData, int length, void** out_handle) {
    return Call([&] {
        if (ttfData == nullptr || length <= 0) {
            throw EndpointError(ErrorKind::Argument, "font bytes are empty");
        }
        auto* font = new FontHandle;
        font->bytes.assign(ttfData, ttfData + length);
        if (!stbtt_InitFont(&font->info, font->bytes.data(),
                            stbtt_GetFontOffsetForIndex(font->bytes.data(), 0))) {
            delete font;
            throw EndpointError(ErrorKind::Argument, "not a valid TTF / OTF font");
        }
        *out_handle = font;
    });
}

ENDPOINT_API void endpoint_font_free(void* handle) {
    delete static_cast<FontHandle*>(handle);
}

// Ascent, descent, lineGap at a given pixel height — the layout hints the
// caller needs to position a text baseline.
ENDPOINT_API int endpoint_font_metrics(void* handle, int sizePx,
                                       int* ascent, int* descent, int* lineGap) {
    return Call([&] {
        auto* font = static_cast<FontHandle*>(handle);
        float scale = stbtt_ScaleForPixelHeight(&font->info, (float)sizePx);
        int a = 0, d = 0, g = 0;
        stbtt_GetFontVMetrics(&font->info, &a, &d, &g);
        *ascent  = (int)(a * scale);
        *descent = (int)(d * scale);
        *lineGap = (int)(g * scale);
    });
}

// Rasterizes one Unicode codepoint at the given pixel size. Returns a
// malloc'd 8-bit alpha bitmap through *bitmap (free via endpoint_image_free),
// plus the glyph's size, its offset from the pen position (xoff, yoff — yoff
// is negative for the part above the baseline), and the advance width to
// move the pen for the next glyph. A zero-size glyph (space, control char)
// returns *bitmap = NULL and width = height = 0 but still fills in advance.
ENDPOINT_API int endpoint_font_rasterize(void* handle, int codepoint, int sizePx,
                                         uint8_t** bitmap, int* width, int* height,
                                         int* xoff, int* yoff, int* advance) {
    return Call([&] {
        auto* font = static_cast<FontHandle*>(handle);
        float scale = stbtt_ScaleForPixelHeight(&font->info, (float)sizePx);

        int w = 0, h = 0, xo = 0, yo = 0;
        unsigned char* bmp = stbtt_GetCodepointBitmap(&font->info, 0, scale, codepoint,
                                                      &w, &h, &xo, &yo);
        *bitmap = bmp;
        *width  = w;
        *height = h;
        *xoff   = xo;
        *yoff   = yo;

        int adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(&font->info, codepoint, &adv, &lsb);
        *advance = (int)(adv * scale);
    });
}
