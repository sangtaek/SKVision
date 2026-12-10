// SKVision core: blob (connected-component) analysis.
#pragma once
#include <vector>

#include "skv/geometry.hpp"
#include "skv/image.hpp"

namespace skv {

struct Blob {
  int label = 0;
  double area = 0;
  Point2d centroid;
  int bx = 0, by = 0, bw = 0, bh = 0;  // bounding box
  double perimeter = 0;                // boundary pixel count
  double circularity = 0;              // 4*pi*area / perimeter^2 (1 = disc)
  double angle = 0;                    // major axis orientation (radians)
  double majorAxis = 0, minorAxis = 0; // equivalent ellipse full axes
  double elongation = 0;               // major / minor
  bool touchesBorder = false;
};

struct BlobParams {
  int threshold = -1;       // -1 = Otsu
  bool darkObjects = false; // true: objects are darker than the background
  double minArea = 10, maxArea = 1e12;
  bool excludeBorder = false;
  enum class SortBy { Area, X, Y } sortBy = SortBy::Area;
};

struct BlobResult {
  std::vector<Blob> blobs;
  int threshold = 0;
  Image<int32_t> labels;  // 0 = background
};

BlobResult findBlobs(const ImageU8& img, const BlobParams& p);
// Connected components (8-connectivity) of a binary image (non-zero = foreground).
std::vector<Blob> connectedComponents(const ImageU8& binary, Image<int32_t>* labelsOut = nullptr);

}  // namespace skv
