#include "skv/runtime/value.hpp"

#include <sstream>
#include <stdexcept>

namespace skv::rt {

static const List kEmptyList;
static const Record kEmptyRecord;

const List& Value::list() const { return isList() ? *as<std::shared_ptr<List>>() : kEmptyList; }
const Record& Value::record() const { return isRecord() ? *as<std::shared_ptr<Record>>() : kEmptyRecord; }

double Value::toNumber() const {
  if (auto* d = std::get_if<double>(&v)) return *d;
  if (auto* i = std::get_if<int64_t>(&v)) return double(*i);
  if (auto* b = std::get_if<bool>(&v)) return *b ? 1.0 : 0.0;
  if (auto* s = std::get_if<std::string>(&v)) {
    try { return std::stod(*s); } catch (...) {}
  }
  throw std::runtime_error("expected a number, got " + typeName());
}

bool Value::toBool() const {
  if (isNull()) return false;
  if (auto* b = std::get_if<bool>(&v)) return *b;
  if (auto* d = std::get_if<double>(&v)) return *d != 0;
  if (auto* i = std::get_if<int64_t>(&v)) return *i != 0;
  if (auto* s = std::get_if<std::string>(&v)) return !s->empty();
  if (isList()) return !list().empty();
  return true;
}

std::string Value::typeName() const {
  static const char* names[] = {"null", "bool", "int", "number", "string", "image", "point", "pose", "line", "circle", "transform", "list", "record"};
  return names[v.index()];
}

std::string Value::toString() const {
  if (auto* s = std::get_if<std::string>(&v)) return *s;
  if (auto* d = std::get_if<double>(&v)) {
    std::ostringstream o;
    o.precision(10);
    o << *d;
    return o.str();
  }
  return toJson(*this).dump();
}

Value memberOf(const Value& v, const std::string& n) {
  if (v.isRecord()) {
    auto& r = v.record();
    auto it = r.find(n);
    if (it == r.end()) throw std::runtime_error("no field '" + n + "'");
    return it->second;
  }
  if (v.is<Point2d>()) {
    auto& p = v.as<Point2d>();
    if (n == "x") return p.x;
    if (n == "y") return p.y;
  }
  if (v.is<Pose2D>()) {
    auto& p = v.as<Pose2D>();
    if (n == "x") return p.x;
    if (n == "y") return p.y;
    if (n == "angle") return rad2deg(p.angle);
    if (n == "scale") return p.scale;
  }
  if (v.is<Line2D>()) {
    auto& l = v.as<Line2D>();
    if (n == "x1") return l.p1.x;
    if (n == "y1") return l.p1.y;
    if (n == "x2") return l.p2.x;
    if (n == "y2") return l.p2.y;
    if (n == "angle") return rad2deg(l.angle());
    if (n == "length") return l.length();
    if (n == "mid") return l.mid();
  }
  if (v.is<Circle2D>()) {
    auto& c = v.as<Circle2D>();
    if (n == "x") return c.center.x;
    if (n == "y") return c.center.y;
    if (n == "radius") return c.radius;
    if (n == "diameter") return 2 * c.radius;
    if (n == "center") return c.center;
  }
  if (v.is<ImageU8>()) {
    if (n == "width") return v.as<ImageU8>().width();
    if (n == "height") return v.as<ImageU8>().height();
  }
  if (v.isList() && (n == "length" || n == "count")) return v.list().size();
  if (auto* s = std::get_if<std::string>(&v.v); s && n == "length") return s->size();
  throw std::runtime_error(v.typeName() + " has no member '" + n + "'");
}

json toJson(const Value& v) {
  return std::visit(
      [](const auto& x) -> json {
        using T = std::decay_t<decltype(x)>;
        if constexpr (std::is_same_v<T, std::monostate>) return nullptr;
        else if constexpr (std::is_same_v<T, bool> || std::is_same_v<T, int64_t> || std::is_same_v<T, std::string>) return x;
        else if constexpr (std::is_same_v<T, double>) return std::isfinite(x) ? json(x) : json(nullptr);
        else if constexpr (std::is_same_v<T, ImageU8>) return {{"type", "image"}, {"width", x.width()}, {"height", x.height()}};
        else if constexpr (std::is_same_v<T, Point2d>) return {{"x", x.x}, {"y", x.y}};
        else if constexpr (std::is_same_v<T, Pose2D>) return {{"x", x.x}, {"y", x.y}, {"angle", rad2deg(x.angle)}, {"scale", x.scale}};
        else if constexpr (std::is_same_v<T, Line2D>) return {{"x1", x.p1.x}, {"y1", x.p1.y}, {"x2", x.p2.x}, {"y2", x.p2.y}};
        else if constexpr (std::is_same_v<T, Circle2D>) return {{"x", x.center.x}, {"y", x.center.y}, {"radius", x.radius}};
        else if constexpr (std::is_same_v<T, Transform2D>)
          return {{"type", "transform"}, {"x", x.tx}, {"y", x.ty}, {"angle", rad2deg(x.rotation())}, {"scale", x.scale()}};
        else if constexpr (std::is_same_v<T, std::shared_ptr<List>>) {
          json a = json::array();
          for (auto& e : *x) a.push_back(toJson(e));
          return a;
        } else {
          json o = json::object();
          for (auto& [k, e] : *x) o[k] = toJson(e);
          return o;
        }
      },
      v.v);
}

Value fromJson(const json& j) {
  if (j.is_null()) return {};
  if (j.is_boolean()) return j.get<bool>();
  if (j.is_number_integer()) return j.get<int64_t>();
  if (j.is_number()) return j.get<double>();
  if (j.is_string()) return j.get<std::string>();
  if (j.is_array()) {
    List l;
    for (auto& e : j) l.push_back(fromJson(e));
    return l;
  }
  Record r;
  for (auto& [k, e] : j.items()) r[k] = fromJson(e);
  return r;
}

static double field(const Record& r, const char* k, double def = 0) {
  auto it = r.find(k);
  return it == r.end() ? def : it->second.toNumber();
}

Point2d toPoint(const Value& v) {
  if (v.is<Point2d>()) return v.as<Point2d>();
  if (v.is<Pose2D>()) return {v.as<Pose2D>().x, v.as<Pose2D>().y};
  if (v.is<Circle2D>()) return v.as<Circle2D>().center;
  if (v.isRecord()) return {field(v.record(), "x"), field(v.record(), "y")};
  throw std::runtime_error("expected a point, got " + v.typeName());
}

Pose2D toPose(const Value& v) {
  if (v.is<Pose2D>()) return v.as<Pose2D>();
  if (v.is<Point2d>()) return {v.as<Point2d>().x, v.as<Point2d>().y, 0, 1};
  if (v.isRecord()) {
    auto& r = v.record();
    return {field(r, "x"), field(r, "y"), deg2rad(field(r, "angle")), field(r, "scale", 1)};
  }
  throw std::runtime_error("expected a pose, got " + v.typeName());
}

Line2D toLine(const Value& v) {
  if (v.is<Line2D>()) return v.as<Line2D>();
  if (v.isRecord()) {
    auto& r = v.record();
    return {{field(r, "x1"), field(r, "y1")}, {field(r, "x2"), field(r, "y2")}};
  }
  throw std::runtime_error("expected a line, got " + v.typeName());
}

Circle2D toCircle(const Value& v) {
  if (v.is<Circle2D>()) return v.as<Circle2D>();
  if (v.isRecord()) {
    auto& r = v.record();
    return {{field(r, "x"), field(r, "y")}, field(r, "radius")};
  }
  throw std::runtime_error("expected a circle, got " + v.typeName());
}

RotatedRect toRect(const Value& v) {
  if (v.isRecord()) {
    auto& r = v.record();
    return {{field(r, "cx"), field(r, "cy")}, field(r, "length"), field(r, "width"), deg2rad(field(r, "angle"))};
  }
  throw std::runtime_error("expected a rectangle {cx, cy, length, width, angle}, got " + v.typeName());
}

Transform2D toTransform(const Value& v) {
  if (v.isNull()) return {};
  if (v.is<Transform2D>()) return v.as<Transform2D>();
  if (v.is<Pose2D>()) return Transform2D::fromPose(v.as<Pose2D>());
  throw std::runtime_error("expected a fixture transform, got " + v.typeName());
}

}  // namespace skv::rt
