#include "skv/draw.hpp"

#include <algorithm>
#include <functional>
#include <random>

namespace skv {
namespace {

void fillGeneric(ImageF& img, double minx, double miny, double maxx, double maxy, float value, int ss,
                 const std::function<bool(double, double)>& inside) {
  int x0 = std::max(0, int(std::floor(minx)) - 1), x1 = std::min(img.width() - 1, int(std::ceil(maxx)) + 1);
  int y0 = std::max(0, int(std::floor(miny)) - 1), y1 = std::min(img.height() - 1, int(std::ceil(maxy)) + 1);
  const double inv = 1.0 / ss;
  for (int y = y0; y <= y1; ++y)
    for (int x = x0; x <= x1; ++x) {
      int hit = 0;
      for (int j = 0; j < ss; ++j)
        for (int i = 0; i < ss; ++i)
          if (inside(x - 0.5 + (i + 0.5) * inv, y - 0.5 + (j + 0.5) * inv)) ++hit;
      if (!hit) continue;
      float cov = float(hit) / (ss * ss);
      img.at(x, y) = value * cov + img.at(x, y) * (1 - cov);
    }
}

}  // namespace

void fillPolygon(ImageF& img, const std::vector<Point2d>& poly, float value, int ss) {
  if (poly.size() < 3) return;
  double minx = 1e18, miny = 1e18, maxx = -1e18, maxy = -1e18;
  for (auto& p : poly) { minx = std::min(minx, p.x); maxx = std::max(maxx, p.x); miny = std::min(miny, p.y); maxy = std::max(maxy, p.y); }
  fillGeneric(img, minx, miny, maxx, maxy, value, ss, [&](double x, double y) {
    bool in = false;
    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
      const auto &a = poly[i], &b = poly[j];
      if ((a.y > y) != (b.y > y) && x < (b.x - a.x) * (y - a.y) / (b.y - a.y) + a.x) in = !in;
    }
    return in;
  });
}

void fillEllipse(ImageF& img, const Ellipse2D& e, float value, int ss) {
  double c = std::cos(e.angle), s = std::sin(e.angle), r = std::max(e.ra, e.rb);
  fillGeneric(img, e.center.x - r, e.center.y - r, e.center.x + r, e.center.y + r, value, ss, [&](double x, double y) {
    double dx = x - e.center.x, dy = y - e.center.y;
    double u = dx * c + dy * s, v = -dx * s + dy * c;
    return (u * u) / (e.ra * e.ra) + (v * v) / (e.rb * e.rb) <= 1.0;
  });
}

void fillRotatedRect(ImageF& img, const RotatedRect& r, float value, int ss) {
  auto c = r.corners();
  fillPolygon(img, {c.begin(), c.end()}, value, ss);
}

void addNoise(ImageF& img, double sigma, unsigned seed) {
  if (sigma <= 0) return;
  std::mt19937 rng(seed);
  std::normal_distribution<float> n(0.f, float(sigma));
  for (size_t i = 0; i < img.size(); ++i) img.data()[i] += n(rng);
}

}  // namespace skv
