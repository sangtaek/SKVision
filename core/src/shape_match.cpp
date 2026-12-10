#include "skv/shape_match.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <thread>

#include "skv/filters.hpp"

namespace skv {
namespace {

// Pixel centres sit on integer coordinates. pyrDown averages 2x2 blocks, so a
// level-l coordinate maps to level 0 as v0 = vl * 2^l + (2^l - 1) / 2.
inline double toLevel(double v0, int l) { double s = double(1 << l); return (v0 - (s - 1) / 2) / s; }
inline double fromLevel(double vl, int l) { double s = double(1 << l); return vl * s + (s - 1) / 2; }

std::vector<ImageF> buildPyramid(const ImageF& img, int n) {
  std::vector<ImageF> p{img};
  for (int i = 1; i < n; ++i) p.push_back(pyrDown(p.back()));
  return p;
}

std::vector<ShapeModelPoint> extractEdges(const ImageF& im, const RotatedRect& roi, Point2d origin, double contrast) {
  ImageF gx, gy;
  sobel(im, gx, gy);
  std::vector<ShapeModelPoint> pts;
  auto cs = roi.corners();
  double minx = 1e18, miny = 1e18, maxx = -1e18, maxy = -1e18;
  for (auto& c : cs) { minx = std::min(minx, c.x); maxx = std::max(maxx, c.x); miny = std::min(miny, c.y); maxy = std::max(maxy, c.y); }
  int x0 = std::max(1, int(std::floor(minx))), x1 = std::min(im.width() - 2, int(std::ceil(maxx)));
  int y0 = std::max(1, int(std::floor(miny))), y1 = std::min(im.height() - 2, int(std::ceil(maxy)));
  double ca = std::cos(roi.angle), sa = std::sin(roi.angle);
  auto mag = [&](int x, int y) { return std::hypot(gx.at(x, y), gy.at(x, y)); };
  for (int y = y0; y <= y1; ++y)
    for (int x = x0; x <= x1; ++x) {
      double rx = x - roi.center.x, ry = y - roi.center.y;
      double u = rx * ca + ry * sa, v = -rx * sa + ry * ca;
      if (std::abs(u) > roi.length / 2 - 1 || std::abs(v) > roi.width / 2 - 1) continue;
      float gxv = gx.at(x, y), gyv = gy.at(x, y);
      double m = std::hypot(gxv, gyv);
      if (m < contrast) continue;
      int ox, oy;  // neighbour along the gradient, for non-maximum suppression
      double ax = std::abs(gxv), ay = std::abs(gyv);
      if (ax > 2.414 * ay) { ox = 1; oy = 0; }
      else if (ay > 2.414 * ax) { ox = 0; oy = 1; }
      else { ox = 1; oy = (gxv * gyv > 0) ? 1 : -1; }
      double m1 = mag(x + ox, y + oy), m2 = mag(x - ox, y - oy);
      if (!(m >= m1 && m > m2)) continue;
      pts.push_back({float(x - origin.x), float(y - origin.y), float(gxv / m), float(gyv / m)});
    }
  return pts;
}

std::vector<ShapeModelPoint> subsample(const std::vector<ShapeModelPoint>& pts, int maxN) {
  if (maxN <= 0 || int(pts.size()) <= maxN) return pts;
  std::vector<ShapeModelPoint> out;
  double step = double(pts.size()) / maxN;
  for (int i = 0; i < maxN; ++i) out.push_back(pts[size_t(i * step)]);
  return out;
}

double maxRadius(const std::vector<ShapeModelPoint>& pts) {
  double r = 0;
  for (auto& p : pts) r = std::max(r, double(std::hypot(p.x, p.y)));
  return r;
}

// Normalised gradient direction images, zero-padded so that model points that
// fall outside the image simply contribute nothing.
struct LevelData {
  int w = 0, h = 0, pad = 0, stride = 0;
  std::vector<float> ux, uy;
  float dirX(int x, int y) const { return ux[size_t(y + pad) * stride + x + pad]; }
};

LevelData makeLevelData(const ImageF& im, double minContrast, int pad) {
  ImageF gx, gy;
  sobel(im, gx, gy);
  LevelData d;
  d.w = im.width(); d.h = im.height(); d.pad = pad; d.stride = d.w + 2 * pad;
  size_t n = size_t(d.stride) * (d.h + 2 * pad);
  d.ux.assign(n, 0.f);
  d.uy.assign(n, 0.f);
  for (int y = 0; y < d.h; ++y)
    for (int x = 0; x < d.w; ++x) {
      float a = gx.at(x, y), b = gy.at(x, y);
      float m = std::sqrt(a * a + b * b);
      if (m < minContrast) continue;
      size_t i = size_t(y + pad) * d.stride + x + pad;
      d.ux[i] = a / m;
      d.uy[i] = b / m;
    }
  return d;
}

struct RotPts {
  std::vector<int> off;
  std::vector<float> dx, dy;
};

RotPts rotatePoints(const std::vector<ShapeModelPoint>& pts, double angle, double scale, int stride) {
  RotPts r;
  double c = std::cos(angle), s = std::sin(angle);
  r.off.reserve(pts.size()); r.dx.reserve(pts.size()); r.dy.reserve(pts.size());
  for (auto& p : pts) {
    int rx = int(std::lround(scale * (c * p.x - s * p.y)));
    int ry = int(std::lround(scale * (s * p.x + c * p.y)));
    r.off.push_back(ry * stride + rx);
    r.dx.push_back(float(c * p.dx - s * p.dy));
    r.dy.push_back(float(s * p.dx + c * p.dy));
  }
  return r;
}

// Score of the model at padded index `base`. Greedy early exit (Steger's criterion).
inline double scoreAt(const LevelData& d, const RotPts& r, size_t base, bool usePol, double minScore, double greediness, bool greedy) {
  const size_t n = r.off.size();
  const float* ux = d.ux.data();
  const float* uy = d.uy.data();
  double sum = 0;
  const double invN = 1.0 / n;
  const double f = (minScore < 1) ? (1 - greediness * minScore) / (1 - minScore) : 1;
  for (size_t j = 0; j < n; ++j) {
    size_t i = base + r.off[j];
    double v = r.dx[j] * ux[i] + r.dy[j] * uy[i];
    sum += usePol ? v : std::abs(v);
    if (greedy && (j & 7) == 7) {
      double sj = sum * invN, k = double(j + 1) * invN;
      if (sj < std::min(minScore - 1 + f * k, minScore * k)) return 0;
    }
  }
  return sum * invN;
}

struct Cand {
  double x, y, angle, scale, score;
};

std::vector<double> rangeSteps(double start, double extent, double step) {
  std::vector<double> v;
  if (step <= 0 || extent <= 1e-9) return {start};
  if (extent >= 2 * kPi - 1e-6) {
    int n = int(std::ceil(2 * kPi / step));
    for (int i = 0; i < n; ++i) v.push_back(start + i * 2 * kPi / n);
  } else {
    int n = int(std::floor(extent / step)) + 1;
    double st = n > 1 ? extent / (n - 1) : 0;
    for (int i = 0; i < n; ++i) v.push_back(start + i * st);
    if (n == 1) v = {start + extent / 2};
  }
  return v;
}

void nonMaxSuppress(std::vector<Cand>& c, double radius, double maxOverlap, size_t keep) {
  std::sort(c.begin(), c.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });
  std::vector<Cand> out;
  for (auto& k : c) {
    bool ok = true;
    for (auto& o : out) {
      double d = std::hypot(k.x - o.x, k.y - o.y);
      double overlap = std::max(0.0, 1 - d / (2 * radius * std::max(k.scale, o.scale)));
      if (overlap > maxOverlap) { ok = false; break; }
    }
    if (ok) out.push_back(k);
    if (keep && out.size() >= keep) break;
  }
  c.swap(out);
}

bool solveN(int n, double A[4][4], double b[4], double x[4]) {
  double M[4][5];
  for (int i = 0; i < n; ++i) { for (int j = 0; j < n; ++j) M[i][j] = A[i][j]; M[i][n] = b[i]; }
  for (int c = 0; c < n; ++c) {
    int p = c;
    for (int r = c + 1; r < n; ++r) if (std::abs(M[r][c]) > std::abs(M[p][c])) p = r;
    if (std::abs(M[p][c]) < 1e-12) return false;
    for (int j = 0; j <= n; ++j) std::swap(M[c][j], M[p][j]);
    for (int r = 0; r < n; ++r) {
      if (r == c) continue;
      double f = M[r][c] / M[c][c];
      for (int j = c; j <= n; ++j) M[r][j] -= f * M[c][j];
    }
  }
  for (int i = 0; i < n; ++i) x[i] = M[i][n] / M[i][i];
  return true;
}

// Robust least-squares refinement of a level-0 pose against subpixel edges.
void refinePose(const ShapeModel& model, const ImageF& gx, const ImageF& gy, ShapeMatch& m) {
  const bool usePol = model.params.polarity == Polarity::Use;
  const bool fitScale = model.params.scaleMax > model.params.scaleMin;
  const int nd = fitScale ? 4 : 3;
  const double minC = model.params.minContrast;
  Pose2D P = m.pose;
  double rms = 0;
  for (int iter = 0; iter < 12; ++iter) {
    double A[4][4] = {}, b[4] = {}, sw = 0, swr = 0;
    double c = std::cos(P.angle), s = std::sin(P.angle);
    const double range = iter == 0 ? 2.0 : 1.5, step = 0.5;
    const int ns = int(2 * range / step) + 1;
    int used = 0;
    for (auto& p : model.refinePoints) {
      double rx = P.scale * (c * p.x - s * p.y), ry = P.scale * (s * p.x + c * p.y);
      double qx = P.x + rx, qy = P.y + ry;
      double nx = c * p.dx - s * p.dy, ny = s * p.dx + c * p.dy;
      double g[32];
      int best = -1;
      double bestV = -1e9;
      for (int k = 0; k < ns; ++k) {
        double t = -range + k * step;
        double sx = qx + t * nx, sy = qy + t * ny;
        double v = nx * sampleBilinear(gx, sx, sy) + ny * sampleBilinear(gy, sx, sy);
        if (!usePol) v = std::abs(v);
        g[k] = v;
        if (v > bestV) { bestV = v; best = k; }
      }
      if (best <= 0 || best >= ns - 1 || bestV < minC) continue;
      double den = g[best - 1] - 2 * g[best] + g[best + 1];
      double delta = den < 0 ? 0.5 * (g[best - 1] - g[best + 1]) / den : 0;
      double t = -range + (best + delta) * step;
      // Edge direction must agree with the model direction.
      double ex = qx + t * nx, ey = qy + t * ny;
      double gxv = sampleBilinear(gx, ex, ey), gyv = sampleBilinear(gy, ex, ey);
      double gm = std::hypot(gxv, gyv);
      if (gm < minC) continue;
      double cosang = (gxv * nx + gyv * ny) / gm;
      if ((usePol ? cosang : std::abs(cosang)) < 0.85) continue;
      double w = 1;
      if (iter > 0) {
        const double tc = 1.0;
        if (std::abs(t) > tc) continue;
        double u = t / tc;
        w = (1 - u * u) * (1 - u * u);
      }
      double J[4] = {nx, ny, nx * (-ry) + ny * rx, (nx * rx + ny * ry) / P.scale};
      for (int i = 0; i < nd; ++i) {
        b[i] += w * J[i] * t;
        for (int j = 0; j < nd; ++j) A[i][j] += w * J[i] * J[j];
      }
      sw += w;
      swr += w * t * t;
      ++used;
    }
    if (used < 8) return;
    double d[4] = {};
    if (!solveN(nd, A, b, d)) return;
    P.x += d[0];
    P.y += d[1];
    P.angle += d[2];
    if (fitScale) P.scale += d[3];
    rms = std::sqrt(swr / std::max(sw, 1e-9));
    if (std::abs(d[0]) < 1e-4 && std::abs(d[1]) < 1e-4 && std::abs(d[2]) < 1e-6) break;
  }
  if (std::hypot(P.x - m.pose.x, P.y - m.pose.y) > 2.0) return;  // diverged
  m.pose = P;
  m.rmsError = rms;
}

double subpixelScore(const ShapeModel& model, const ImageF& gx, const ImageF& gy, const Pose2D& P) {
  const auto& pts = model.levels[0].points;
  const bool usePol = model.params.polarity == Polarity::Use;
  double c = std::cos(P.angle), s = std::sin(P.angle), sum = 0;
  for (auto& p : pts) {
    double qx = P.x + P.scale * (c * p.x - s * p.y), qy = P.y + P.scale * (s * p.x + c * p.y);
    double a = sampleBilinear(gx, qx, qy), b = sampleBilinear(gy, qx, qy);
    double m = std::hypot(a, b);
    if (m < model.params.minContrast) continue;
    double v = ((c * p.dx - s * p.dy) * a + (s * p.dx + c * p.dy) * b) / m;
    sum += usePol ? v : std::abs(v);
  }
  return std::max(0.0, sum / pts.size());
}

}  // namespace

ShapeModel trainShapeModel(const ImageU8& img, const RotatedRect& roi, const ShapeModelParams& params) {
  if (img.empty()) throw std::invalid_argument("trainShapeModel: empty image");
  if (roi.length < 8 || roi.width < 8) throw std::invalid_argument("trainShapeModel: ROI too small");
  ShapeModel model;
  model.params = params;
  model.origin = roi.center;
  const int maxLevels = params.numLevels > 0 ? params.numLevels : 6;
  auto pyr = buildPyramid(toFloat(img), maxLevels);
  for (int l = 0; l < maxLevels; ++l) {
    double s = double(1 << l);
    if (std::min(roi.length, roi.width) / s < 10 && l > 0) break;
    RotatedRect r = roi;
    r.center = {toLevel(roi.center.x, l), toLevel(roi.center.y, l)};
    r.length /= s;
    r.width /= s;
    double contrast = params.contrast * std::pow(0.85, l);
    auto pts = extractEdges(pyr[l], r, r.center, contrast);
    if (l == 0) {
      if (pts.size() < 8) throw std::runtime_error("trainShapeModel: not enough edges in ROI (lower the contrast)");
      model.refinePoints = subsample(pts, params.maxRefinePoints);
      // Move refinement points onto the subpixel edge (same gradient filter as the search).
      ImageF gx, gy;
      sobel(gaussianBlur(pyr[0], 0.7), gx, gy);
      for (auto& p : model.refinePoints) {
        double qx = p.x + r.center.x, qy = p.y + r.center.y, g[3];
        for (int k = 0; k < 3; ++k) {
          double sx = qx + (k - 1) * 0.5 * p.dx, sy = qy + (k - 1) * 0.5 * p.dy;
          g[k] = p.dx * sampleBilinear(gx, sx, sy) + p.dy * sampleBilinear(gy, sx, sy);
        }
        double den = g[0] - 2 * g[1] + g[2];
        if (den < 0) {
          double t = std::clamp(0.5 * (g[0] - g[2]) / den, -1.0, 1.0) * 0.5;
          p.x += float(t * p.dx);
          p.y += float(t * p.dy);
        }
      }
      model.radius = maxRadius(pts);
    } else if (pts.size() < 16 && params.numLevels <= 0) {
      break;
    }
    ShapeModelLevel lv;
    lv.points = subsample(pts, params.maxPointsPerLevel);
    lv.radius = std::max(1.0, maxRadius(lv.points));
    lv.angleStep = std::min(1.0 / lv.radius, 0.35);
    lv.scaleStep = std::min(1.0 / lv.radius, 0.2);
    model.levels.push_back(std::move(lv));
  }
  return model;
}

std::vector<ShapeMatch> findShapeModel(const ImageU8& img, const ShapeModel& model, const ShapeSearchParams& sp) {
  if (!model.valid()) throw std::invalid_argument("findShapeModel: invalid model");
  if (img.empty()) return {};
  const auto& mp = model.params;
  const double aStart = std::isnan(sp.angleStart) ? mp.angleStart : sp.angleStart;
  const double aExt = std::isnan(sp.angleExtent) ? mp.angleExtent : sp.angleExtent;
  const double sMin = std::isnan(sp.scaleMin) ? mp.scaleMin : sp.scaleMin;
  const double sMax = std::isnan(sp.scaleMax) ? mp.scaleMax : sp.scaleMax;
  const bool usePol = mp.polarity == Polarity::Use;

  int nLev = int(model.levels.size());
  while (nLev > 1 && ((img.width() >> (nLev - 1)) < 8 || (img.height() >> (nLev - 1)) < 8)) --nLev;
  ImageF f0 = toFloat(img);
  auto pyr = buildPyramid(f0, nLev);
  std::vector<LevelData> lds;
  for (int l = 0; l < nLev; ++l) {
    int pad = int(std::ceil(model.levels[l].radius * std::max(1.0, sMax))) + 3;
    lds.push_back(makeLevelData(pyr[l], mp.minContrast * std::pow(0.85, l), pad));
  }
  auto levelMin = [&](int l) { return std::max(0.25, sp.minScore * (1.0 - 0.12 * l)); };

  // ---- exhaustive search on the top level ----
  const int top = nLev - 1;
  const auto& tl = model.levels[top];
  const LevelData& td = lds[top];
  auto angles = rangeSteps(aStart, aExt, tl.angleStep);
  auto scales = rangeSteps(sMin, sMax - sMin, tl.scaleStep);
  std::vector<RotPts> rots;
  std::vector<std::pair<double, double>> rotParams;
  for (double s : scales)
    for (double a : angles) { rots.push_back(rotatePoints(tl.points, a, s, td.stride)); rotParams.push_back({a, s}); }

  int rx0 = 0, ry0 = 0, rx1 = td.w, ry1 = td.h;
  if (sp.roiW > 0 && sp.roiH > 0) {
    rx0 = std::clamp(int(std::floor(toLevel(sp.roiX, top))), 0, td.w);
    ry0 = std::clamp(int(std::floor(toLevel(sp.roiY, top))), 0, td.h);
    rx1 = std::clamp(int(std::ceil(toLevel(sp.roiX + sp.roiW, top))) + 1, 0, td.w);
    ry1 = std::clamp(int(std::ceil(toLevel(sp.roiY + sp.roiH, top))) + 1, 0, td.h);
  }
  const double mTop = levelMin(top);
  std::vector<float> best(size_t(td.w) * td.h, 0.f);
  std::vector<int> bestIdx(size_t(td.w) * td.h, -1);
  {
    unsigned nt = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    std::vector<std::thread> th;
    for (unsigned t = 0; t < nt; ++t)
      th.emplace_back([&, t] {
        for (int y = ry0 + int(t); y < ry1; y += int(nt))
          for (int x = rx0; x < rx1; ++x) {
            size_t base = size_t(y + td.pad) * td.stride + x + td.pad;
            float b = 0;
            int bi = -1;
            for (size_t k = 0; k < rots.size(); ++k) {
              double sc = scoreAt(td, rots[k], base, usePol, std::max(mTop, double(b)), sp.greediness, true);
              if (sc > b) { b = float(sc); bi = int(k); }
            }
            best[size_t(y) * td.w + x] = b;
            bestIdx[size_t(y) * td.w + x] = bi;
          }
      });
    for (auto& t : th) t.join();
  }
  std::vector<Cand> cands;
  for (int y = ry0; y < ry1; ++y)
    for (int x = rx0; x < rx1; ++x) {
      float v = best[size_t(y) * td.w + x];
      if (v < mTop) continue;
      bool isMax = true;
      for (int dy = -1; dy <= 1 && isMax; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
          if (!dx && !dy) continue;
          int xx = x + dx, yy = y + dy;
          if (xx < 0 || yy < 0 || xx >= td.w || yy >= td.h) continue;
          if (best[size_t(yy) * td.w + xx] > v) { isMax = false; break; }
        }
      if (isMax) {
        auto [a, s] = rotParams[bestIdx[size_t(y) * td.w + x]];
        cands.push_back({double(x), double(y), a, s, v});
      }
    }
  size_t keep = sp.maxMatches > 0 ? size_t(sp.maxMatches) * 8 + 16 : 400;
  nonMaxSuppress(cands, tl.radius, std::max(sp.maxOverlap, 0.3), keep);

  // ---- track candidates down the pyramid ----
  for (int l = top - 1; l >= 0; --l) {
    const auto& lv = model.levels[l];
    const LevelData& d = lds[l];
    double prevAStep = model.levels[l + 1].angleStep, prevSStep = model.levels[l + 1].scaleStep;
    int na = int(std::ceil(prevAStep / lv.angleStep));
    int ns = sMax > sMin ? int(std::ceil(prevSStep / lv.scaleStep)) : 0;
    double mL = levelMin(l);
    std::vector<Cand> next;
    for (auto& c : cands) {
      Cand bestC{0, 0, 0, 0, -1};
      int cx = int(std::lround(2 * c.x + 0.5)), cy = int(std::lround(2 * c.y + 0.5));
      for (int is = -ns; is <= ns; ++is) {
        double s = std::clamp(c.scale + is * lv.scaleStep, sMin, sMax);
        for (int ia = -na; ia <= na; ++ia) {
          double a = c.angle + ia * lv.angleStep;
          RotPts r = rotatePoints(lv.points, a, s, d.stride);
          for (int y = cy - 2; y <= cy + 2; ++y)
            for (int x = cx - 2; x <= cx + 2; ++x) {
              if (x < 0 || y < 0 || x >= d.w || y >= d.h) continue;
              double sc = scoreAt(d, r, size_t(y + d.pad) * d.stride + x + d.pad, usePol, mL, 0, false);
              if (sc > bestC.score) bestC = {double(x), double(y), a, s, sc};
            }
        }
      }
      if (bestC.score >= mL) next.push_back(bestC);
    }
    cands.swap(next);
    nonMaxSuppress(cands, lv.radius, std::max(sp.maxOverlap, 0.3), keep);
  }

  // ---- subpixel refinement on level 0 ----
  std::vector<ShapeMatch> out;
  ImageF gx, gy, gxr, gyr;
  sobel(f0, gx, gy);
  if (sp.subpixel) sobel(gaussianBlur(f0, 0.7), gxr, gyr);
  for (auto& c : cands) {
    ShapeMatch m;
    m.pose = {c.x, c.y, wrapAngle(c.angle), c.scale};
    m.score = c.score;
    if (sp.subpixel) {
      refinePose(model, gxr, gyr, m);
      m.pose.angle = wrapAngle(m.pose.angle);
      m.score = std::max(m.score, subpixelScore(model, gx, gy, m.pose));
    }
    if (m.score >= sp.minScore) out.push_back(m);
  }
  std::vector<Cand> fc;
  for (auto& m : out) fc.push_back({m.pose.x, m.pose.y, m.pose.angle, m.pose.scale, m.score});
  nonMaxSuppress(fc, model.radius, sp.maxOverlap, sp.maxMatches > 0 ? size_t(sp.maxMatches) : 0);
  std::vector<ShapeMatch> res;
  for (auto& c : fc)
    for (auto& m : out)
      if (m.pose.x == c.x && m.pose.y == c.y && m.score == c.score) { res.push_back(m); break; }
  return res;
}

std::vector<Point2d> modelContour(const ShapeModel& model, const Pose2D& pose, int maxPoints) {
  auto pts = subsample(model.refinePoints, maxPoints);
  auto T = Transform2D::fromPose(pose);
  std::vector<Point2d> out;
  for (auto& p : pts) out.push_back(T.apply({p.x, p.y}));
  return out;
}

std::string serializeShapeModel(const ShapeModel& m) {
  std::ostringstream o;
  o.precision(9);
  const auto& p = m.params;
  o << "SKVSHAPE 1\n";
  o << p.numLevels << ' ' << p.contrast << ' ' << p.minContrast << ' ' << p.maxPointsPerLevel << ' ' << p.maxRefinePoints << ' '
    << (p.polarity == Polarity::Use ? 0 : 1) << ' ' << p.angleStart << ' ' << p.angleExtent << ' ' << p.scaleMin << ' ' << p.scaleMax << '\n';
  o << m.origin.x << ' ' << m.origin.y << ' ' << m.radius << ' ' << m.levels.size() << '\n';
  auto writePts = [&](const std::vector<ShapeModelPoint>& pts) {
    o << pts.size() << '\n';
    for (auto& q : pts) o << q.x << ' ' << q.y << ' ' << q.dx << ' ' << q.dy << '\n';
  };
  for (auto& l : m.levels) {
    o << l.angleStep << ' ' << l.scaleStep << ' ' << l.radius << '\n';
    writePts(l.points);
  }
  writePts(m.refinePoints);
  return o.str();
}

ShapeModel deserializeShapeModel(const std::string& text) {
  std::istringstream in(text);
  std::string magic;
  int ver;
  in >> magic >> ver;
  if (magic != "SKVSHAPE" || ver != 1) throw std::runtime_error("not a SKVision shape model");
  ShapeModel m;
  auto& p = m.params;
  int pol;
  size_t nl;
  in >> p.numLevels >> p.contrast >> p.minContrast >> p.maxPointsPerLevel >> p.maxRefinePoints >> pol >> p.angleStart >> p.angleExtent >> p.scaleMin >> p.scaleMax;
  p.polarity = pol == 0 ? Polarity::Use : Polarity::Ignore;
  in >> m.origin.x >> m.origin.y >> m.radius >> nl;
  auto readPts = [&](std::vector<ShapeModelPoint>& pts) {
    size_t n;
    in >> n;
    pts.resize(n);
    for (auto& q : pts) in >> q.x >> q.y >> q.dx >> q.dy;
  };
  m.levels.resize(nl);
  for (auto& l : m.levels) {
    in >> l.angleStep >> l.scaleStep >> l.radius;
    readPts(l.points);
  }
  readPts(m.refinePoints);
  if (!in) throw std::runtime_error("corrupt shape model");
  return m;
}

}  // namespace skv
