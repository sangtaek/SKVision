// SKVision runtime: inspection jobs and the job engine.
//
// A job is a JSON document (see docs/job-format.md): a list of steps where a
// step is a tool call or a control-flow block (if/else, for, while, set, fail).
// Tools write their outputs into a record named after the step id, so later
// steps and conditions can use expressions such as `find.score > 0.8`.
#pragma once
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "skv/runtime/tool.hpp"
#include "skv/runtime/value.hpp"

namespace skv::rt {

struct JobResult {
  int64_t runId = 0;
  bool pass = false;
  bool error = false;
  std::string errorMessage;
  double timeMs = 0;
  json steps = json::array();     // per executed step: id, tool/type, pass, ms, outputs, error
  json graphics = json::array();  // overlay items, each tagged with step and pass
  json outputs = json::array();   // [{name, value}] as defined by the job's "outputs"
  std::vector<double> plcValues;  // numeric outputs in order, for PLC result registers
  Record vars;                    // all variables after the run
  json toJson(bool includeVars = false) const;
};

// Returns a list of human-readable problems (empty = valid).
std::vector<std::string> validateJob(const json& job);

class JobEngine : public ModelProvider {
 public:
  JobEngine();
  void setJob(const json& job);  // throws if invalid
  json job() const;

  // Runs the job on `image` (available to tools as variable `image`).
  JobResult run(const ImageU8& image, const Record& extraVars = {});

  // Shape models stored inside the job under "models".
  std::shared_ptr<const ShapeModel> shapeModel(const std::string& name) const override;
  void setShapeModel(const std::string& name, const ShapeModel& m);

 private:
  struct State;
  void execBlock(const json& steps, State& st);
  void execStep(const json& step, State& st);
  mutable std::mutex mu_;
  json job_;
  mutable std::map<std::string, std::shared_ptr<const ShapeModel>> modelCache_;
  int64_t runCounter_ = 0;
};

json defaultJob();

}  // namespace skv::rt
