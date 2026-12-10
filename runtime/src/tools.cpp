// Built-in SKVision tools.
#include <stdexcept>

#include "skv/blob.hpp"
#include "skv/filters.hpp"
#include "skv/io.hpp"
#include "skv/measure.hpp"
#include "skv/runtime/tool.hpp"
#include "skv/shape_match.hpp"

namespace skv::rt {

// ------------------------------------------------------------ infrastructure
json toJson(const ToolDesc& d) {
  json p = json::array(), o = json::array();
  for (auto& x : d.params) {
    json e = {{"name", x.name}, {"type", x.type}, {"default", x.def}, {"description", x.description}};
    if (!x.options.empty()) e["options"] = x.options;
    p.push_back(e);
  }
  for (auto& x : d.outputs) o.push_back({{"name", x.name}, {"type", x.type}, {"description", x.description}});
  return {{"name", d.name}, {"category", d.category}, {"description", d.description}, {"params", p}, {"outputs", o}};
}

const Value& ToolContext::param(const std::string& n) const {
  auto it = params.find(n);
  if (it == params.end()) throw std::runtime_error("missing parameter '" + n + "'");
  return it->second;
}
bool ToolContext::has(const std::string& n) const {
  auto it = params.find(n);
  return it != params.end() && !it->second.isNull();
}
ImageU8 ToolContext::image(const std::string& n) const {
  const Value& v = param(n);
  if (!v.is<ImageU8>()) throw std::runtime_error("parameter '" + n + "' is not an image");
  if (v.as<ImageU8>().empty()) throw std::runtime_error("image is empty");
  return v.as<ImageU8>();
}
Transform2D ToolContext::fixture(const std::string& n) const { return has(n) ? toTransform(param(n)) : Transform2D{}; }

void ToolContext::drawPoints(const std::vector<Point2d>& pts, const std::string& role) {
  json a = json::array();
  for (auto& p : pts) a.push_back({std::round(p.x * 100) / 100, std::round(p.y * 100) / 100});
  draw({{"t", "points"}, {"pts", a}, {"role", role}});
}
void ToolContext::drawLine(const Line2D& l, const std::string& role) {
  draw({{"t", "line"}, {"x1", l.p1.x}, {"y1", l.p1.y}, {"x2", l.p2.x}, {"y2", l.p2.y}, {"role", role}});
}
void ToolContext::drawCircle(const Circle2D& c, const std::string& role) {
  draw({{"t", "circle"}, {"x", c.center.x}, {"y", c.center.y}, {"r", c.radius}, {"role", role}});
}
void ToolContext::drawRect(const RotatedRect& r, const std::string& role) {
  draw({{"t", "rect"}, {"cx", r.center.x}, {"cy", r.center.y}, {"length", r.length}, {"width", r.width},
        {"angle", rad2deg(r.angle)}, {"role", role}});
}
void ToolContext::drawCross(const Point2d& p, double size, double angle, const std::string& role) {
  draw({{"t", "cross"}, {"x", p.x}, {"y", p.y}, {"size", size}, {"angle", rad2deg(angle)}, {"role", role}});
}

ToolRegistry& ToolRegistry::instance() {
  static ToolRegistry* r = [] {
    auto* reg = new ToolRegistry();
    registerBuiltinTools(*reg);
    return reg;
  }();
  return *r;
}
void ToolRegistry::add(std::unique_ptr<Tool> t) { tools_[t->desc().name] = std::move(t); }
const Tool* ToolRegistry::find(const std::string& name) const {
  auto it = tools_.find(name);
  return it == tools_.end() ? nullptr : it->second.get();
}
std::vector<const Tool*> ToolRegistry::all() const {
  std::vector<const Tool*> v;
  for (auto& [k, t] : tools_) v.push_back(t.get());
  return v;
}

// ------------------------------------------------------------------ helpers
namespace {

class LambdaTool : public Tool {
 public:
  LambdaTool(ToolDesc d, std::function<Record(ToolContext&)> f) : d_(std::move(d)), f_(std::move(f)) {}
  const ToolDesc& desc() const override { return d_; }
  Record run(ToolContext& c) const override { return f_(c); }

 private:
  ToolDesc d_;
  std::function<Record(ToolContext&)> f_;
};

const ParamDesc kImage{"image", "image", "=image", "Input image (default: the acquired image)"};
const ParamDesc kFixture{"fixture", "fixture", nullptr, "Optional fixture (e.g. =find.fixture) so the region follows the part"};
const ParamDesc kContrast{"contrast", "number", 10, "Minimum edge strength (grey levels per pixel)"};
const ParamDesc kSigma{"sigma", "number", 1.0, "Smoothing of the edge profile (px)"};
const ParamDesc kPolarity{"polarity", "enum", "any", "Edge direction along the search direction", {"any", "darkToLight", "lightToDark"}};

EdgePolarity polarityOf(const std::string& s) {
  if (s == "darkToLight") return EdgePolarity::DarkToLight;
  if (s == "lightToDark") return EdgePolarity::LightToDark;
  return EdgePolarity::Any;
}

json pointJ(const Point2d& p) { return {p.x, p.y}; }

Line2D applyLine(const Transform2D& t, const Line2D& l) { return {t.apply(l.p1), t.apply(l.p2)}; }

}  // namespace

// ------------------------------------------------------------------- tools
void registerBuiltinTools(ToolRegistry& r) {
  // ---- Image
  r.add(std::make_unique<LambdaTool>(
      ToolDesc{"LoadImage", "Image", "Loads an image file (PNG, BMP, JPEG) as 8-bit grey.",
               {{"path", "string", "", "Image file path"}},
               {{"image", "image", "Loaded image"}, {"width", "int", ""}, {"height", "int", ""}}},
      [](ToolContext& c) {
        ImageU8 img = readImage(c.str("path"));
        return Record{{"image", img}, {"width", img.width()}, {"height", img.height()}, {"found", true}};
      }));

  r.add(std::make_unique<LambdaTool>(
      ToolDesc{"Gaussian", "Image", "Gaussian smoothing.", {kImage, {"sigma", "number", 1.0, "Standard deviation (px)"}},
               {{"image", "image", "Smoothed image"}}},
      [](ToolContext& c) { return Record{{"image", gaussianBlur(c.image(), c.num("sigma"))}}; }));

  // ---- Locate
  r.add(std::make_unique<LambdaTool>(
      ToolDesc{"FindShape", "Locate",
               "Finds a trained shape model with subpixel position, rotation and scale. Outputs a fixture that later tools can use.",
               {kImage,
                {"model", "model", "part", "Name of the trained shape model"},
                {"minScore", "number", 0.6, "Minimum score 0..1"},
                {"maxMatches", "int", 1, "Maximum instances (0 = all)"},
                {"angleStart", "number", nullptr, "Search angle start in degrees (empty = as trained)"},
                {"angleExtent", "number", nullptr, "Search angle range in degrees (empty = as trained)"},
                {"scaleMin", "number", nullptr, "Minimum scale (empty = as trained)"},
                {"scaleMax", "number", nullptr, "Maximum scale (empty = as trained)"},
                {"maxOverlap", "number", 0.5, "Allowed overlap between instances 0..1"},
                {"greediness", "number", 0.8, "0 = most thorough, 1 = fastest"},
                {"searchRegion", "box", nullptr, "Optional search box {x, y, width, height}"}},
               {{"found", "bool", ""}, {"count", "int", ""}, {"score", "number", "Score of the best match"},
                {"x", "number", ""}, {"y", "number", ""}, {"angle", "number", "degrees"}, {"scale", "number", ""},
                {"pose", "pose", ""}, {"fixture", "fixture", "Maps teach-time image coordinates onto the found part"},
                {"poses", "list", ""}, {"scores", "list", ""}, {"fixtures", "list", ""}}},
      [](ToolContext& c) {
        auto model = c.models->shapeModel(c.str("model"));
        ShapeSearchParams sp;
        sp.minScore = c.num("minScore");
        sp.maxMatches = c.integer("maxMatches");
        sp.maxOverlap = c.num("maxOverlap");
        sp.greediness = c.num("greediness");
        if (c.has("angleStart")) sp.angleStart = deg2rad(c.num("angleStart"));
        if (c.has("angleExtent")) sp.angleExtent = deg2rad(c.num("angleExtent"));
        if (c.has("scaleMin")) sp.scaleMin = c.num("scaleMin");
        if (c.has("scaleMax")) sp.scaleMax = c.num("scaleMax");
        if (c.has("searchRegion")) {
          auto& b = c.param("searchRegion").record();
          sp.roiX = int(b.at("x").toNumber()); sp.roiY = int(b.at("y").toNumber());
          sp.roiW = int(b.at("width").toNumber()); sp.roiH = int(b.at("height").toNumber());
          c.drawRect({{sp.roiX + sp.roiW / 2.0, sp.roiY + sp.roiH / 2.0}, double(sp.roiW), double(sp.roiH), 0}, "region");
        }
        ImageU8 img = c.image();
        auto matches = findShapeModel(img, *model, sp);
        Transform2D trainInv = Transform2D::fromPose({model->origin.x, model->origin.y, 0, 1}).inverse();
        List poses, scores, fixtures;
        for (auto& m : matches) {
          poses.push_back(m.pose);
          scores.push_back(m.score);
          fixtures.push_back(Transform2D::fromPose(m.pose) * trainInv);
          c.drawPoints(modelContour(*model, m.pose, 400), "contour");
          c.drawCross({m.pose.x, m.pose.y}, 20, m.pose.angle, "origin");
        }
        Record out{{"found", !matches.empty()}, {"count", matches.size()}, {"poses", poses}, {"scores", scores}, {"fixtures", fixtures}};
        if (!matches.empty()) {
          auto& m = matches[0];
          out["score"] = m.score;
          out["x"] = m.pose.x;
          out["y"] = m.pose.y;
          out["angle"] = rad2deg(m.pose.angle);
          out["scale"] = m.pose.scale;
          out["pose"] = m.pose;
          out["fixture"] = fixtures[0];
        } else {
          out["score"] = 0.0;
        }
        return out;
      }));

  r.add(std::make_unique<LambdaTool>(
      ToolDesc{"Fixture", "Locate", "Builds a fixture from any pose: maps a reference pose onto the given pose.",
               {{"pose", "any", "=find.pose", "Current pose of the part"},
                {"reference", "any", json{{"x", 0}, {"y", 0}, {"angle", 0}}, "Pose of the part when the regions were taught"}},
               {{"fixture", "fixture", ""}}},
      [](ToolContext& c) {
        Pose2D p = toPose(c.param("pose")), ref = toPose(c.param("reference"));
        return Record{{"fixture", Transform2D::fromPose(p) * Transform2D::fromPose(ref).inverse()}, {"found", true}};
      }));

  // ---- Measure
  r.add(std::make_unique<LambdaTool>(
      ToolDesc{"Caliper", "Measure",
               "Finds edges or edge pairs with subpixel accuracy along a rectangle's length.",
               {kImage, kFixture,
                {"region", "rect", json{{"cx", 100}, {"cy", 100}, {"length", 80}, {"width", 20}, {"angle", 0}}, "Search rectangle (length runs along the search direction)"},
                {"mode", "enum", "edge", "Single edges or edge pairs (width)", {"edge", "pair"}},
                kPolarity, kContrast, kSigma,
                {"maxResults", "int", 1, "Edges/pairs to report, strongest first"},
                {"expectedWidth", "number", 0, "Pair mode: prefer pairs close to this width (px)"}},
               {{"found", "bool", ""}, {"count", "int", ""}, {"edge", "point", "Strongest edge"}, {"position", "number", "Edge offset from the region centre"},
                {"edges", "list", ""}, {"width", "number", "Pair mode: width of the best pair"}, {"center", "point", "Pair mode: centre of the best pair"}, {"widths", "list", ""}}},
      [](ToolContext& c) {
        CaliperParams p;
        p.region = transformRect(toRect(c.param("region")), c.fixture());
        p.pairs = c.str("mode") == "pair";
        p.polarity = polarityOf(c.str("polarity"));
        p.contrast = c.num("contrast");
        p.sigma = c.num("sigma");
        p.maxResults = c.integer("maxResults");
        p.expectedWidth = c.num("expectedWidth");
        auto res = runCaliper(c.image(), p);
        c.drawRect(p.region, "region");
        List edges, widths;
        std::vector<Point2d> pts;
        for (auto& e : res.edges) { edges.push_back(e.point); pts.push_back(e.point); }
        for (auto& e : res.edges) {
          Point2d n{-std::sin(p.region.angle), std::cos(p.region.angle)};
          c.drawLine({e.point - n * (p.region.width / 2), e.point + n * (p.region.width / 2)}, "edge");
        }
        Record out{{"edges", edges}};
        if (p.pairs) {
          for (auto& pr : res.pairs) widths.push_back(pr.width);
          out["found"] = !res.pairs.empty();
          out["count"] = res.pairs.size();
          out["widths"] = widths;
          if (!res.pairs.empty()) {
            out["width"] = res.pairs[0].width;
            out["center"] = res.pairs[0].center;
            out["edge"] = res.pairs[0].first.point;
            out["position"] = res.pairs[0].first.position;
          }
        } else {
          out["found"] = !res.edges.empty();
          out["count"] = res.edges.size();
          if (!res.edges.empty()) {
            out["edge"] = res.edges[0].point;
            out["position"] = res.edges[0].position;
            out["strength"] = res.edges[0].strength;
          }
        }
        return out;
      }));

  r.add(std::make_unique<LambdaTool>(
      ToolDesc{"FindLine", "Measure", "Places calipers along a segment and fits a line through the edges (robust to outliers).",
               {kImage, kFixture,
                {"segment", "segment", json{{"x1", 50}, {"y1", 100}, {"x2", 250}, {"y2", 100}}, "Expected line; calipers search across it"},
                {"numCalipers", "int", 10, ""}, {"searchLength", "number", 30, "Caliper length across the line (px)"},
                {"projectionLength", "number", 10, "Caliper width along the line (px)"}, kPolarity, kContrast, kSigma,
                {"ransacThreshold", "number", 1.5, "Outlier distance (px)"}},
               {{"found", "bool", ""}, {"line", "line", ""}, {"angle", "number", "degrees"}, {"rms", "number", "Fit RMS (px)"}, {"edgeCount", "int", ""}}},
      [](ToolContext& c) {
        FindLineParams p;
        p.segment = applyLine(c.fixture(), toLine(c.param("segment")));
        p.numCalipers = c.integer("numCalipers");
        p.searchLength = c.num("searchLength") * c.fixture().scale();
        p.projectionLength = c.num("projectionLength");
        p.caliper.polarity = polarityOf(c.str("polarity"));
        p.caliper.contrast = c.num("contrast");
        p.caliper.sigma = c.num("sigma");
        p.ransacThreshold = c.num("ransacThreshold");
        auto res = findLine(c.image(), p);
        for (auto& r : res.calipers) c.drawRect(r, "region");
        std::vector<Point2d> pts;
        for (auto& e : res.edges) pts.push_back(e.point);
        c.drawPoints(pts, "edge");
        Record out{{"found", bool(res.fit)}, {"edgeCount", res.edges.size()}};
        if (res.fit) {
          c.drawLine(res.fit->line, "result");
          out["line"] = res.fit->line;
          out["angle"] = rad2deg(res.fit->line.angle());
          out["rms"] = res.fit->rms;
        }
        return out;
      }));

  r.add(std::make_unique<LambdaTool>(
      ToolDesc{"FindCircle", "Measure", "Places calipers radially around an expected circle and fits a circle through the edges.",
               {kImage, kFixture,
                {"circle", "circle", json{{"x", 150}, {"y", 150}, {"radius", 50}}, "Expected circle"},
                {"numCalipers", "int", 16, ""}, {"searchLength", "number", 30, "Caliper length across the edge (px)"},
                {"projectionLength", "number", 6, "Caliper width along the edge (px)"},
                {"polarity", "enum", "any", "Edge direction going outward from the centre", {"any", "darkToLight", "lightToDark"}},
                kContrast, kSigma, {"ransacThreshold", "number", 1.5, "Outlier distance (px)"}},
               {{"found", "bool", ""}, {"circle", "circle", ""}, {"x", "number", ""}, {"y", "number", ""}, {"radius", "number", ""},
                {"diameter", "number", ""}, {"rms", "number", ""}, {"edgeCount", "int", ""}}},
      [](ToolContext& c) {
        FindCircleParams p;
        Transform2D f = c.fixture();
        Circle2D e = toCircle(c.param("circle"));
        p.expected = {f.apply(e.center), e.radius * f.scale()};
        p.numCalipers = c.integer("numCalipers");
        p.searchLength = c.num("searchLength");
        p.projectionLength = c.num("projectionLength");
        p.caliper.polarity = polarityOf(c.str("polarity"));
        p.caliper.contrast = c.num("contrast");
        p.caliper.sigma = c.num("sigma");
        p.ransacThreshold = c.num("ransacThreshold");
        auto res = findCircle(c.image(), p);
        for (auto& r : res.calipers) c.drawRect(r, "region");
        std::vector<Point2d> pts;
        for (auto& e2 : res.edges) pts.push_back(e2.point);
        c.drawPoints(pts, "edge");
        Record out{{"found", bool(res.fit)}, {"edgeCount", res.edges.size()}};
        if (res.fit) {
          auto& ci = res.fit->circle;
          c.drawCircle(ci, "result");
          out["circle"] = ci;
          out["x"] = ci.center.x;
          out["y"] = ci.center.y;
          out["radius"] = ci.radius;
          out["diameter"] = 2 * ci.radius;
          out["rms"] = res.fit->rms;
        }
        return out;
      }));

  r.add(std::make_unique<LambdaTool>(
      ToolDesc{"Distance", "Measure", "Distance between two geometries: point-point, point-line or line-line (circles use their centre).",
               {{"a", "any", "", "First point, line or circle (e.g. =cal1.edge)"}, {"b", "any", "", "Second point, line or circle"}},
               {{"distance", "number", "px"}, {"found", "bool", ""}}},
      [](ToolContext& c) {
        const Value &a = c.param("a"), &b = c.param("b");
        double d;
        bool la = a.is<Line2D>(), lb = b.is<Line2D>();
        if (la && lb) d = distanceLineLine(a.as<Line2D>(), b.as<Line2D>());
        else if (la) d = distancePointLine(toPoint(b), a.as<Line2D>());
        else if (lb) d = distancePointLine(toPoint(a), b.as<Line2D>());
        else {
          Point2d p = toPoint(a), q = toPoint(b);
          d = distance(p, q);
          c.drawLine({p, q}, "result");
        }
        return Record{{"distance", d}, {"found", true}};
      }));

  r.add(std::make_unique<LambdaTool>(
      ToolDesc{"Angle", "Measure", "Angle between two lines, 0..90 degrees.",
               {{"a", "line", "", "First line"}, {"b", "line", "", "Second line"}},
               {{"angle", "number", "degrees"}, {"found", "bool", ""}}},
      [](ToolContext& c) {
        return Record{{"angle", rad2deg(angleLineLine(toLine(c.param("a")), toLine(c.param("b"))))}, {"found", true}};
      }));

  r.add(std::make_unique<LambdaTool>(
      ToolDesc{"Intersect", "Measure", "Intersection point of two lines.",
               {{"a", "line", "", "First line"}, {"b", "line", "", "Second line"}},
               {{"found", "bool", ""}, {"point", "point", ""}, {"x", "number", ""}, {"y", "number", ""}}},
      [](ToolContext& c) {
        auto p = intersectLines(toLine(c.param("a")), toLine(c.param("b")));
        if (!p) return Record{{"found", false}};
        c.drawCross(*p, 12, 0, "result");
        return Record{{"found", true}, {"point", *p}, {"x", p->x}, {"y", p->y}};
      }));

  // ---- Inspect
  r.add(std::make_unique<LambdaTool>(
      ToolDesc{"Blob", "Inspect", "Thresholds the image and measures connected regions.",
               {kImage, kFixture,
                {"region", "rect", nullptr, "Optional region; blobs whose centre is outside are ignored"},
                {"threshold", "int", -1, "Grey threshold, -1 = automatic (Otsu)"},
                {"objects", "enum", "light", "Objects are lighter or darker than the background", {"light", "dark"}},
                {"minArea", "number", 20, "px^2"}, {"maxArea", "number", 1e9, "px^2"},
                {"excludeBorder", "bool", false, "Drop blobs touching the image or region border"},
                {"sortBy", "enum", "area", "", {"area", "x", "y"}}},
               {{"found", "bool", "At least one blob"}, {"count", "int", ""}, {"blobs", "list", "Records: area, x, y, width, height, angle, circularity, elongation"},
                {"area", "number", "Largest blob area"}, {"totalArea", "number", ""}, {"threshold", "int", "Threshold used"}}},
      [](ToolContext& c) {
        ImageU8 img = c.image();
        int ox = 0, oy = 0;
        std::optional<RotatedRect> rr;
        if (c.has("region")) {
          rr = transformRect(toRect(c.param("region")), c.fixture());
          c.drawRect(*rr, "region");
          auto cs = rr->corners();
          double x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
          for (auto& p : cs) { x0 = std::min(x0, p.x); y0 = std::min(y0, p.y); x1 = std::max(x1, p.x); y1 = std::max(y1, p.y); }
          int ix0 = std::clamp(int(std::floor(x0)), 0, img.width() - 1), iy0 = std::clamp(int(std::floor(y0)), 0, img.height() - 1);
          int ix1 = std::clamp(int(std::ceil(x1)), 0, img.width() - 1), iy1 = std::clamp(int(std::ceil(y1)), 0, img.height() - 1);
          ImageU8 crop(ix1 - ix0 + 1, iy1 - iy0 + 1);
          double ca = std::cos(rr->angle), sa = std::sin(rr->angle);
          BlobParams tmp;
          bool dark = c.str("objects") == "dark";
          uint8_t bgv = dark ? 255 : 0;
          for (int y = 0; y < crop.height(); ++y)
            for (int x = 0; x < crop.width(); ++x) {
              double dx = x + ix0 - rr->center.x, dy = y + iy0 - rr->center.y;
              double u = dx * ca + dy * sa, v = -dx * sa + dy * ca;
              bool in = std::abs(u) <= rr->length / 2 && std::abs(v) <= rr->width / 2;
              crop.at(x, y) = in ? img.at(x + ix0, y + iy0) : bgv;
            }
          img = crop;
          ox = ix0;
          oy = iy0;
        }
        BlobParams p;
        p.threshold = c.integer("threshold");
        p.darkObjects = c.str("objects") == "dark";
        p.minArea = c.num("minArea");
        p.maxArea = c.num("maxArea");
        p.excludeBorder = c.flag("excludeBorder");
        std::string sb = c.str("sortBy");
        p.sortBy = sb == "x" ? BlobParams::SortBy::X : sb == "y" ? BlobParams::SortBy::Y : BlobParams::SortBy::Area;
        auto res = findBlobs(img, p);
        List blobs;
        double total = 0, largest = 0;
        for (auto& b : res.blobs) {
          Point2d cpt{b.centroid.x + ox, b.centroid.y + oy};
          blobs.push_back(Record{{"area", b.area}, {"x", cpt.x}, {"y", cpt.y}, {"width", b.bw}, {"height", b.bh},
                                 {"angle", rad2deg(b.angle)}, {"circularity", b.circularity}, {"elongation", b.elongation},
                                 {"center", cpt}});
          total += b.area;
          largest = std::max(largest, b.area);
          c.drawRect({{b.bx + ox + b.bw / 2.0 - 0.5, b.by + oy + b.bh / 2.0 - 0.5}, double(b.bw), double(b.bh), 0}, "blob");
          c.drawCross(cpt, 6, 0, "result");
        }
        return Record{{"found", !blobs.empty()}, {"count", blobs.size()}, {"blobs", blobs}, {"area", largest},
                      {"totalArea", total}, {"threshold", res.threshold}};
      }));

  // ---- Logic
  r.add(std::make_unique<LambdaTool>(
      ToolDesc{"Calc", "Logic", "Evaluates an expression, e.g. =abs(cal.width - nominal) < 0.1",
               {{"value", "expr", "=0", "Expression (start with =)"}}, {{"value", "any", "Result"}}},
      [](ToolContext& c) { return Record{{"value", c.param("value")}}; }));
}

}  // namespace skv::rt
