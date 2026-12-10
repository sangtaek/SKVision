#include "skv/runtime/plc.hpp"

namespace skv::rt {

void PlcTable::writeControl(const PlcControl& c, const std::string& /*source*/) {
  bool fire = false, jobChanged = false;
  int job = 0;
  std::string part;
  {
    std::lock_guard<std::mutex> l(mu_);
    bool trigEdge = c.trigger && !ctl_.trigger;
    bool ackEdge = c.resultAck && !ctl_.resultAck;
    bool clrEdge = c.clearError && !ctl_.clearError;
    jobChanged = c.jobNumber != ctl_.jobNumber;
    ctl_ = c;
    if (ackEdge && st_.done) { st_.done = false; bump(); }
    if (clrEdge && st_.error) { st_.error = false; st_.errorCode = 0; st_.ready = st_.online && !st_.busy; bump(); }
    if (trigEdge && st_.online && !st_.busy) {
      st_.done = false;
      fire = true;
      job = c.jobNumber;
      part = c.partId;
      bump();
    }
  }
  if (jobChanged && onJobChange) onJobChange(c.jobNumber);
  if (fire && onTrigger) onTrigger(job, part);
}

PlcControl PlcTable::control() const { std::lock_guard<std::mutex> l(mu_); return ctl_; }
PlcStatus PlcTable::status() const { std::lock_guard<std::mutex> l(mu_); return st_; }
uint64_t PlcTable::version() const { std::lock_guard<std::mutex> l(mu_); return version_; }

void PlcTable::setBusy() {
  std::lock_guard<std::mutex> l(mu_);
  st_.busy = true;
  st_.ready = false;
  st_.done = false;
  ++st_.triggerCount;
  bump();
}

void PlcTable::publishResult(bool pass, bool error, int errorCode, const std::vector<double>& values,
                             const std::vector<std::string>& names, const std::string& partId) {
  std::lock_guard<std::mutex> l(mu_);
  st_.results.fill(0);
  for (auto& n : st_.resultNames) n.clear();
  st_.resultCount = int(std::min<size_t>(values.size(), kPlcResultSlots));
  for (int i = 0; i < st_.resultCount; ++i) {
    st_.results[i] = values[i];
    if (size_t(i) < names.size()) st_.resultNames[i] = names[i];
  }
  st_.pass = pass && !error;
  st_.fail = !st_.pass;
  st_.error = error;
  st_.errorCode = error ? (errorCode ? errorCode : 1) : 0;
  st_.partId = partId;
  st_.busy = false;
  st_.done = true;
  st_.ready = st_.online;
  bump();
}

void PlcTable::setOnline(bool online) {
  std::lock_guard<std::mutex> l(mu_);
  st_.online = online;
  st_.ready = online && !st_.busy;
  bump();
}

void PlcTable::setActiveJob(int job) {
  std::lock_guard<std::mutex> l(mu_);
  st_.activeJob = job;
  bump();
}

void PlcTable::setError(int code) {
  std::lock_guard<std::mutex> l(mu_);
  st_.error = code != 0;
  st_.errorCode = code;
  st_.busy = false;
  st_.ready = st_.online;
  bump();
}

json PlcTable::toJson() const {
  std::lock_guard<std::mutex> l(mu_);
  json res = json::array();
  for (int i = 0; i < st_.resultCount; ++i) res.push_back({{"name", st_.resultNames[i]}, {"value", st_.results[i]}});
  return {{"control", {{"trigger", ctl_.trigger}, {"resultAck", ctl_.resultAck}, {"clearError", ctl_.clearError},
                       {"jobNumber", ctl_.jobNumber}, {"partId", ctl_.partId}}},
          {"status", {{"online", st_.online}, {"ready", st_.ready}, {"busy", st_.busy}, {"done", st_.done}, {"pass", st_.pass},
                      {"fail", st_.fail}, {"error", st_.error}, {"errorCode", st_.errorCode}, {"activeJob", st_.activeJob},
                      {"triggerCount", st_.triggerCount}, {"resultCount", st_.resultCount}, {"partId", st_.partId}}},
          {"results", res}};
}

}  // namespace skv::rt
