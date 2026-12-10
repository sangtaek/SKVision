// SKVision runtime: OPC UA server exposing the PLC handshake (open62541).
//
// Address space (namespace "urn:skvision", string node ids):
//   Objects/SKVision/Control  Trigger, ResultAck, ClearError (Boolean), JobNumber (Int32), PartId (String)   read/write
//   Objects/SKVision/Status   Online, Ready, Busy, Done, Pass, Fail, Error (Boolean), ErrorCode, ActiveJob,
//                             ResultCount (Int32), TriggerCount (UInt32), PartId (String)                      read only
//   Objects/SKVision/Results  Values (Double[32]), Names (String[32])                                          read only
// Node ids are "<Folder>.<Name>", e.g. ns=<urn:skvision>;s=Control.Trigger
#pragma once
#include <memory>
#include <string>

#include "skv/runtime/plc.hpp"

namespace skv::rt {

class OpcUaServer {
 public:
  explicit OpcUaServer(PlcTable& table);
  ~OpcUaServer();
  void start(int port = 4840);  // throws if the server cannot start
  void stop();
  bool running() const;
  static bool available();  // false if built without SKV_WITH_OPCUA

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace skv::rt
