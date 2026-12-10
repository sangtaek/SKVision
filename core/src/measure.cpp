#include "skv/measure.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <random>

namespace skv {

// ===================================================================== caliper
CaliperResult runCaliper(const ImageU8& img, const CaliperParams& p) {
  CaliperResult res;
  const RotatedRect& r = p.region;
  const Point2d u{std::cos(r.angle), std::sin(r.angle)}, v{-u.y, u.x};
  const int N = std::max(3, int(std::floor(r.length)) + 1);
  const int M = std::max(1, int(std::floor(r.width)) + 1);
  std::vector<double> prof(N, 0.0);
  for (int i = 0; i < N; ++i) {
    double t = i - (N - 1) / 2.0, acc = 0;
    int cnt = 0;
    for (int j = 0; j < M; ++j) {
      double s = j - (M - 1) / 2.0;
      Point2d q = r.center + u * t + v * s;
      if (q.x < 0 || q.y < 0 || q.x > img.width() - 1 || q.y > img.height() - 1) continue;
      acc += sampleBilinear(img, q.x, q.y);
      ++cnt;
    }
    prof[i] = cnt ? acc / cnt : (i ? prof[i - 1] : 0);
  }
  // Gaussian smoothing of the profile.
  if (p.sigma > 0) {
    int kr = std::max(1, int(std::ceil(3 * p.sigma)));
    std::vector<double> k(2 * kr + 1), sm(N);
    double ks = 0;
    for (int i = -kr; i <= kr; ++i) ks += k[i + kr] = std::exp(-0.5 * i * i / (p.sigma * p.sigma));
    for (int i = 0; i < N; ++i) {
      double a = 0;
      for (int j = -kr; j <= kr; ++j) a += k[j + kr] * prof[std::clamp(i + j, 0, N - 1)];
      sm[i] = a / ks;
    }
    prof.swap(sm);
  }
  res.profile = prof;
  std::vector<double> d(N, 0.0);
  for (int i = 1; i < N - 1; ++i) d[i] = 0.5 * (prof[i + 1] - prof[i - 1]);

  std::vector<CaliperEdge> edges;
  for (int i = 2; i < N - 2; ++i) {
    double a = std::abs(d[i]);
    if (a < p.contrast || a < std::abs(d[i - 1]) || a <= std::abs(d[i + 1])) continue;
    if ((d[i] > 0) != (d[i - 1] >= 0 || d[i + 1] >= 0) && false) continue;
    bool pos = d[i] > 0;
    if (!p.pairs) {
      if (p.polarity == EdgePolarity::DarkToLight && !pos) continue;
      if (p.polarity == EdgePolarity::LightToDark && pos) continue;
    }
    double den = d[i - 1] - 2 * d[i] + d[i + 1];
    double delta = std::abs(den) > 1e-12 ? 0.5 * (d[i - 1] - d[i + 1]) / den : 0;
    delta = std::clamp(delta, -0.5, 0.5);
    double t = i + delta - (N - 1) / 2.0;
    double strength = d[i] - 0.25 * (d[i - 1] - d[i + 1]) * delta;
    edges.push_back({r.center + u * t, t, strength});
  }

  if (!p.pairs) {
    std::sort(edges.begin(), edges.end(), [](auto& a, auto& b) { return std::abs(a.strength) > std::abs(b.strength); });
    if (p.maxResults > 0 && int(edges.size()) > p.maxResults) edges.resize(p.maxResults);
    res.edges = edges;
    return res;
  }
  // Edge pairs (edges are ordered by position).
  for (size_t i = 0; i < edges.size(); ++i)
    for (size_t j = i + 1; j < edges.size(); ++j) {
      const auto &a = edges[i], &b = edges[j];
      bool aPos = a.strength > 0, bPos = b.strength > 0;
      if (aPos == bPos) continue;
      if (p.polarity == EdgePolarity::DarkToLight && !aPos) continue;
      if (p.polarity == EdgePolarity::LightToDark && aPos) continue;
      double w = b.position - a.position;
      double score = std::min(std::abs(a.strength), std::abs(b.strength));
      if (p.expectedWidth > 0) score /= 1.0 + std::abs(w - p.expectedWidth);
      res.pairs.push_back({a, b, w, (a.point + b.point) * 0.5, score});
    }
  std::sort(res.pairs.begin(), res.pairs.end(), [](auto& a, auto& b) { return a.score > b.score; });
  if (p.maxResults > 0 && int(res.pairs.size()) > p.maxResults) res.pairs.resize(p.maxResults);
  for (auto& pr : res.pairs) { res.edges.push_back(pr.first); res.edges.push_back(pr.second); }
  return res;
}

// ===================================================================== fitting
namespace {

LineFit tlsLine(const std::vector<Point2d>& pts, const std::vector<int>& idx) {
  double mx = 0, my = 0;
  for (int i : idx) { mx += pts[i].x; my += pts[i].y; }
  mx /= idx.size(); my /= idx.size();
  double sxx = 0, syy = 0, sxy = 0;
  for (int i : idx) {
    double dx = pts[i].x - mx, dy = pts[i].y - my;
    sxx += dx * dx; syy += dy * dy; sxy += dx * dy;
  }
  double th = 0.5 * std::atan2(2 * sxy, sxx - syy);
  Point2d dir{std::cos(th), std::sin(th)}, c{mx, my}, n{-dir.y, dir.x};
  double tmin = 1e18, tmax = -1e18, ss = 0;
  for (int i : idx) {
    Point2d q = pts[i] - c;
    double t = q.dot(dir), e = q.dot(n);
    tmin = std::min(tmin, t); tmax = std::max(tmax, t); ss += e * e;
  }
  LineFit f;
  f.line = {c + dir * tmin, c + dir * tmax};
  f.rms = std::sqrt(ss / idx.size());
  f.inliers = idx;
  return f;
}

bool solve3(double A[3][3], double b[3], double x[3]) {
  double det = A[0][0] * (A[1][1] * A[2][2] - A[1][2] * A[2][1]) - A[0][1] * (A[1][0] * A[2][2] - A[1][2] * A[2][0]) +
               A[0][2] * (A[1][0] * A[2][1] - A[1][1] * A[2][0]);
  if (std::abs(det) < 1e-18) return false;
  for (int c = 0; c < 3; ++c) {
    double T[3][3];
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) T[i][j] = (j == c) ? b[i] : A[i][j];
    x[c] = (T[0][0] * (T[1][1] * T[2][2] - T[1][2] * T[2][1]) - T[0][1] * (T[1][0] * T[2][2] - T[1][2] * T[2][0]) +
            T[0][2] * (T[1][0] * T[2][1] - T[1][1] * T[2][0])) / det;
  }
  return true;
}

std::optional<CircleFit> lsCircle(const std::vector<Point2d>& pts, const std::vector<int>& idx) {
  if (idx.size() < 3) return std::nullopt;
  // Kasa algebraic fit around the centroid.
  double mx = 0, my = 0;
  for (int i : idx) { mx += pts[i].x; my += pts[i].y; }
  mx /= idx.size(); my /= idx.size();
  double A[3][3] = {}, b[3] = {};
  for (int i : idx) {
    double x = pts[i].x - mx, y = pts[i].y - my, z = x * x + y * y;
    double r[3] = {x, y, 1};
    for (int a = 0; a < 3; ++a) { b[a] += -z * r[a]; for (int c = 0; c < 3; ++c) A[a][c] += r[a] * r[c]; }
  }
  double s[3];
  if (!solve3(A, b, s)) return std::nullopt;
  double cx = -s[0] / 2, cy = -s[1] / 2, R = std::sqrt(std::max(0.0, cx * cx + cy * cy - s[2]));
  // Geometric Gauss-Newton refinement.
  for (int it = 0; it < 30; ++it) {
    double H[3][3] = {}, g[3] = {};
    for (int i : idx) {
      double dx = pts[i].x - mx - cx, dy = pts[i].y - my - cy, d = std::hypot(dx, dy);
      if (d < 1e-12) continue;
      double r = d - R, J[3] = {-dx / d, -dy / d, -1};
      for (int a = 0; a < 3; ++a) { g[a] += -J[a] * r; for (int c = 0; c < 3; ++c) H[a][c] += J[a] * J[c]; }
    }
    double dlt[3];
    if (!solve3(H, g, dlt)) break;
    cx += dlt[0]; cy += dlt[1]; R += dlt[2];
    if (std::abs(dlt[0]) + std::abs(dlt[1]) + std::abs(dlt[2]) < 1e-10) break;
  }
  CircleFit f;
  f.circle = {{cx + mx, cy + my}, std::abs(R)};
  double ss = 0;
  for (int i : idx) { double e = (pts[i] - f.circle.center).norm() - f.circle.radius; ss += e * e; }
  f.rms = std::sqrt(ss / idx.size());
  f.inliers = idx;
  return f;
}

std::vector<int> allIdx(size_t n) {
  std::vector<int> v(n);
  for (size_t i = 0; i < n; ++i) v[i] = int(i);
  return v;
}

}  // namespace

std::optional<LineFit> fitLine(const std::vector<Point2d>& pts, double thr) {
  if (pts.size() < 2) return std::nullopt;
  auto idx = allIdx(pts.size());
  if (thr > 0 && pts.size() > 3) {
    std::mt19937 rng(12345);
    std::uniform_int_distribution<int> pick(0, int(pts.size()) - 1);
    std::vector<int> bestIn;
    int iters = std::min<int>(300, int(pts.size() * pts.size()));
    for (int it = 0; it < iters; ++it) {
      int a = pick(rng), b = pick(rng);
      if (a == b) continue;
      Line2D l{pts[a], pts[b]};
      if (l.length() < 1e-9) continue;
      std::vector<int> in;
      for (int i : idx) if (distancePointLine(pts[i], l) <= thr) in.push_back(i);
      if (in.size() > bestIn.size()) bestIn.swap(in);
    }
    if (bestIn.size() >= 2) idx = bestIn;
  }
  return tlsLine(pts, idx);
}

std::optional<CircleFit> fitCircle(const std::vector<Point2d>& pts, double thr) {
  if (pts.size() < 3) return std::nullopt;
  auto idx = allIdx(pts.size());
  if (thr > 0 && pts.size() > 4) {
    std::mt19937 rng(54321);
    std::uniform_int_distribution<int> pick(0, int(pts.size()) - 1);
    std::vector<int> bestIn;
    for (int it = 0; it < 300; ++it) {
      int a = pick(rng), b = pick(rng), c = pick(rng);
      if (a == b || b == c || a == c) continue;
      auto f = lsCircle(pts, {a, b, c});
      if (!f) continue;
      std::vector<int> in;
      for (int i : idx) if (std::abs((pts[i] - f->circle.center).norm() - f->circle.radius) <= thr) in.push_back(i);
      if (in.size() > bestIn.size()) bestIn.swap(in);
    }
    if (bestIn.size() >= 3) idx = bestIn;
  }
  return lsCircle(pts, idx);
}

std::optional<EllipseFit> fitEllipse(const std::vector<Point2d>& pts) {
  if (pts.size() < 5) return std::nullopt;
  // Normalise for conditioning.
  double mx = 0, my = 0;
  for (auto& p : pts) { mx += p.x; my += p.y; }
  mx /= pts.size(); my /= pts.size();
  double sc = 0;
  for (auto& p : pts) sc += std::hypot(p.x - mx, p.y - my);
  sc = sc / pts.size();
  if (sc < 1e-12) return std::nullopt;
  double S1[3][3] = {}, S2[3][3] = {}, S3[3][3] = {};
  for (auto& p : pts) {
    double x = (p.x - mx) / sc, y = (p.y - my) / sc;
    double d1[3] = {x * x, x * y, y * y}, d2[3] = {x, y, 1};
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) { S1[i][j] += d1[i] * d1[j]; S2[i][j] += d1[i] * d2[j]; S3[i][j] += d2[i] * d2[j]; }
  }
  // T = -S3^-1 S2^T
  double T[3][3];
  for (int c = 0; c < 3; ++c) {
    double b[3] = {-S2[c][0], -S2[c][1], -S2[c][2]}, x[3];
    if (!solve3(S3, b, x)) return std::nullopt;
    for (int r = 0; r < 3; ++r) T[r][c] = x[r];
  }
  double Mm[3][3];
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) {
      Mm[i][j] = S1[i][j];
      for (int k = 0; k < 3; ++k) Mm[i][j] += S2[i][k] * T[k][j];
    }
  double M[3][3];
  for (int j = 0; j < 3; ++j) { M[0][j] = Mm[2][j] / 2; M[1][j] = -Mm[1][j]; M[2][j] = Mm[0][j] / 2; }
  // Eigen-decomposition of the 3x3 matrix via its characteristic cubic.
  double tr = M[0][0] + M[1][1] + M[2][2];
  double c1 = M[0][0] * M[1][1] - M[0][1] * M[1][0] + M[0][0] * M[2][2] - M[0][2] * M[2][0] + M[1][1] * M[2][2] - M[1][2] * M[2][1];
  double det = M[0][0] * (M[1][1] * M[2][2] - M[1][2] * M[2][1]) - M[0][1] * (M[1][0] * M[2][2] - M[1][2] * M[2][0]) +
               M[0][2] * (M[1][0] * M[2][1] - M[1][1] * M[2][0]);
  // lambda^3 - tr lambda^2 + c1 lambda - det = 0 -> depressed cubic
  double a = -tr, b = c1, c = -det;
  double q = (3 * b - a * a) / 9, r = (9 * a * b - 27 * c - 2 * a * a * a) / 54;
  double disc = q * q * q + r * r;
  std::vector<double> roots;
  if (disc <= 0) {
    double th = std::acos(std::clamp(r / std::sqrt(-q * q * q), -1.0, 1.0)), sq = 2 * std::sqrt(-q);
    for (int k = 0; k < 3; ++k) roots.push_back(sq * std::cos((th + 2 * kPi * k) / 3) - a / 3);
  } else {
    double s = std::cbrt(r + std::sqrt(disc)), t = std::cbrt(r - std::sqrt(disc));
    roots.push_back(s + t - a / 3);
  }
  double a1[3] = {0, 0, 0};
  bool found = false;
  for (double lam : roots) {
    double R[3][3];
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) R[i][j] = M[i][j] - (i == j ? lam : 0);
    std::array<std::array<double, 3>, 3> cr;
    auto cross = [](const double* u, const double* v) {
      return std::array<double, 3>{u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
    };
    cr[0] = cross(R[0], R[1]); cr[1] = cross(R[0], R[2]); cr[2] = cross(R[1], R[2]);
    int bi = 0;
    double bn = -1;
    for (int k = 0; k < 3; ++k) {
      double n = cr[k][0] * cr[k][0] + cr[k][1] * cr[k][1] + cr[k][2] * cr[k][2];
      if (n > bn) { bn = n; bi = k; }
    }
    auto ev = cr[bi];
    if (4 * ev[0] * ev[2] - ev[1] * ev[1] > 0) { a1[0] = ev[0]; a1[1] = ev[1]; a1[2] = ev[2]; found = true; break; }
  }
  if (!found) return std::nullopt;
  double a2[3];
  for (int i = 0; i < 3; ++i) a2[i] = T[i][0] * a1[0] + T[i][1] * a1[1] + T[i][2] * a1[2];
  double A = a1[0], B = a1[1], C = a1[2], D = a2[0], E = a2[1], F = a2[2];
  double den = B * B - 4 * A * C;
  if (std::abs(den) < 1e-18) return std::nullopt;
  double x0 = (2 * C * D - B * E) / den, y0 = (2 * A * E - B * D) / den;
  double th = 0.5 * std::atan2(B, A - C);
  double ct = std::cos(th), st = std::sin(th);
  double Fp = A * x0 * x0 + B * x0 * y0 + C * y0 * y0 + D * x0 + E * y0 + F;
  double Ap = A * ct * ct + B * ct * st + C * st * st, Cp = A * st * st - B * ct * st + C * ct * ct;
  if (-Fp / Ap <= 0 || -Fp / Cp <= 0) return std::nullopt;
  double ra = std::sqrt(-Fp / Ap), rb = std::sqrt(-Fp / Cp);
  if (rb > ra) { std::swap(ra, rb); th += kPi / 2; }
  EllipseFit f;
  f.ellipse = {{x0 * sc + mx, y0 * sc + my}, ra * sc, rb * sc, wrapAngle(th)};
  if (f.ellipse.angle > kPi / 2) f.ellipse.angle -= kPi;
  if (f.ellipse.angle <= -kPi / 2) f.ellipse.angle += kPi;
  double ss = 0;
  for (auto& p : pts) {
    double x = (p.x - mx) / sc, y = (p.y - my) / sc;
    double Q = A * x * x + B * x * y + C * y * y + D * x + E * y + F;
    double gxv = 2 * A * x + B * y + D, gyv = B * x + 2 * C * y + E;
    double e = Q / std::max(1e-12, std::hypot(gxv, gyv)) * sc;
    ss += e * e;
  }
  f.rms = std::sqrt(ss / pts.size());
  return f;
}

// ===================================================== caliper-based finders
FindLineResult findLine(const ImageU8& img, const FindLineParams& p) {
  FindLineResult res;
  Point2d n = p.segment.normal();
  double ang = std::atan2(n.y, n.x);
  for (int k = 0; k < p.numCalipers; ++k) {
    double f = (k + 0.5) / p.numCalipers;
    CaliperParams cp = p.caliper;
    cp.region = {p.segment.p1 + (p.segment.p2 - p.segment.p1) * f, p.searchLength, p.projectionLength, ang};
    cp.maxResults = 1;
    cp.pairs = false;
    res.calipers.push_back(cp.region);
    auto r = runCaliper(img, cp);
    if (!r.edges.empty()) res.edges.push_back(r.edges[0]);
  }
  std::vector<Point2d> pts;
  for (auto& e : res.edges) pts.push_back(e.point);
  if (pts.size() >= 2) res.fit = fitLine(pts, p.ransacThreshold);
  return res;
}

FindCircleResult findCircle(const ImageU8& img, const FindCircleParams& p) {
  FindCircleResult res;
  for (int k = 0; k < p.numCalipers; ++k) {
    double phi = 2 * kPi * k / p.numCalipers;
    CaliperParams cp = p.caliper;
    Point2d dir{std::cos(phi), std::sin(phi)};
    cp.region = {p.expected.center + dir * p.expected.radius, p.searchLength, p.projectionLength, phi};
    cp.maxResults = 1;
    cp.pairs = false;
    res.calipers.push_back(cp.region);
    auto r = runCaliper(img, cp);
    if (r.edges.empty()) continue;
    // A straight projection across a curved edge sees the edge too close to the
    // centre by mean(s^2)/(2r), s being the offset across the caliper. Compensate.
    CaliperEdge e = r.edges[0];
    int M = std::max(1, int(std::floor(cp.region.width)) + 1);
    double var = (double(M) * M - 1) / 12.0;
    Point2d rv = e.point - p.expected.center;
    double rr = rv.norm();
    if (rr > 1) e.point = e.point + rv * (var / (2 * rr) / rr);
    res.edges.push_back(e);
  }
  std::vector<Point2d> pts;
  for (auto& e : res.edges) pts.push_back(e.point);
  if (pts.size() >= 3) res.fit = fitCircle(pts, p.ransacThreshold);
  return res;
}

// ================================================================ measurement
double distance(const Point2d& a, const Point2d& b) { return (a - b).norm(); }

double distancePointLine(const Point2d& p, const Line2D& l) { return std::abs((p - l.p1).dot(l.normal())); }

double distanceLineLine(const Line2D& a, const Line2D& b) {
  return 0.5 * (distancePointLine(b.p1, a) + distancePointLine(b.p2, a));
}

double angleLineLine(const Line2D& a, const Line2D& b) {
  double d = std::abs(std::fmod(a.angle() - b.angle(), kPi));
  if (d > kPi / 2) d = kPi - d;
  return d;
}

std::optional<Point2d> intersectLines(const Line2D& a, const Line2D& b) {
  Point2d da = a.direction(), db = b.direction();
  double den = da.cross(db);
  if (std::abs(den) < 1e-12) return std::nullopt;
  double t = (b.p1 - a.p1).cross(db) / den;
  return a.p1 + da * t;
}

}  // namespace skv
