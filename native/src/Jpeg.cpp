#include "Jpeg.h"

extern "C" {
#include "../third-party/stb/stb_image_write.h"
}

namespace GHIElectronics::Endpoint::Internal::Jpeg {

namespace {

uint8_t Clamp(int v) { return static_cast<uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v); }

std::vector<uint8_t> Encode(const std::vector<uint8_t>& rgb, int width, int height, int quality) {
    std::vector<uint8_t> jpeg;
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
