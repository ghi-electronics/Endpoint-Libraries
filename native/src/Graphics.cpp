// C API over stb_image (JPG/PNG/BMP/GIF/TGA decode; JPEG goes through the
// firmware's libjpeg-turbo when it has one) and stb_truetype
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

#include <dlfcn.h>

#include <cstdint>
#include <cstdlib>
#include <vector>

#include "CApi.h"
#include "Errors.h"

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

// JPEG through the firmware's libjpeg-turbo (ARM NEON): about four times
// faster than stb_image, which matters for camera frames on a screen. It is
// dlopen'd, so a firmware without it (or a JPEG it rejects) falls back to
// stb_image. The TurboJPEG 2 API, which libjpeg-turbo 3 still has.
class TurboJpeg {
public:
    static TurboJpeg& Get() {
        static TurboJpeg instance;
        return instance;
    }

    // An RGB888 buffer from malloc (freed by endpoint_image_free), or nullptr
    uint8_t* Decode(const uint8_t* data, int length, int& width, int& height) {
        if (decompress_ == nullptr) {
            return nullptr;
        }
        thread_local struct Handle {
            void* value = nullptr;
            ~Handle() {
                if (value != nullptr && TurboJpeg::Get().destroy_ != nullptr) TurboJpeg::Get().destroy_(value);
            }
        } handle;
        if (handle.value == nullptr && (handle.value = init_()) == nullptr) {
            return nullptr;
        }
        int subsampling = 0, colorspace = 0;
        if (header_(handle.value, data, static_cast<unsigned long>(length), &width, &height, &subsampling,
                    &colorspace) != 0 ||
            width <= 0 || height <= 0) {
            return nullptr;
        }
        auto* pixels = static_cast<uint8_t*>(std::malloc(static_cast<size_t>(width) * height * 3));
        if (pixels == nullptr) {
            return nullptr;
        }
        constexpr int Rgb = 0;  // TJPF_RGB
        if (decompress_(handle.value, data, static_cast<unsigned long>(length), pixels, width, 0, height, Rgb, 0) != 0) {
            std::free(pixels);
            return nullptr;
        }
        return pixels;
    }

private:
    TurboJpeg() {
        void* library = dlopen("libturbojpeg.so.0", RTLD_NOW | RTLD_LOCAL);
        if (library == nullptr) {
            return;
        }
        init_ = reinterpret_cast<decltype(init_)>(dlsym(library, "tjInitDecompress"));
        header_ = reinterpret_cast<decltype(header_)>(dlsym(library, "tjDecompressHeader3"));
        destroy_ = reinterpret_cast<decltype(destroy_)>(dlsym(library, "tjDestroy"));
        auto decompress = reinterpret_cast<decltype(decompress_)>(dlsym(library, "tjDecompress2"));
        if (init_ != nullptr && header_ != nullptr && destroy_ != nullptr) {
            decompress_ = decompress;  // only when all four are there
        }
    }

    void* (*init_)() = nullptr;
    int (*header_)(void*, const unsigned char*, unsigned long, int*, int*, int*, int*) = nullptr;
    int (*decompress_)(void*, const unsigned char*, unsigned long, unsigned char*, int, int, int, int, int) = nullptr;
    int (*destroy_)(void*) = nullptr;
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
            if (uint8_t* turbo = TurboJpeg::Get().Decode(data, length, w, h)) {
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
