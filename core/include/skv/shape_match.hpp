// SKVision core: geometric (edge-based) shape matching with subpixel pose.
//
// Training extracts edge points and gradient directions from a template on an
// image pyramid. Search compares the model's gradient directions with the
// image's normalised gradient directions (a similarity measure that is
// invariant to contrast changes and robust to occlusion and clutter), does a
// coarse-to-fine search over position, rotation and scale, and finally refines
// each pose with a robust least-squares fit of model edges to subpixel image
// edges.
#pragma once
#include <string>
#include <vector>

#include "skv/geometry.hpp"
#include "skv/image.hpp"

namespace skv {

enum class Polarity {
  Use,     // edges must have the same light/dark direction as in the model
  Ignore,  // light/dark direction may flip locally (e.g. varying background)
};

struct ShapeModelParams {
  int numLevels = 0;           // 0 = choose automatically
  double contrast = 20;        // min gradient magnitude (grey/px) for model edges
  double minContrast = 8;      // min gradient magnitude used in the search image
  int maxPointsPerLevel = 300; // model points used for the pyramid search
  int maxRefinePoints = 1500;  // model points used for subpixel refinement
  Polarity polarity = Polarity::Use;
  double angleStart = -kPi;    // radians
  double angleExtent = 2 * kPi;
  double scaleMin = 1.0, scaleMax = 1.0;
};

struct ShapeModelPoint {
  float x, y;    // relative to the model origin, in pixels of that level
  float dx, dy;  // unit gradient direction
};

struct ShapeModelLevel {
  std::vector<ShapeModelPoint> points;
  double angleStep = 0;
  double scaleStep = 0;
  double radius = 0;
};

struct ShapeModel {
  ShapeModelParams params;
  std::vector<ShapeModelLevel> levels;        // levels[0] = full resolution
  std::vector<ShapeModelPoint> refinePoints;  // dense level-0 edge points
  Point2d origin;                             // origin in the training image
  double radius = 0;                          // max distance of an edge point from origin
  bool valid() const { return !levels.empty() && !levels[0].points.empty(); }
};

// Trains from the pixels of `img` inside `roi`. The model origin is the ROI centre.
ShapeModel trainShapeModel(const ImageU8& img, const RotatedRect& roi, const ShapeModelParams& params = {});

struct ShapeSearchParams {
  double minScore = 0.6;    // 0..1, fraction of model edges that match
  int maxMatches = 1;       // 0 = all
  double maxOverlap = 0.5;  // 0..1, overlap allowed between found instances
  double greediness = 0.8;  // 0 = safe, 1 = fastest
  bool subpixel = true;
  // Optional override of the trained angle / scale range (NaN = use model's).
  double angleStart = std::nan(""), angleExtent = std::nan("");
  double scaleMin = std::nan(""), scaleMax = std::nan("");
  // Optional search region in the image (width/height 0 = whole image).
  int roiX = 0, roiY = 0, roiW = 0, roiH = 0;
};

struct ShapeMatch {
  Pose2D pose;  // where the model origin lies in the image, its rotation and scale
  double score = 0;
  double rmsError = 0;  // RMS edge distance (px) after subpixel refinement
};

std::vector<ShapeMatch> findShapeModel(const ImageU8& img, const ShapeModel& model, const ShapeSearchParams& params = {});

// Model edge points transformed into the image at `pose` (for display).
std::vector<Point2d> modelContour(const ShapeModel& model, const Pose2D& pose, int maxPoints = 600);

// Compact text (de)serialisation, used by the runtime to store models in job files.
std::string serializeShapeModel(const ShapeModel& model);
ShapeModel deserializeShapeModel(const std::string& text);

}  // namespace skv
