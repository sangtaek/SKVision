#include "skv/io.hpp"

#include <stdexcept>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_GIF
#define STBI_NO_PSD
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_HDR
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

namespace skv {

static ImageU8 fromStb(unsigned char* px, int w, int h, const std::string& what) {
  if (!px) throw std::runtime_error("cannot decode image " + what + ": " + stbi_failure_reason());
  ImageU8 img(w, h);
  std::copy(px, px + static_cast<size_t>(w) * h, img.data());
  stbi_image_free(px);
  return img;
}

ImageU8 readImage(const std::string& path) {
  int w, h, n;
  unsigned char* px = stbi_load(path.c_str(), &w, &h, &n, 1);
  return fromStb(px, w, h, path);
}

ImageU8 decodeImage(const std::vector<uint8_t>& bytes) {
  int w, h, n;
  unsigned char* px = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &n, 1);
  return fromStb(px, w, h, "buffer");
}

void writeImage(const std::string& path, const ImageU8& img) {
  bool ok;
  if (path.size() > 4 && path.substr(path.size() - 4) == ".bmp")
    ok = stbi_write_bmp(path.c_str(), img.width(), img.height(), 1, img.data());
  else
    ok = stbi_write_png(path.c_str(), img.width(), img.height(), 1, img.data(), img.width());
  if (!ok) throw std::runtime_error("cannot write image " + path);
}

static void appendBytes(void* ctx, void* data, int size) {
  auto* v = static_cast<std::vector<uint8_t>*>(ctx);
  v->insert(v->end(), static_cast<uint8_t*>(data), static_cast<uint8_t*>(data) + size);
}

std::vector<uint8_t> encodePng(const ImageU8& img) {
  std::vector<uint8_t> out;
  stbi_write_png_compression_level = 3;
  stbi_write_png_to_func(appendBytes, &out, img.width(), img.height(), 1, img.data(), img.width());
  return out;
}

}  // namespace skv
