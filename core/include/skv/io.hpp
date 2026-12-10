// SKVision core: image file I/O (PNG, BMP, JPEG, TGA in; PNG, BMP out).
#pragma once
#include <string>
#include <vector>

#include "skv/image.hpp"

namespace skv {

// Loads any supported file and converts it to 8-bit grey (ITU-R BT.601 weights).
ImageU8 readImage(const std::string& path);
ImageU8 decodeImage(const std::vector<uint8_t>& bytes);
void writeImage(const std::string& path, const ImageU8& img);  // .png or .bmp
std::vector<uint8_t> encodePng(const ImageU8& img);

}  // namespace skv
