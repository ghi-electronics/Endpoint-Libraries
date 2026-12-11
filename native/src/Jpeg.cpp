#include "Jpeg.h"

#include <dlfcn.h>

#include <cstdlib>

extern "C" {
#include "../third-party/stb/stb_image_write.h"
}

namespace GHIElectronics::Endpoint::Internal::Jpeg {

namespace {

// The firmware's libjpeg-turbo, through its TurboJPEG 2 API (which
// libjpeg-turbo 3 still has). It is dlopen'd, so a firmware without it falls
// back to stb, for decoding and encoding each on its own.
class Turbo {
public:
    static Turbo& Get() {
        static Turbo instance;
        return instance;
    }

    bool CanDecode() const { return decompress_ != nullptr; }
    bool CanEncode() const { return compress_ != nullptr; }

    uint8_t* Decode(const uint8_t* data, int length, int& width, int& height) {
        void* handle = DecodeHandle();
        if (handle == nullptr) {
            return nullptr;
        }
        int subsampling = 0, colorspace = 0;
        if (header_(handle, data, static_cast<unsigned long>(length), &width, &height, &subsampling, &colorspace) != 0 ||
            width <= 0 || height <= 0) {
            return nullptr;
        }
        auto* pixels = static_cast<uint8_t*>(std::malloc(static_cast<size_t>(width) * height * 3));
        if (pixels == nullptr) {
            return nullptr;
        }
        if (decompress_(handle, data, static_cast<unsigned long>(length), pixels, width, 0, height, PixelRgb, 0) != 0) {
            std::free(pixels);
            return nullptr;
        }
        return pixels;
    }

    // RGB888 rows (pitch bytes apart); false when libjpeg-turbo cannot
    bool EncodeRgb(const uint8_t* rgb, int width, int pitch, int height, int quality, std::vector<uint8_t>& jpeg) {
        void* handle = EncodeHandle();
        if (handle == nullptr) {
            return false;
        }
        unsigned char* out = nullptr;
        unsigned long size = 0;
        // As stb: the colour at half resolution up to quality 90, full above
        int subsampling = quality <= 90 ? Sampling420 : Sampling444;
        if (compress_(handle, rgb, width, pitch, height, PixelRgb, &out, &size, subsampling, quality, 0) != 0) {
            if (out != nullptr) {
                free_(out);
            }
            return false;
        }
        jpeg.assign(out, out + size);
        free_(out);
        return true;
    }

    // 4:2:2 planes: Y (width x height), U and V (width / 2 x height)
    bool EncodeYuv422(const uint8_t* planes[3], int width, int height, int quality, std::vector<uint8_t>& jpeg) {
        void* handle = EncodeHandle();
        if (handle == nullptr || compressYuv_ == nullptr) {
            return false;
        }
        unsigned char* out = nullptr;
        unsigned long size = 0;
        int strides[3] = {width, width / 2, width / 2};
        if (compressYuv_(handle, planes, width, strides, height, Sampling422, &out, &size, quality, 0) != 0) {
            if (out != nullptr) {
                free_(out);
            }
            return false;
        }
        jpeg.assign(out, out + size);
        free_(out);
        return true;
    }

private:
    static constexpr int PixelRgb = 0;                                       // TJPF_RGB
    static constexpr int Sampling444 = 0, Sampling422 = 1, Sampling420 = 2;  // TJSAMP_*

    // A handle per thread (a handle is not for two threads at once)
    struct Handle {
        void* value = nullptr;
        ~Handle() {
            if (value != nullptr && Turbo::Get().destroy_ != nullptr) {
                Turbo::Get().destroy_(value);
            }
        }
    };

    void* DecodeHandle() {
        if (decompress_ == nullptr) {
            return nullptr;
        }
        thread_local Handle handle;
        if (handle.value == nullptr) {
            handle.value = initDecompress_();
        }
        return handle.value;
    }

    void* EncodeHandle() {
        if (compress_ == nullptr) {
            return nullptr;
        }
        thread_local Handle handle;
        if (handle.value == nullptr) {
            handle.value = initCompress_();
        }
        return handle.value;
    }

    Turbo() {
        void* library = dlopen("libturbojpeg.so.0", RTLD_NOW | RTLD_LOCAL);
        if (library == nullptr) {
            return;
        }
        destroy_ = reinterpret_cast<decltype(destroy_)>(dlsym(library, "tjDestroy"));
        free_ = reinterpret_cast<decltype(free_)>(dlsym(library, "tjFree"));
        if (destroy_ == nullptr) {
            return;
        }
        initDecompress_ = reinterpret_cast<decltype(initDecompress_)>(dlsym(library, "tjInitDecompress"));
        header_ = reinterpret_cast<decltype(header_)>(dlsym(library, "tjDecompressHeader3"));
        auto decompress = reinterpret_cast<decltype(decompress_)>(dlsym(library, "tjDecompress2"));
        if (initDecompress_ != nullptr && header_ != nullptr) {
            decompress_ = decompress;  // only when all of decoding is there
        }
        initCompress_ = reinterpret_cast<decltype(initCompress_)>(dlsym(library, "tjInitCompress"));
        compressYuv_ = reinterpret_cast<decltype(compressYuv_)>(dlsym(library, "tjCompressFromYUVPlanes"));
        auto compress = reinterpret_cast<decltype(compress_)>(dlsym(library, "tjCompress2"));
        if (initCompress_ != nullptr && free_ != nullptr) {
            compress_ = compress;  // only when all of encoding is there
        }
    }

    int (*destroy_)(void*) = nullptr;
    void (*free_)(unsigned char*) = nullptr;
    void* (*initDecompress_)() = nullptr;
    int (*header_)(void*, const unsigned char*, unsigned long, int*, int*, int*, int*) = nullptr;
    int (*decompress_)(void*, const unsigned char*, unsigned long, unsigned char*, int, int, int, int, int) = nullptr;
    void* (*initCompress_)() = nullptr;
    int (*compress_)(void*, const unsigned char*, int, int, int, int, unsigned char**, unsigned long*, int, int,
                     int) = nullptr;
    int (*compressYuv_)(void*, const unsigned char**, int, const int*, int, int, unsigned char**, unsigned long*, int,
                        int) = nullptr;
};

uint8_t Clamp(int v) { return static_cast<uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v); }

// RGB888 to JPEG: libjpeg-turbo, else stb
std::vector<uint8_t> Encode(const std::vector<uint8_t>& rgb, int width, int height, int quality) {
    std::vector<uint8_t> jpeg;
    if (Turbo::Get().EncodeRgb(rgb.data(), width, width * 3, height, quality, jpeg)) {
        return jpeg;
    }
    stbi_write_jpg_to_func([](void* context, void* bytes, int size) {
        auto out = static_cast<std::vector<uint8_t>*>(context);
        out->insert(out->end(), static_cast<uint8_t*>(bytes), static_cast<uint8_t*>(bytes) + size);
    }, &jpeg, width, height, 3, rgb.data(), quality);
    return jpeg;
}

// 4:2:2 YUV, two pixels in 4 bytes; y0, y1, u, v: the byte positions
std::vector<uint8_t> FromYuv422(const uint8_t* data, int width, int height, int stride, int quality,
                                int y0, int y1, int u, int v) {
    if (stride <= 0) {
        stride = width * 2;
    }

    // libjpeg-turbo takes the YUV in planes: no conversion to RGB. Cameras send
    // video-range YUV (Y 16 to 235, U and V 16 to 240) and JPEG holds full-range
    // YUV (0 to 255), so each byte is rescaled through a table on the way.
    if (Turbo::Get().CanEncode() && width % 2 == 0) {
        static const struct Range {
            uint8_t y[256], c[256];
            Range() {
                for (int i = 0; i < 256; i++) {
                    y[i] = Clamp(((i - 16) * 255 + 109) / 219);
                    c[i] = Clamp(((i - 128) * 255 + (i >= 128 ? 112 : -112)) / 224 + 128);
                }
            }
        } range;
        std::vector<uint8_t> planeY(static_cast<size_t>(width) * height);
        std::vector<uint8_t> planeU(static_cast<size_t>(width / 2) * height), planeV(planeU.size());
        for (int row = 0; row < height; row++) {
            const uint8_t* p = data + static_cast<size_t>(row) * stride;
            uint8_t* ys = &planeY[static_cast<size_t>(row) * width];
            uint8_t* us = &planeU[static_cast<size_t>(row) * (width / 2)];
            uint8_t* vs = &planeV[static_cast<size_t>(row) * (width / 2)];
            for (int pair = 0; pair < width / 2; pair++, p += 4) {
                ys[pair * 2] = range.y[p[y0]];
                ys[pair * 2 + 1] = range.y[p[y1]];
                us[pair] = range.c[p[u]];
                vs[pair] = range.c[p[v]];
            }
        }
        const uint8_t* planes[3] = {planeY.data(), planeU.data(), planeV.data()};
        std::vector<uint8_t> jpeg;
        if (Turbo::Get().EncodeYuv422(planes, width, height, quality, jpeg)) {
            return jpeg;
        }
    }

    std::vector<uint8_t> rgb(static_cast<size_t>(width) * height * 3);
    for (int row = 0; row < height; row++) {
        const uint8_t* line = data + static_cast<size_t>(row) * stride;
        uint8_t* out = &rgb[static_cast<size_t>(row) * width * 3];
        for (int pair = 0; pair < width / 2; pair++) {
            const uint8_t* p = line + pair * 4;
            int d = p[u] - 128, e = p[v] - 128;
            for (int k = 0; k < 2; k++) {
                int c = 298 * (p[k == 0 ? y0 : y1] - 16);
                out[0] = Clamp((c + 409 * e + 128) >> 8);
                out[1] = Clamp((c - 100 * d - 208 * e + 128) >> 8);
                out[2] = Clamp((c + 516 * d + 128) >> 8);
                out += 3;
            }
        }
    }
    return Encode(rgb, width, height, quality);
}

}  // namespace

uint8_t* Decode(const uint8_t* data, int length, int& width, int& height) {
    if (data == nullptr || length < 3 || data[0] != 0xFF || data[1] != 0xD8 || !Turbo::Get().CanDecode()) {
        return nullptr;
    }
    return Turbo::Get().Decode(data, length, width, height);
}

std::vector<uint8_t> FromYuyv(const uint8_t* data, int width, int height, int stride, int quality) {
    return FromYuv422(data, width, height, stride, quality, 0, 2, 1, 3);
}

std::vector<uint8_t> FromUyvy(const uint8_t* data, int width, int height, int stride, int quality) {
    return FromYuv422(data, width, height, stride, quality, 1, 3, 0, 2);
}

std::vector<uint8_t> FromRgb565(const uint8_t* data, int width, int height, int stride, int quality) {
    if (stride <= 0) {
        stride = width * 2;
    }
    std::vector<uint8_t> rgb(static_cast<size_t>(width) * height * 3);
    for (int row = 0; row < height; row++) {
        const uint8_t* line = data + static_cast<size_t>(row) * stride;
        uint8_t* out = &rgb[static_cast<size_t>(row) * width * 3];
        for (int x = 0; x < width; x++) {
            unsigned pixel = line[x * 2] | (line[x * 2 + 1] << 8);
            unsigned r = (pixel >> 11) & 0x1f, g = (pixel >> 5) & 0x3f, b = pixel & 0x1f;
            out[0] = static_cast<uint8_t>((r << 3) | (r >> 2));
            out[1] = static_cast<uint8_t>((g << 2) | (g >> 4));
            out[2] = static_cast<uint8_t>((b << 3) | (b >> 2));
            out += 3;
        }
    }
    return Encode(rgb, width, height, quality);
}

}  // namespace GHIElectronics::Endpoint::Internal::Jpeg
