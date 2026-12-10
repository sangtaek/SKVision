// SKVision runtime: expression language for conditions, loop bounds and tool parameters.
//
//   find.found && find.score > 0.8
//   abs(cal.width - nominal) <= tol
//   blobs.blobs[i].area
//
// Operators: || && ! (also and/or/not), == != < <= > >=, + - * / %, unary -, member '.', index '[ ]'.
// Literals: numbers, "strings", true, false, null, [list, ...].
// Functions: abs min max sqrt pow round floor ceil sin cos tan atan2 (degrees), len, int, str,
//            dist(p, q), point(x, y), append(list, v), if(cond, a, b).
#pragma once
#include <functional>
#include <memory>
#include <string>

#include "skv/runtime/value.hpp"

namespace skv::rt {

using VarLookup = std::function<const Value*(const std::string&)>;

class Expression {
 public:
  explicit Expression(const std::string& text);  // throws std::runtime_error on syntax error
  Value eval(const VarLookup& vars) const;
  const std::string& text() const { return text_; }
  struct Node;

 private:
  std::string text_;
  std::shared_ptr<Node> root_;
};

// Convenience: parse and evaluate once.
Value evaluate(const std::string& text, const VarLookup& vars);

}  // namespace skv::rt
