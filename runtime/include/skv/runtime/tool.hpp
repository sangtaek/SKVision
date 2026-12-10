// SKVision runtime: tool interface and registry.
#pragma once
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "skv/runtime/value.hpp"
#include "skv/shape_match.hpp"

namespace skv::rt {

struct ParamDesc {
  std::string name;
  std::string type;  // number, int, bool, string, enum, image, model, fixture, rect, segment, circle, expr, any
  json def;
  std::string description;
  std::vector<std::string> options;  // for enum
};

struct OutputDesc {
  std::string name, type, description;
};

struct ToolDesc {
  std::string name, category, description;
  std::vector<ParamDesc> params;
  std::vector<OutputDesc> outputs;
};
json toJson(const ToolDesc& d);

class ModelProvider {
 public:
  virtual ~ModelProvider() = default;
  virtual std::shared_ptr<const ShapeModel> shapeModel(const std::string& name) const = 0;
};

// What a tool sees while it runs: its resolved parameters and a graphics sink.
class ToolContext {
 public:
  std::map<std::string, Value> params;
  const ModelProvider* models = nullptr;
  json graphics = json::array();

  const Value& param(const std::string& n) const;
  bool has(const std::string& n) const;
  double num(const std::string& n) const { return param(n).toNumber(); }
  int integer(const std::string& n) const { return int(std::lround(num(n))); }
  bool flag(const std::string& n) const { return param(n).toBool(); }
  std::string str(const std::string& n) const { return param(n).toString(); }
  ImageU8 image(const std::string& n = "image") const;
  Transform2D fixture(const std::string& n = "fixture") const;

  // Graphics in image coordinates; see docs/job-format.md for the item formats.
  void draw(json item) { graphics.push_back(std::move(item)); }
  void drawPoints(const std::vector<Point2d>& pts, const std::string& role = "");
  void drawLine(const Line2D& l, const std::string& role = "");
  void drawCircle(const Circle2D& c, const std::string& role = "");
  void drawRect(const RotatedRect& r, const std::string& role = "");
  void drawCross(const Point2d& p, double size, double angle, const std::string& role = "");
};

class Tool {
 public:
  virtual ~Tool() = default;
  virtual const ToolDesc& desc() const = 0;
  virtual Record run(ToolContext& ctx) const = 0;
};

class ToolRegistry {
 public:
  static ToolRegistry& instance();  // pre-loaded with the built-in tools
  void add(std::unique_ptr<Tool> t);
  const Tool* find(const std::string& name) const;
  std::vector<const Tool*> all() const;

 private:
  std::map<std::string, std::unique_ptr<Tool>> tools_;
};

void registerBuiltinTools(ToolRegistry& r);

}  // namespace skv::rt
