// SKVision runtime: PLC signal table and the standard handshake shared by every protocol.
//
// PLC -> vision                         vision -> PLC
//   Trigger    (rising edge = inspect)    Ready   idle, online, may trigger
//   ResultAck  (rising edge clears Done)  Busy    acquiring / inspecting
//   ClearError                            Done    results valid (held until ResultAck or next trigger)
//   JobNumber                             Pass, Fail, Error, ErrorCode
//   PartId     (echoed in results)        TriggerCount, ResultCount, Results[32]
//
// Protocol servers (Modbus TCP, OPC UA) only read and write this table; they do
// not know about cameras or jobs.
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "skv/runtime/value.hpp"

namespace skv::rt {

constexpr int kPlcResultSlots = 32;

struct PlcControl {
  bool trigger = false, resultAck = false, clearError = false;
  int jobNumber = 0;
  std::string partId;
};

struct PlcStatus {
  bool online = true, ready = true, busy = false, done = false, pass = false, fail = false, error = false;
  int errorCode = 0;
  int activeJob = 0;
  uint32_t triggerCount = 0;
  int resultCount = 0;
  std::array<double, kPlcResultSlots> results{};
  std::array<std::string, kPlcResultSlots> resultNames{};
  std::string partId;
};

class PlcTable {
 public:
  // Called (outside the lock) on a rising edge of Trigger.
  std::function<void(int jobNumber, const std::string& partId)> onTrigger;
  std::function<void(int jobNumber)> onJobChange;

  // ---- PLC side (protocol servers)
  void writeControl(const PlcControl& c, const std::string& source);
  PlcControl control() const;
  PlcStatus status() const;
  uint64_t version() const;  // increments on every status change

  // ---- vision side (station)
  void setBusy();
  void publishResult(bool pass, bool error, int errorCode, const std::vector<double>& values,
                     const std::vector<std::string>& names, const std::string& partId);
  void setOnline(bool online);
  void setActiveJob(int job);
  void setError(int code);
  json toJson() const;

 private:
  void bump() { ++version_; }
  mutable std::mutex mu_;
  PlcControl ctl_;
  PlcStatus st_;
  uint64_t version_ = 1;
};

}  // namespace skv::rt
