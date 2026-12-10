// Synthetic scenes with exactly known geometry for accuracy tests.
#pragma once
#include "skv/draw.hpp"
#include "skv/filters.hpp"

namespace skvtest {
using namespace skv;

// An L-shaped bracket with a round hole and a slot, origin at (0,0), ~180 x 140 px.
inline void renderPart(ImageF& img, const Pose2D& pose, float fg = 190.f, float bg = 60.f) {
  auto T = Transform2D::fromPose(pose);
  std::vector<Point2d> outer = {{-90, -70}, {90, -70}, {90, -10}, {-20, -10}, {-20, 70}, {-90, 70}};
  for (auto& p : outer) p = T.apply(p);
  fillPolygon(img, outer, fg);
  fillCircle(img, {T.apply({-55, 30}), 16 * pose.scale}, bg);
  RotatedRect slot{T.apply({40, -40}), 50 * pose.scale, 12 * pose.scale, pose.angle};
  fillRotatedRect(img, slot, bg);
}

inline ImageU8 makeScene(int w, int h, const std::vector<Pose2D>& poses, double noise, unsigned seed) {
  ImageF img(w, h, 60.f);
  for (auto& p : poses) renderPart(img, p);
  img = gaussianBlur(img, 0.6);
  addNoise(img, noise, seed);
  return toU8(img);
}

}  // namespace skvtest
