// SKVision core: image container.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <vector>

namespace skv {

// A dense single-channel image with shared, reference-counted storage.
// Copies are shallow (like cv::Mat / HALCON HImage); call clone() for a deep copy.
template <typename T>
class Image {
 public:
  using value_type = T;
  Image() = default;
  Image(int width, int height, T fill = T{}) : w_(width), h_(height) {
    if (width < 0 || height < 0) throw std::invalid_argument("negative image size");
    buf_ = std::make_shared<std::vector<T>>(static_cast<size_t>(width) * height, fill);
  }

  int width() const { return w_; }
  int height() const { return h_; }
  bool empty() const { return w_ == 0 || h_ == 0 || !buf_; }
  size_t size() const { return static_cast<size_t>(w_) * h_; }

  T* data() { return buf_ ? buf_->data() : nullptr; }
  const T* data() const { return buf_ ? buf_->data() : nullptr; }
  T* row(int y) { return data() + static_cast<size_t>(y) * w_; }
  const T* row(int y) const { return data() + static_cast<size_t>(y) * w_; }
  T& at(int x, int y) { return row(y)[x]; }
  const T& at(int x, int y) const { return row(y)[x]; }
  bool inside(int x, int y) const { return x >= 0 && y >= 0 && x < w_ && y < h_; }

  Image clone() const {
    Image out;
    out.w_ = w_;
    out.h_ = h_;
    if (buf_) out.buf_ = std::make_shared<std::vector<T>>(*buf_);
    return out;
  }

 private:
  int w_ = 0, h_ = 0;
  std::shared_ptr<std::vector<T>> buf_;
};

using ImageU8 = Image<uint8_t>;
using ImageF = Image<float>;

// Bilinear interpolation; returns `outside` when (x,y) is outside the valid area.
template <typename T>
inline float sampleBilinear(const Image<T>& img, double x, double y, float outside = 0.f) {
  if (x < 0 || y < 0 || x > img.width() - 1 || y > img.height() - 1) return outside;
  int x0 = static_cast<int>(x), y0 = static_cast<int>(y);
  int x1 = std::min(x0 + 1, img.width() - 1), y1 = std::min(y0 + 1, img.height() - 1);
  float fx = static_cast<float>(x - x0), fy = static_cast<float>(y - y0);
  float a = img.at(x0, y0), b = img.at(x1, y0), c = img.at(x0, y1), d = img.at(x1, y1);
  return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy;
}

inline ImageF toFloat(const ImageU8& src) {
  ImageF out(src.width(), src.height());
  const uint8_t* s = src.data();
  float* d = out.data();
  for (size_t i = 0; i < src.size(); ++i) d[i] = s[i];
  return out;
}

inline ImageU8 toU8(const ImageF& src) {
  ImageU8 out(src.width(), src.height());
  const float* s = src.data();
  uint8_t* d = out.data();
  for (size_t i = 0; i < src.size(); ++i) d[i] = static_cast<uint8_t>(std::clamp(std::lround(s[i]), 0L, 255L));
  return out;
}

}  // namespace skv
