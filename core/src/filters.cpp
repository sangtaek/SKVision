#include "skv/filters.hpp"

#include <array>
#include <numeric>

namespace skv {

static std::vector<float> gaussKernel(double sigma) {
  int r = std::max(1, static_cast<int>(std::ceil(3.0 * sigma)));
  std::vector<float> k(2 * r + 1);
  double sum = 0;
  for (int i = -r; i <= r; ++i) sum += k[i + r] = static_cast<float>(std::exp(-0.5 * i * i / (sigma * sigma)));
  for (auto& v : k) v = static_cast<float>(v / sum);
  return k;
}

ImageF gaussianBlur(const ImageF& src, double sigma) {
  if (sigma <= 0 || src.empty()) return src.clone();
  auto k = gaussKernel(sigma);
  int r = static_cast<int>(k.size() / 2), w = src.width(), h = src.height();
  ImageF tmp(w, h), out(w, h);
  for (int y = 0; y < h; ++y) {
    const float* s = src.row(y);
    float* d = tmp.row(y);
    for (int x = 0; x < w; ++x) {
      float acc = 0;
      for (int i = -r; i <= r; ++i) acc += k[i + r] * s[std::clamp(x + i, 0, w - 1)];
      d[x] = acc;
    }
  }
  for (int y = 0; y < h; ++y) {
    float* d = out.row(y);
    for (int x = 0; x < w; ++x) d[x] = 0;
    for (int i = -r; i <= r; ++i) {
      const float* s = tmp.row(std::clamp(y + i, 0, h - 1));
      float kv = k[i + r];
      for (int x = 0; x < w; ++x) d[x] += kv * s[x];
    }
  }
  return out;
}

ImageU8 gaussianBlur(const ImageU8& src, double sigma) { return toU8(gaussianBlur(toFloat(src), sigma)); }

ImageF pyrDown(const ImageF& src) {
  ImageF b = gaussianBlur(src, 1.0);
  int w = std::max(1, src.width() / 2), h = std::max(1, src.height() / 2);
  ImageF out(w, h);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      int x0 = 2 * x, y0 = 2 * y, x1 = std::min(x0 + 1, src.width() - 1), y1 = std::min(y0 + 1, src.height() - 1);
      out.at(x, y) = 0.25f * (b.at(x0, y0) + b.at(x1, y0) + b.at(x0, y1) + b.at(x1, y1));
    }
  return out;
}

void sobel(const ImageF& src, ImageF& gx, ImageF& gy) {
  int w = src.width(), h = src.height();
  gx = ImageF(w, h);
  gy = ImageF(w, h);
  for (int y = 0; y < h; ++y) {
    const float* rm = src.row(std::max(y - 1, 0));
    const float* r0 = src.row(y);
    const float* rp = src.row(std::min(y + 1, h - 1));
    float* dx = gx.row(y);
    float* dy = gy.row(y);
    for (int x = 0; x < w; ++x) {
      int xm = std::max(x - 1, 0), xp = std::min(x + 1, w - 1);
      dx[x] = ((rm[xp] - rm[xm]) + 2 * (r0[xp] - r0[xm]) + (rp[xp] - rp[xm])) * 0.125f;
      dy[x] = ((rp[xm] - rm[xm]) + 2 * (rp[x] - rm[x]) + (rp[xp] - rm[xp])) * 0.125f;
    }
  }
}

ImageU8 threshold(const ImageU8& src, int lo, int hi) {
  ImageU8 out(src.width(), src.height());
  for (size_t i = 0; i < src.size(); ++i) out.data()[i] = (src.data()[i] >= lo && src.data()[i] <= hi) ? 255 : 0;
  return out;
}

int otsuThreshold(const ImageU8& src) {
  std::array<double, 256> hist{};
  for (size_t i = 0; i < src.size(); ++i) hist[src.data()[i]]++;
  double total = static_cast<double>(src.size()), sumAll = 0;
  for (int i = 0; i < 256; ++i) sumAll += i * hist[i];
  double wB = 0, sumB = 0, best = -1;
  int thr = 128;
  for (int t = 0; t < 256; ++t) {
    wB += hist[t];
    if (wB == 0) continue;
    double wF = total - wB;
    if (wF == 0) break;
    sumB += t * hist[t];
    double mB = sumB / wB, mF = (sumAll - sumB) / wF;
    double between = wB * wF * (mB - mF) * (mB - mF);
    if (between > best) { best = between; thr = t; }
  }
  return thr;
}

static ImageU8 morph(const ImageU8& src, int r, bool dil) {
  int w = src.width(), h = src.height();
  ImageU8 tmp(w, h), out(w, h);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      uint8_t v = dil ? 0 : 255;
      for (int i = -r; i <= r; ++i) {
        uint8_t s = src.at(std::clamp(x + i, 0, w - 1), y);
        v = dil ? std::max(v, s) : std::min(v, s);
      }
      tmp.at(x, y) = v;
    }
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      uint8_t v = dil ? 0 : 255;
      for (int i = -r; i <= r; ++i) {
        uint8_t s = tmp.at(x, std::clamp(y + i, 0, h - 1));
        v = dil ? std::max(v, s) : std::min(v, s);
      }
      out.at(x, y) = v;
    }
  return out;
}

ImageU8 dilate(const ImageU8& src, int r) { return morph(src, r, true); }
ImageU8 erode(const ImageU8& src, int r) { return morph(src, r, false); }

}  // namespace skv
