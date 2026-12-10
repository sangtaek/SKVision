#include "skv/runtime/expr.hpp"

#include <cctype>
#include <cmath>
#include <stdexcept>
#include <vector>

namespace skv::rt {

struct Expression::Node {
  enum Kind { Lit, Var, Unary, Binary, Member, Index, Call, ListLit } kind;
  Value lit;
  std::string name;  // var, member, call, operator
  std::vector<std::shared_ptr<Node>> kids;
};

namespace {
using NodeP = std::shared_ptr<Expression::Node>;
using N = Expression::Node;

struct Tok {
  enum T { Num, Str, Id, Op, End } t;
  std::string s;
  double num = 0;
};

std::vector<Tok> lex(const std::string& s) {
  std::vector<Tok> out;
  size_t i = 0;
  while (i < s.size()) {
    char c = s[i];
    if (std::isspace(static_cast<unsigned char>(c))) { ++i; continue; }
    if (std::isdigit(static_cast<unsigned char>(c)) || (c == '.' && i + 1 < s.size() && std::isdigit(static_cast<unsigned char>(s[i + 1])))) {
      size_t n;
      double v = std::stod(s.substr(i), &n);
      out.push_back({Tok::Num, s.substr(i, n), v});
      i += n;
      continue;
    }
    if (std::isalpha(static_cast<unsigned char>(c)) || c == '_' || c == '$') {
      size_t j = i;
      while (j < s.size() && (std::isalnum(static_cast<unsigned char>(s[j])) || s[j] == '_' || s[j] == '$')) ++j;
      out.push_back({Tok::Id, s.substr(i, j - i)});
      i = j;
      continue;
    }
    if (c == '"' || c == '\'') {
      size_t j = i + 1;
      std::string str;
      while (j < s.size() && s[j] != c) {
        if (s[j] == '\\' && j + 1 < s.size()) ++j;
        str += s[j++];
      }
      if (j >= s.size()) throw std::runtime_error("unterminated string");
      out.push_back({Tok::Str, str});
      i = j + 1;
      continue;
    }
    static const char* two[] = {"&&", "||", "==", "!=", "<=", ">="};
    bool matched = false;
    for (auto* op : two)
      if (s.compare(i, 2, op) == 0) { out.push_back({Tok::Op, op}); i += 2; matched = true; break; }
    if (matched) continue;
    if (std::string("+-*/%<>!()[],.").find(c) != std::string::npos) {
      out.push_back({Tok::Op, std::string(1, c)});
      ++i;
      continue;
    }
    throw std::runtime_error(std::string("unexpected character '") + c + "'");
  }
  out.push_back({Tok::End, ""});
  return out;
}

class Parser {
 public:
  explicit Parser(std::vector<Tok> t) : t_(std::move(t)) {}
  NodeP parse() {
    auto n = orExpr();
    if (peek().t != Tok::End) throw std::runtime_error("unexpected '" + peek().s + "'");
    return n;
  }

 private:
  std::vector<Tok> t_;
  size_t p_ = 0;
  const Tok& peek() const { return t_[p_]; }
  bool isOp(const char* o) const { return peek().t == Tok::Op && peek().s == o; }
  bool isKw(const char* k) const { return peek().t == Tok::Id && peek().s == k; }
  void expect(const char* o) {
    if (!isOp(o)) throw std::runtime_error(std::string("expected '") + o + "'");
    ++p_;
  }
  static NodeP bin(const std::string& op, NodeP a, NodeP b) {
    auto n = std::make_shared<N>();
    n->kind = N::Binary; n->name = op; n->kids = {a, b};
    return n;
  }
  NodeP orExpr() {
    auto a = andExpr();
    while (isOp("||") || isKw("or")) { ++p_; a = bin("||", a, andExpr()); }
    return a;
  }
  NodeP andExpr() {
    auto a = cmpExpr();
    while (isOp("&&") || isKw("and")) { ++p_; a = bin("&&", a, cmpExpr()); }
    return a;
  }
  NodeP cmpExpr() {
    auto a = addExpr();
    for (const char* op : {"==", "!=", "<=", ">=", "<", ">"})
      if (isOp(op)) { ++p_; return bin(op, a, addExpr()); }
    return a;
  }
  NodeP addExpr() {
    auto a = mulExpr();
    while (isOp("+") || isOp("-")) { std::string op = t_[p_++].s; a = bin(op, a, mulExpr()); }
    return a;
  }
  NodeP mulExpr() {
    auto a = unary();
    while (isOp("*") || isOp("/") || isOp("%")) { std::string op = t_[p_++].s; a = bin(op, a, unary()); }
    return a;
  }
  NodeP unary() {
    if (isOp("!") || isOp("-") || isKw("not")) {
      std::string op = t_[p_++].s == "-" ? "-" : "!";
      auto n = std::make_shared<N>();
      n->kind = N::Unary; n->name = op; n->kids = {unary()};
      return n;
    }
    return postfix();
  }
  NodeP postfix() {
    auto a = primary();
    for (;;) {
      if (isOp(".")) {
        ++p_;
        if (peek().t != Tok::Id) throw std::runtime_error("expected a member name after '.'");
        auto n = std::make_shared<N>();
        n->kind = N::Member; n->name = t_[p_++].s; n->kids = {a};
        a = n;
      } else if (isOp("[")) {
        ++p_;
        auto n = std::make_shared<N>();
        n->kind = N::Index; n->kids = {a, orExpr()};
        expect("]");
        a = n;
      } else {
        return a;
      }
    }
  }
  NodeP primary() {
    const Tok& k = peek();
    auto n = std::make_shared<N>();
    if (k.t == Tok::Num) { ++p_; n->kind = N::Lit; n->lit = k.num; return n; }
    if (k.t == Tok::Str) { ++p_; n->kind = N::Lit; n->lit = k.s; return n; }
    if (isOp("(")) { ++p_; auto e = orExpr(); expect(")"); return e; }
    if (isOp("[")) {
      ++p_;
      n->kind = N::ListLit;
      if (!isOp("]")) {
        n->kids.push_back(orExpr());
        while (isOp(",")) { ++p_; n->kids.push_back(orExpr()); }
      }
      expect("]");
      return n;
    }
    if (k.t == Tok::Id) {
      ++p_;
      if (k.s == "true" || k.s == "false") { n->kind = N::Lit; n->lit = (k.s == "true"); return n; }
      if (k.s == "null") { n->kind = N::Lit; return n; }
      if (isOp("(")) {
        ++p_;
        n->kind = N::Call; n->name = k.s;
        if (!isOp(")")) {
          n->kids.push_back(orExpr());
          while (isOp(",")) { ++p_; n->kids.push_back(orExpr()); }
        }
        expect(")");
        return n;
      }
      n->kind = N::Var; n->name = k.s;
      return n;
    }
    throw std::runtime_error(k.t == Tok::End ? "unexpected end of expression" : "unexpected '" + k.s + "'");
  }
};

bool equalValues(const Value& a, const Value& b) {
  if (a.isNumber() && b.isNumber()) return a.toNumber() == b.toNumber();
  if (a.is<std::string>() && b.is<std::string>()) return a.as<std::string>() == b.as<std::string>();
  if (a.isNull() || b.isNull()) return a.isNull() && b.isNull();
  return toJson(a) == toJson(b);
}

Value evalNode(const N& n, const VarLookup& vars) {
  switch (n.kind) {
    case N::Lit: return n.lit;
    case N::Var: {
      const Value* v = vars(n.name);
      if (!v) throw std::runtime_error("unknown variable '" + n.name + "'");
      return *v;
    }
    case N::ListLit: {
      List l;
      for (auto& k : n.kids) l.push_back(evalNode(*k, vars));
      return l;
    }
    case N::Member: return memberOf(evalNode(*n.kids[0], vars), n.name);
    case N::Index: {
      Value c = evalNode(*n.kids[0], vars), i = evalNode(*n.kids[1], vars);
      if (c.isRecord() && i.is<std::string>()) return memberOf(c, i.as<std::string>());
      if (!c.isList()) throw std::runtime_error("cannot index a " + c.typeName());
      double d = i.toNumber();
      auto& l = c.list();
      if (d < 0 || d >= double(l.size())) throw std::runtime_error("index " + i.toString() + " out of range (size " + std::to_string(l.size()) + ")");
      return l[size_t(d)];
    }
    case N::Unary: {
      Value a = evalNode(*n.kids[0], vars);
      if (n.name == "!") return !a.toBool();
      return -a.toNumber();
    }
    case N::Binary: {
      const std::string& op = n.name;
      if (op == "&&") return evalNode(*n.kids[0], vars).toBool() && evalNode(*n.kids[1], vars).toBool();
      if (op == "||") return evalNode(*n.kids[0], vars).toBool() || evalNode(*n.kids[1], vars).toBool();
      Value a = evalNode(*n.kids[0], vars), b = evalNode(*n.kids[1], vars);
      if (op == "==") return equalValues(a, b);
      if (op == "!=") return !equalValues(a, b);
      if (op == "+" && (a.is<std::string>() || b.is<std::string>())) return a.toString() + b.toString();
      if (op == "+" && a.is<Point2d>() && b.is<Point2d>()) return a.as<Point2d>() + b.as<Point2d>();
      if (op == "-" && a.is<Point2d>() && b.is<Point2d>()) return a.as<Point2d>() - b.as<Point2d>();
      if (op == "<" || op == ">" || op == "<=" || op == ">=") {
        if (a.is<std::string>() && b.is<std::string>()) {
          int c = a.as<std::string>().compare(b.as<std::string>());
          return op == "<" ? c < 0 : op == ">" ? c > 0 : op == "<=" ? c <= 0 : c >= 0;
        }
        double x = a.toNumber(), y = b.toNumber();
        return op == "<" ? x < y : op == ">" ? x > y : op == "<=" ? x <= y : x >= y;
      }
      bool ints = a.is<int64_t>() && b.is<int64_t>();
      double x = a.toNumber(), y = b.toNumber();
      if (op == "+") return ints ? Value(a.as<int64_t>() + b.as<int64_t>()) : Value(x + y);
      if (op == "-") return ints ? Value(a.as<int64_t>() - b.as<int64_t>()) : Value(x - y);
      if (op == "*") return ints ? Value(a.as<int64_t>() * b.as<int64_t>()) : Value(x * y);
      if (op == "/") return x / y;
      if (op == "%") return std::fmod(x, y);
      throw std::runtime_error("bad operator " + op);
    }
    case N::Call: {
      const std::string& f = n.name;
      if (f == "if") {
        if (n.kids.size() != 3) throw std::runtime_error("if(cond, a, b) takes 3 arguments");
        return evalNode(*n.kids[0], vars).toBool() ? evalNode(*n.kids[1], vars) : evalNode(*n.kids[2], vars);
      }
      std::vector<Value> a;
      for (auto& k : n.kids) a.push_back(evalNode(*k, vars));
      auto need = [&](size_t c) {
        if (a.size() != c) throw std::runtime_error(f + "() takes " + std::to_string(c) + " argument(s)");
      };
      auto num = [&](size_t i) { return a[i].toNumber(); };
      if (f == "abs") { need(1); return std::abs(num(0)); }
      if (f == "sqrt") { need(1); return std::sqrt(num(0)); }
      if (f == "pow") { need(2); return std::pow(num(0), num(1)); }
      if (f == "round") {
        if (a.size() == 2) { double s = std::pow(10.0, num(1)); return std::round(num(0) * s) / s; }
        need(1); return std::round(num(0));
      }
      if (f == "floor") { need(1); return std::floor(num(0)); }
      if (f == "ceil") { need(1); return std::ceil(num(0)); }
      if (f == "int") { need(1); return int64_t(num(0)); }
      if (f == "str") { need(1); return a[0].toString(); }
      if (f == "sin") { need(1); return std::sin(deg2rad(num(0))); }
      if (f == "cos") { need(1); return std::cos(deg2rad(num(0))); }
      if (f == "tan") { need(1); return std::tan(deg2rad(num(0))); }
      if (f == "atan2") { need(2); return rad2deg(std::atan2(num(0), num(1))); }
      if (f == "min" || f == "max") {
        std::vector<Value> xs = (a.size() == 1 && a[0].isList()) ? a[0].list() : a;
        if (xs.empty()) throw std::runtime_error(f + "() of nothing");
        double r = xs[0].toNumber();
        for (auto& x : xs) r = f == "min" ? std::min(r, x.toNumber()) : std::max(r, x.toNumber());
        return r;
      }
      if (f == "sum" || f == "mean") {
        need(1);
        double s = 0;
        for (auto& x : a[0].list()) s += x.toNumber();
        return f == "sum" ? s : (a[0].list().empty() ? 0.0 : s / a[0].list().size());
      }
      if (f == "len") {
        need(1);
        if (a[0].isList()) return a[0].list().size();
        if (a[0].is<std::string>()) return a[0].as<std::string>().size();
        throw std::runtime_error("len() needs a list or string");
      }
      if (f == "point") { need(2); return Point2d{num(0), num(1)}; }
      if (f == "dist") { need(2); return (toPoint(a[0]) - toPoint(a[1])).norm(); }
      if (f == "append") {
        need(2);
        List l = a[0].isNull() ? List{} : a[0].list();
        l.push_back(a[1]);
        return l;
      }
      throw std::runtime_error("unknown function " + f + "()");
    }
  }
  return {};
}

}  // namespace

Expression::Expression(const std::string& text) : text_(text) {
  try {
    root_ = Parser(lex(text)).parse();
  } catch (const std::exception& e) {
    throw std::runtime_error("expression '" + text + "': " + e.what());
  }
}

Value Expression::eval(const VarLookup& vars) const {
  try {
    return evalNode(*root_, vars);
  } catch (const std::exception& e) {
    throw std::runtime_error("expression '" + text_ + "': " + e.what());
  }
}

Value evaluate(const std::string& text, const VarLookup& vars) { return Expression(text).eval(vars); }

}  // namespace skv::rt
