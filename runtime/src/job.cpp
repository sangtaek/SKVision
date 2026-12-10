#include "skv/runtime/job.hpp"

#include <functional>
#include <set>
#include <stdexcept>

#include "skv/runtime/expr.hpp"

namespace skv::rt {

namespace {
constexpr size_t kMaxStepRecords = 400;
constexpr int kDefaultMaxIterations = 1000;

bool isExpr(const json& j) { return j.is_string() && !j.get<std::string>().empty() && j.get<std::string>()[0] == '='; }
std::string exprText(const json& j) { return j.get<std::string>().substr(1); }

double ms(std::chrono::steady_clock::time_point a) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count();
}

void collectIds(const json& steps, std::vector<std::string>& errs, std::set<std::string>& ids, const std::string& where) {
  if (!steps.is_array()) { errs.push_back(where + ": steps must be a list"); return; }
  for (auto& s : steps) {
    if (!s.is_object()) { errs.push_back(where + ": a step must be an object"); continue; }
    std::string id = s.value("id", "");
    std::string type = s.value("type", "tool");
    std::string at = id.empty() ? where : "step '" + id + "'";
    auto checkExpr = [&](const char* key, bool required) {
      if (!s.contains(key)) { if (required) errs.push_back(at + ": missing '" + key + "'"); return; }
      auto& v = s[key];
      if (v.is_string()) {
        std::string t = v.get<std::string>();
        if (!t.empty() && t[0] == '=') t = t.substr(1);
        try { Expression e(t); } catch (const std::exception& e) { errs.push_back(at + ": " + e.what()); }
      }
    };
    if (type == "tool") {
      if (id.empty()) errs.push_back(where + ": tool step without id");
      else if (!ids.insert(id).second) errs.push_back("duplicate step id '" + id + "'");
      std::string tool = s.value("tool", "");
      if (!ToolRegistry::instance().find(tool)) errs.push_back(at + ": unknown tool '" + tool + "'");
      if (s.contains("params") && s["params"].is_object()) {
        std::function<void(const json&, const std::string&)> walk = [&](const json& v, const std::string& path) {
          if (isExpr(v)) {
            try { Expression e(exprText(v)); } catch (const std::exception& e) { errs.push_back(at + "." + path + ": " + e.what()); }
          } else if (v.is_object()) {
            for (auto& [k2, v2] : v.items()) walk(v2, path + "." + k2);
          } else if (v.is_array()) {
            for (auto& v2 : v) walk(v2, path + "[]");
          }
        };
        for (auto& [k, v] : s["params"].items()) walk(v, k);
      }
      checkExpr("pass", false);
    } else if (type == "if") {
      checkExpr("condition", true);
      collectIds(s.value("then", json::array()), errs, ids, at + " then");
      collectIds(s.value("else", json::array()), errs, ids, at + " else");
    } else if (type == "for") {
      checkExpr("from", false);
      checkExpr("to", true);
      if (s.value("var", "").empty()) errs.push_back(at + ": for-loop needs 'var'");
      collectIds(s.value("body", json::array()), errs, ids, at + " body");
    } else if (type == "while") {
      checkExpr("condition", true);
      collectIds(s.value("body", json::array()), errs, ids, at + " body");
    } else if (type == "set") {
      if (s.value("var", "").empty()) errs.push_back(at + ": set needs 'var'");
      checkExpr("expr", true);
    } else if (type == "fail") {
      checkExpr("condition", false);
    } else {
      errs.push_back(at + ": unknown step type '" + type + "'");
    }
  }
}
}  // namespace

std::vector<std::string> validateJob(const json& job) {
  std::vector<std::string> errs;
  if (!job.is_object()) return {"job must be a JSON object"};
  std::set<std::string> ids;
  collectIds(job.value("steps", json::array()), errs, ids, "job");
  if (job.contains("pass") && job["pass"].is_string() && !job["pass"].get<std::string>().empty()) {
    try { Expression e(job["pass"].get<std::string>()); } catch (const std::exception& e) { errs.push_back(std::string("pass: ") + e.what()); }
  }
  for (auto& o : job.value("outputs", json::array())) {
    if (!o.contains("name") || !o.contains("expr")) { errs.push_back("outputs: each needs name and expr"); continue; }
    try { Expression e(o["expr"].get<std::string>()); } catch (const std::exception& e) { errs.push_back("output " + o["name"].get<std::string>() + ": " + e.what()); }
  }
  return errs;
}

json JobResult::toJson(bool includeVars) const {
  json j = {{"runId", runId}, {"pass", pass}, {"error", error}, {"errorMessage", errorMessage}, {"timeMs", timeMs},
            {"steps", steps}, {"graphics", graphics}, {"outputs", outputs}};
  if (includeVars) {
    json v = json::object();
    for (auto& [k, val] : vars) v[k] = rt::toJson(val);
    j["vars"] = v;
  }
  return j;
}

struct JobEngine::State {
  Record vars;
  JobResult* res;
  bool allPass = true;
  bool failed = false;
  std::vector<std::string> failMessages;
  std::string loopPath;  // e.g. "i=2" while inside a loop
  VarLookup lookup() {
    return [this](const std::string& n) -> const Value* {
      auto it = vars.find(n);
      return it == vars.end() ? nullptr : &it->second;
    };
  }
  Value eval(const json& j) {
    if (j.is_number() || j.is_boolean()) return fromJson(j);
    std::string t = j.get<std::string>();
    if (!t.empty() && t[0] == '=') t = t.substr(1);
    return evaluate(t, lookup());
  }
  // Literal JSON, where any string starting with '=' (also nested in objects and
  // lists) is an expression evaluated against the current variables.
  Value resolve(const json& j) {
    if (isExpr(j)) return evaluate(exprText(j), lookup());
    if (j.is_object()) {
      Record r;
      for (auto& [k, v] : j.items()) r[k] = resolve(v);
      return r;
    }
    if (j.is_array()) {
      List l;
      for (auto& v : j) l.push_back(resolve(v));
      return l;
    }
    return fromJson(j);
  }
  void record(json s) {
    if (!loopPath.empty()) s["iteration"] = loopPath;
    if (res->steps.size() < kMaxStepRecords) res->steps.push_back(std::move(s));
  }
};

JobEngine::JobEngine() { job_ = defaultJob(); }

void JobEngine::setJob(const json& job) {
  auto errs = validateJob(job);
  if (!errs.empty()) {
    std::string m = "invalid job:";
    for (auto& e : errs) m += "\n  " + e;
    throw std::runtime_error(m);
  }
  std::lock_guard<std::mutex> l(mu_);
  job_ = job;
  modelCache_.clear();
}

json JobEngine::job() const {
  std::lock_guard<std::mutex> l(mu_);
  return job_;
}

std::shared_ptr<const ShapeModel> JobEngine::shapeModel(const std::string& name) const {
  std::lock_guard<std::mutex> l(mu_);
  auto it = modelCache_.find(name);
  if (it != modelCache_.end()) return it->second;
  if (!job_.contains("models") || !job_.at("models").contains(name))
    throw std::runtime_error("no shape model named '" + name + "' (train one first)");
  auto m = std::make_shared<const ShapeModel>(deserializeShapeModel(job_.at("models").at(name).get<std::string>()));
  modelCache_[name] = m;
  return m;
}

void JobEngine::setShapeModel(const std::string& name, const ShapeModel& m) {
  std::lock_guard<std::mutex> l(mu_);
  job_["models"][name] = serializeShapeModel(m);
  modelCache_[name] = std::make_shared<const ShapeModel>(m);
}

void JobEngine::execBlock(const json& steps, State& st) {
  for (auto& s : steps) execStep(s, st);
}

void JobEngine::execStep(const json& s, State& st) {
  if (!s.value("enabled", true)) return;
  const std::string id = s.value("id", "");
  const std::string type = s.value("type", "tool");
  auto t0 = std::chrono::steady_clock::now();

  if (type == "tool") {
    const Tool* tool = ToolRegistry::instance().find(s.value("tool", ""));
    const ToolDesc& d = tool->desc();
    ToolContext ctx;
    ctx.models = this;
    json stepRec = {{"id", id}, {"tool", d.name}};
    Record out;
    bool pass = false;
    try {
      const json& given = s.contains("params") ? s["params"] : json::object();
      for (auto& p : d.params) {
        const json& v = given.contains(p.name) ? given[p.name] : p.def;
        ctx.params[p.name] = st.resolve(v);
      }
      out = tool->run(ctx);
      st.vars[id] = out;
      if (s.contains("pass") && s["pass"].is_string() && !s["pass"].get<std::string>().empty()) {
        pass = st.eval(s["pass"]).toBool();
      } else {
        auto f = out.find("found");
        pass = f == out.end() ? true : f->second.toBool();
      }
    } catch (const std::exception& e) {
      stepRec["error"] = e.what();
      out["found"] = false;
      out["error"] = std::string(e.what());
      pass = false;
    }
    out["pass"] = pass;
    st.vars[id] = out;
    st.allPass = st.allPass && pass;
    stepRec["pass"] = pass;
    stepRec["ms"] = ms(t0);
    json oj = json::object();
    for (auto& [k, v] : out)
      if (!v.is<ImageU8>()) oj[k] = toJson(v);
    stepRec["outputs"] = oj;
    st.record(stepRec);
    for (auto& g : ctx.graphics) {
      g["step"] = id;
      g["pass"] = pass;
      st.res->graphics.push_back(g);
    }
    return;
  }
  if (type == "if") {
    bool c = st.eval(s["condition"]).toBool();
    st.record({{"id", id}, {"type", "if"}, {"value", c}, {"ms", ms(t0)}});
    execBlock(c ? s.value("then", json::array()) : s.value("else", json::array()), st);
    return;
  }
  if (type == "for") {
    const std::string var = s["var"];
    int64_t from = s.contains("from") ? int64_t(st.eval(s["from"]).toNumber()) : 0;
    int64_t to = int64_t(st.eval(s["to"]).toNumber());
    int64_t step = s.contains("step") ? int64_t(st.eval(s["step"]).toNumber()) : 1;
    if (step == 0) throw std::runtime_error("for-loop '" + id + "': step is 0");
    int maxIt = s.value("maxIterations", 10000);
    int it = 0;
    std::string saved = st.loopPath;
    for (int64_t i = from; step > 0 ? i < to : i > to; i += step) {
      if (++it > maxIt) throw std::runtime_error("for-loop '" + id + "' exceeded maxIterations");
      st.vars[var] = i;
      st.loopPath = saved + (saved.empty() ? "" : ",") + var + "=" + std::to_string(i);
      execBlock(s.value("body", json::array()), st);
    }
    st.loopPath = saved;
    st.record({{"id", id}, {"type", "for"}, {"iterations", it}, {"ms", ms(t0)}});
    return;
  }
  if (type == "while") {
    int maxIt = s.value("maxIterations", kDefaultMaxIterations);
    int it = 0;
    std::string saved = st.loopPath;
    while (st.eval(s["condition"]).toBool()) {
      if (++it > maxIt) throw std::runtime_error("while-loop '" + id + "' exceeded maxIterations");
      st.loopPath = saved + (saved.empty() ? "" : ",") + id + "#" + std::to_string(it - 1);
      execBlock(s.value("body", json::array()), st);
    }
    st.loopPath = saved;
    st.record({{"id", id}, {"type", "while"}, {"iterations", it}, {"ms", ms(t0)}});
    return;
  }
  if (type == "set") {
    std::string var = s["var"];
    st.vars[var] = st.eval(s["expr"]);
    return;
  }
  if (type == "fail") {
    bool c = s.contains("condition") ? st.eval(s["condition"]).toBool() : true;
    if (c) {
      st.failed = true;
      std::string msg = s.value("message", id.empty() ? "fail step" : id);
      st.failMessages.push_back(msg);
      st.record({{"id", id}, {"type", "fail"}, {"message", msg}});
    }
    return;
  }
}

JobResult JobEngine::run(const ImageU8& image, const Record& extraVars) {
  static std::mutex runMu;
  std::lock_guard<std::mutex> runLock(runMu);
  json job = this->job();
  JobResult res;
  res.runId = ++runCounter_;
  auto t0 = std::chrono::steady_clock::now();
  State st;
  st.res = &res;
  const json initVars = job.value("variables", json::object());
  for (auto& [k, v] : initVars.items()) st.vars[k] = fromJson(v);
  for (auto& [k, v] : extraVars) st.vars[k] = v;
  st.vars["image"] = image;
  try {
    execBlock(job.value("steps", json::array()), st);
    std::string passExpr = job.value("pass", "");
    res.pass = passExpr.empty() ? st.allPass : st.eval(passExpr).toBool();
    if (st.failed) res.pass = false;
  } catch (const std::exception& e) {
    res.error = true;
    res.errorMessage = e.what();
    res.pass = false;
  }
  for (auto& o : job.value("outputs", json::array())) {
    std::string name = o.value("name", "");
    Value v;
    try { v = st.eval(o["expr"]); } catch (const std::exception&) { v = Value(); }
    res.outputs.push_back({{"name", name}, {"value", toJson(v)}});
    double num = 0;
    try { if (v.isNumber()) num = v.toNumber(); } catch (...) {}
    res.plcValues.push_back(num);
  }
  if (!st.failMessages.empty() && res.errorMessage.empty()) {
    for (auto& m : st.failMessages) res.errorMessage += (res.errorMessage.empty() ? "" : "; ") + m;
  }
  st.vars.erase("image");
  res.vars = std::move(st.vars);
  res.timeMs = ms(t0);
  return res;
}

json defaultJob() {
  return {{"name", "New job"}, {"variables", json::object()}, {"steps", json::array()}, {"outputs", json::array()},
          {"models", json::object()}, {"pass", ""}};
}

}  // namespace skv::rt
