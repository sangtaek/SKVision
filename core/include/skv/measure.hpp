// SKVision core: caliper, geometric fitting and measurement.
#pragma once
#include <optional>
#include <vector>

#include "skv/geometry.hpp"
#include "skv/image.hpp"

namespace skv {

// ---------------------------------------------------------------- caliper ---
enum class EdgePolarity { Any, DarkToLight, LightToDark };

struct CaliperParams {
  RotatedRect region;          // `length` runs along the search direction (angle)
  double sigma = 1.0;          // profile smoothing (px)
  double contrast = 10;        // min edge strength (grey levels per px)
  EdgePolarity polarity = EdgePolarity::Any;
  int maxResults = 1;          // edges or pairs to return, strongest first (0 = all)
  // Edge pairs: first edge has `polarity`, second the opposite (Any = either order).
  bool pairs = false;
  double expectedWidth = 0;    // >0 ranks pairs by closeness to this width
};

struct CaliperEdge {
  Point2d point;     // subpixel edge position in the image
  double position;   // signed distance from the region centre along the search direction
  double strength;   // signed derivative (positive = dark to light)
};

struct CaliperPair {
  CaliperEdge first, second;
  double width;
  Point2d center;
  double score;
};

struct CaliperResult {
  std::vector<CaliperEdge> edges;  // strongest first (or pair edges if pairs=true)
  std::vector<CaliperPair> pairs;
  std::vector<double> profile;     // smoothed projection profile, for display
};

CaliperResult runCaliper(const ImageU8& img, const CaliperParams& p);

// ---------------------------------------------------------------- fitting ---
struct LineFit {
  Line2D line;
  double rms = 0;
  std::vector<int> inliers;
};
struct CircleFit {
  Circle2D circle;
  double rms = 0;
  std::vector<int> inliers;
};
struct EllipseFit {
  Ellipse2D ellipse;
  double rms = 0;
};

// Total least squares. With ransacThreshold > 0, outliers are first rejected by RANSAC.
std::optional<LineFit> fitLine(const std::vector<Point2d>& pts, double ransacThreshold = 0);
// Algebraic start + geometric (Gauss-Newton) refinement.
std::optional<CircleFit> fitCircle(const std::vector<Point2d>& pts, double ransacThreshold = 0);
// Direct least-squares ellipse fit (Fitzgibbon / Halir-Flusser).
std::optional<EllipseFit> fitEllipse(const std::vector<Point2d>& pts);

// ----------------------------------------------- caliper-based finders -----
// Like a "find line" tool: `numCalipers` calipers spaced along `segment`,
// each searching perpendicular to it, then a robust line fit through the edges.
struct FindLineParams {
  Line2D segment;
  int numCalipers = 10;
  double searchLength = 30, projectionLength = 10;
  CaliperParams caliper;  // sigma / contrast / polarity are used
  double ransacThreshold = 1.5;
};
struct FindLineResult {
  std::optional<LineFit> fit;
  std::vector<CaliperEdge> edges;
  std::vector<RotatedRect> calipers;
};
FindLineResult findLine(const ImageU8& img, const FindLineParams& p);

// Calipers placed radially around an expected circle, searching outward.
struct FindCircleParams {
  Circle2D expected;
  int numCalipers = 16;
  double searchLength = 30, projectionLength = 10;
  CaliperParams caliper;
  double ransacThreshold = 1.5;
};
struct FindCircleResult {
  std::optional<CircleFit> fit;
  std::vector<CaliperEdge> edges;
  std::vector<RotatedRect> calipers;
};
FindCircleResult findCircle(const ImageU8& img, const FindCircleParams& p);

// ------------------------------------------------------------ measurement ---
double distance(const Point2d& a, const Point2d& b);
double distancePointLine(const Point2d& p, const Line2D& l);           // unsigned, infinite line
double distanceLineLine(const Line2D& a, const Line2D& b);             // mean distance of b's endpoints to a
double angleLineLine(const Line2D& a, const Line2D& b);                // radians in [0, pi/2]
std::optional<Point2d> intersectLines(const Line2D& a, const Line2D& b);

}  // namespace skv
