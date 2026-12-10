// SKVision core: anti-aliased rendering of filled shapes. Used to make synthetic
// test images with exactly known geometry and by the simulated camera.
#pragma once
#include <vector>

#include "skv/geometry.hpp"
#include "skv/image.hpp"

namespace skv {

// Each pixel's coverage is estimated with `ss` x `ss` supersampling; the pixel
// becomes value*coverage + old*(1-coverage).
void fillPolygon(ImageF& img, const std::vector<Point2d>& poly, float value, int ss = 8);
void fillEllipse(ImageF& img, const Ellipse2D& e, float value, int ss = 8);
inline void fillCircle(ImageF& img, const Circle2D& c, float value, int ss = 8) {
  fillEllipse(img, {c.center, c.radius, c.radius, 0}, value, ss);
}
void fillRotatedRect(ImageF& img, const RotatedRect& r, float value, int ss = 8);

// Adds zero-mean Gaussian noise with the given standard deviation (deterministic for a seed).
void addNoise(ImageF& img, double sigma, unsigned seed);

}  // namespace skv
