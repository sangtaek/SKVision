// SKVision runtime: typed values that flow between tools, expressions and the PLC.
#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <variant>
#include <vector>

#include "skv/geometry.hpp"
#include "skv/image.hpp"

namespace skv::rt {

using json = nlohmann::json;
struct Value;
using List = std::vector<Value>;
using Record = std::map<std::string, Value>;

// Angles are radians inside a Value; the runtime shows them in degrees to users
// (expressions, results, PLC) - see memberOf() and toJson().
struct Value {
  using Storage = std::variant<std::monostate, bool, int64_t, double, std::string, ImageU8, Point2d, Pose2D, Line2D,
                               Circle2D, Transform2D, std::shared_ptr<List>, std::shared_ptr<Record>>;
  Storage v;

  Value() = default;
  Value(bool b) : v(b) {}
  Value(int i) : v(int64_t(i)) {}
  Value(int64_t i) : v(i) {}
  Value(size_t i) : v(int64_t(i)) {}
  Value(double d) : v(d) {}
  Value(const char* s) : v(std::string(s)) {}
  Value(std::string s) : v(std::move(s)) {}
  Value(ImageU8 i) : v(std::move(i)) {}
  Value(Point2d p) : v(p) {}
  Value(Pose2D p) : v(p) {}
  Value(Line2D l) : v(l) {}
  Value(Circle2D c) : v(c) {}
  Value(Transform2D t) : v(t) {}
  Value(List l) : v(std::make_shared<List>(std::move(l))) {}
  Value(Record r) : v(std::make_shared<Record>(std::move(r))) {}

  bool isNull() const { return std::holds_alternative<std::monostate>(v); }
  bool isNumber() const { return std::holds_alternative<double>(v) || std::holds_alternative<int64_t>(v) || std::holds_alternative<bool>(v); }
  template <typename T> bool is() const { return std::holds_alternative<T>(v); }
  template <typename T> const T& as() const { return std::get<T>(v); }
  bool isList() const { return std::holds_alternative<std::shared_ptr<List>>(v); }
  bool isRecord() const { return std::holds_alternative<std::shared_ptr<Record>>(v); }
  const List& list() const;
  const Record& record() const;

  double toNumber() const;   // throws if not numeric
  bool toBool() const;       // truthiness
  std::string toString() const;
  std::string typeName() const;
};

// Member access used by expressions: pose.x, pose.angle (deg), line.x1, circle.radius, list.length, record.field.
Value memberOf(const Value& v, const std::string& name);

json toJson(const Value& v);       // images become {"type":"image","width":..,"height":..}
Value fromJson(const json& j);     // objects -> Record, arrays -> List

// Conversions used by tools for structured parameters given as JSON objects or records.
Point2d toPoint(const Value& v);
Pose2D toPose(const Value& v);
Line2D toLine(const Value& v);
Circle2D toCircle(const Value& v);
RotatedRect toRect(const Value& v);  // {cx, cy, length, width, angle(deg)}
Transform2D toTransform(const Value& v);

}  // namespace skv::rt
