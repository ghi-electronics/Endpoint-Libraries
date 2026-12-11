#pragma once

// JPEG encoding of raw pictures (third-party/stb), for the webcam and the DCMI
// cameras. stride: bytes from one line to the next (0: width x bytes per pixel).

#include <cstdint>
#include <vector>

namespace GHIElectronics::Endpoint::Internal::Jpeg {

// YUYV: two pixels in 4 bytes, Y0 U Y1 V
std::vector<uint8_t> FromYuyv(const uint8_t* data, int width, int height, int stride, int quality);
// UYVY: two pixels in 4 bytes, U Y0 V Y1
std::vector<uint8_t> FromUyvy(const uint8_t* data, int width, int height, int stride, int quality);
// RGB565, little endian (as the DCMI and the display store it)
std::vector<uint8_t> FromRgb565(const uint8_t* data, int width, int height, int stride, int quality);

}  // namespace GHIElectronics::Endpoint::Internal::Jpeg
