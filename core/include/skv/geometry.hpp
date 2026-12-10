// SKVision core: 2D geometry types shared by all tools.
#pragma once
#include <array>
#include <cmath>
#include <vector>

namespace skv {

constexpr double kPi = 3.14159265358979323846;
inline double deg2rad(double d) { return d * kPi / 180.0; }
inline double rad2deg(double r) { return r * 180.0 / kPi; }
// Wrap an angle to (-pi, pi].
inline double wrapAngle(double a) {
  a = std::fmod(a + kPi, 2 * kPi);
  if (a <= 0) a += 2 * kPi;
  return a - kPi;
}

struct Point2d {
  double x = 0, y = 0;
  Point2d operator+(const Point2d& o) const { return {x + o.x, y + o.y}; }
  Point2d operator-(const Point2d& o) const { return {x - o.x, y - o.y}; }
  Point2d operator*(double s) const { return {x * s, y * s}; }
  double dot(const Point2d& o) const { return x * o.x + y * o.y; }
  double cross(const Point2d& o) const { return x * o.y - y * o.x; }
  double norm() const { return std::hypot(x, y); }
};

// A 2D pose: rotate by `angle` (radians, counter-clockwise in image coords where
// y points down, i.e. visually clockwise), scale uniformly, then translate to (x, y).
struct Pose2D {
  double x = 0, y = 0, angle = 0, scale = 1;
};

// 2x3 affine transform: [a b tx; c d ty].
struct Transform2D {
  double a = 1, b = 0, tx = 0, c = 0, d = 1, ty = 0;

  static Transform2D fromPose(const Pose2D& p) {
    double cs = std::cos(p.angle) * p.scale, sn = std::sin(p.angle) * p.scale;
    return {cs, -sn, p.x, sn, cs, p.y};
  }
  Point2d apply(const Point2d& q) const { return {a * q.x + b * q.y + tx, c * q.x + d * q.y + ty}; }
  Point2d applyVector(const Point2d& v) const { return {a * v.x + b * v.y, c * v.x + d * v.y}; }
  Transform2D operator*(const Transform2D& o) const {  // this ∘ o
    return {a * o.a + b * o.c, a * o.b + b * o.d, a * o.tx + b * o.ty + tx,
            c * o.a + d * o.c, c * o.b + d * o.d, c * o.tx + d * o.ty + ty};
  }
  Transform2D inverse() const {
    double det = a * d - b * c;
    double ia = d / det, ib = -b / det, ic = -c / det, id = a / det;
    return {ia, ib, -(ia * tx + ib * ty), ic, id, -(ic * tx + id * ty)};
  }
  double rotation() const { return std::atan2(c, a); }
  double scale() const { return std::sqrt(std::abs(a * d - b * c)); }
};

// Infinite line through `p` with unit direction `dir`; `p1`/`p2` give the fitted extent.
struct Line2D {
  Point2d p1, p2;
  Point2d direction() const {
    Point2d v = p2 - p1;
    double n = v.norm();
    return n > 0 ? v * (1.0 / n) : Point2d{1, 0};
  }
  Point2d normal() const { Point2d d = direction(); return {-d.y, d.x}; }
  double angle() const { Point2d d = direction(); return std::atan2(d.y, d.x); }
  double length() const { return (p2 - p1).norm(); }
  Point2d mid() const { return (p1 + p2) * 0.5; }
};

struct Circle2D {
  Point2d center;
  double radius = 0;
};

struct Ellipse2D {
  Point2d center;
  double ra = 0, rb = 0;  // semi-axes, ra >= rb
  double angle = 0;       // orientation of the major axis
};

// Rectangle of size (length x width) centred on `center`, rotated by `angle`.
// For a caliper `length` runs along the search direction.
struct RotatedRect {
  Point2d center;
  double length = 0, width = 0, angle = 0;
  std::array<Point2d, 4> corners() const {
    double cs = std::cos(angle), sn = std::sin(angle);
    Point2d u{cs * length / 2, sn * length / 2}, v{-sn * width / 2, cs * width / 2};
    return {center - u - v, center + u - v, center + u + v, center - u + v};
  }
};

inline RotatedRect transformRect(const RotatedRect& r, const Transform2D& t) {
  RotatedRect o = r;
  o.center = t.apply(r.center);
  o.angle = r.angle + t.rotation();
  double s = t.scale();
  o.length *= s;
  o.width *= s;
  return o;
}

}  // namespace skv
