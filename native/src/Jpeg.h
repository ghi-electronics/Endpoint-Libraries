#pragma once

// JPEG for the whole library: decoding (Drawing's images) and encoding (the
// webcam's and the DCMI's pictures). Both use the firmware's libjpeg-turbo
// (ARM NEON, several times faster) when it is there, and stb otherwise.
// stride: bytes from one line to the next (0: width x bytes per pixel).

#include <cstdint>
#include <vector>

namespace GHIElectronics::Endpoint::Internal::Jpeg {

// A JPEG decoded by libjpeg-turbo into RGB888 (a malloc'd buffer the caller
// frees with free()), or nullptr when libjpeg-turbo is missing or does not
// take this JPEG: then the caller decodes it another way.
uint8_t* Decode(const uint8_t* data, int length, int& width, int& height);

// YUYV: two pixels in 4 bytes, Y0 U Y1 V
std::vector<uint8_t> FromYuyv(const uint8_t* data, int width, int height, int stride, int quality);
// UYVY: two pixels in 4 bytes, U Y0 V Y1
std::vector<uint8_t> FromUyvy(const uint8_t* data, int width, int height, int stride, int quality);
// RGB565, little endian (as the DCMI and the display store it)
std::vector<uint8_t> FromRgb565(const uint8_t* data, int width, int height, int stride, int quality);

}  // namespace GHIElectronics::Endpoint::Internal::Jpeg
