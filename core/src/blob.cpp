#include "skv/blob.hpp"

#include <algorithm>
#include <numeric>

#include "skv/filters.hpp"

namespace skv {

std::vector<Blob> connectedComponents(const ImageU8& bin, Image<int32_t>* labelsOut) {
  const int w = bin.width(), h = bin.height();
  Image<int32_t> lab(w, h, 0);
  std::vector<int32_t> parent{0};
  auto find = [&](int32_t x) {
    while (parent[x] != x) { parent[x] = parent[parent[x]]; x = parent[x]; }
    return x;
  };
  auto unite = [&](int32_t a, int32_t b) {
    a = find(a); b = find(b);
    if (a != b) parent[std::max(a, b)] = std::min(a, b);
  };
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      if (!bin.at(x, y)) continue;
      int32_t n[4] = {x > 0 ? lab.at(x - 1, y) : 0, (x > 0 && y > 0) ? lab.at(x - 1, y - 1) : 0,
                      y > 0 ? lab.at(x, y - 1) : 0, (y > 0 && x < w - 1) ? lab.at(x + 1, y - 1) : 0};
      int32_t m = 0;
      for (int32_t v : n) if (v && (!m || v < m)) m = v;
      if (!m) { m = int32_t(parent.size()); parent.push_back(m); }
      lab.at(x, y) = m;
      for (int32_t v : n) if (v) unite(v, m);
    }
  std::vector<int32_t> remap(parent.size(), 0);
  int32_t next = 0;
  for (size_t i = 1; i < parent.size(); ++i) {
    int32_t r = find(int32_t(i));
    if (!remap[r]) remap[r] = ++next;
    remap[i] = remap[r];
  }
  struct Acc { double n = 0, sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0, per = 0; int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1; bool border = false; };
  std::vector<Acc> acc(next + 1);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      int32_t& l = lab.at(x, y);
      if (!l) continue;
      l = remap[l];
      Acc& a = acc[l];
      a.n++; a.sx += x; a.sy += y; a.sxx += double(x) * x; a.syy += double(y) * y; a.sxy += double(x) * y;
      a.x0 = std::min(a.x0, x); a.x1 = std::max(a.x1, x); a.y0 = std::min(a.y0, y); a.y1 = std::max(a.y1, y);
      if (x == 0 || y == 0 || x == w - 1 || y == h - 1) a.border = true;
    }
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      int32_t l = lab.at(x, y);
      if (!l) continue;
      bool edge = x == 0 || y == 0 || x == w - 1 || y == h - 1 || lab.at(x - 1, y) != l || lab.at(x + 1, y) != l ||
                  lab.at(x, y - 1) != l || lab.at(x, y + 1) != l;
      if (edge) acc[l].per++;
    }
  std::vector<Blob> out;
  for (int32_t l = 1; l <= next; ++l) {
    const Acc& a = acc[l];
    Blob b;
    b.label = l;
    b.area = a.n;
    b.centroid = {a.sx / a.n, a.sy / a.n};
    b.bx = a.x0; b.by = a.y0; b.bw = a.x1 - a.x0 + 1; b.bh = a.y1 - a.y0 + 1;
    b.perimeter = a.per;
    b.circularity = a.per > 0 ? std::min(1.0, 4 * kPi * a.n / (a.per * a.per)) : 0;
    double mxx = a.sxx / a.n - b.centroid.x * b.centroid.x + 1.0 / 12;
    double myy = a.syy / a.n - b.centroid.y * b.centroid.y + 1.0 / 12;
    double mxy = a.sxy / a.n - b.centroid.x * b.centroid.y;
    double tr = mxx + myy, dd = std::sqrt(std::max(0.0, (mxx - myy) * (mxx - myy) / 4 + mxy * mxy));
    double l1 = tr / 2 + dd, l2 = std::max(1e-12, tr / 2 - dd);
    b.angle = 0.5 * std::atan2(2 * mxy, mxx - myy);
    b.majorAxis = 4 * std::sqrt(l1);
    b.minorAxis = 4 * std::sqrt(l2);
    b.elongation = b.majorAxis / std::max(1e-9, b.minorAxis);
    b.touchesBorder = a.border;
    out.push_back(b);
  }
  if (labelsOut) *labelsOut = lab;
  return out;
}

BlobResult findBlobs(const ImageU8& img, const BlobParams& p) {
  BlobResult r;
  r.threshold = p.threshold >= 0 ? p.threshold : otsuThreshold(img);
  ImageU8 bin = p.darkObjects ? threshold(img, 0, r.threshold) : threshold(img, r.threshold + 1, 255);
  auto all = connectedComponents(bin, &r.labels);
  for (auto& b : all) {
    if (b.area < p.minArea || b.area > p.maxArea) continue;
    if (p.excludeBorder && b.touchesBorder) continue;
    r.blobs.push_back(b);
  }
  switch (p.sortBy) {
    case BlobParams::SortBy::Area: std::sort(r.blobs.begin(), r.blobs.end(), [](auto& a, auto& b) { return a.area > b.area; }); break;
    case BlobParams::SortBy::X: std::sort(r.blobs.begin(), r.blobs.end(), [](auto& a, auto& b) { return a.centroid.x < b.centroid.x; }); break;
    case BlobParams::SortBy::Y: std::sort(r.blobs.begin(), r.blobs.end(), [](auto& a, auto& b) { return a.centroid.y < b.centroid.y; }); break;
  }
  return r;
}

}  // namespace skv
