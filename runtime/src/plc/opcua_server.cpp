#include "skv/runtime/opcua_server.hpp"

#include <stdexcept>

#ifndef SKV_WITH_OPCUA

namespace skv::rt {
struct OpcUaServer::Impl {};
OpcUaServer::OpcUaServer(PlcTable&) : impl_(std::make_unique<Impl>()) {}
OpcUaServer::~OpcUaServer() = default;
void OpcUaServer::start(int) { throw std::runtime_error("this build has no OPC UA support (SKV_WITH_OPCUA=OFF)"); }
void OpcUaServer::stop() {}
bool OpcUaServer::running() const { return false; }
bool OpcUaServer::available() { return false; }
}  // namespace skv::rt

#else

#include <open62541/server.h>
#include <open62541/server_config_default.h>

#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <thread>

namespace skv::rt {

struct OpcUaServer::Impl {
  PlcTable& table;
  UA_Server* server = nullptr;
  UA_UInt16 ns = 1;
  volatile UA_Boolean running = false;
  std::thread thread;
  uint64_t lastVersion = 0;
  std::mutex ctlMu;
  PlcControl ctl;  // last values written by clients
  explicit Impl(PlcTable& t) : table(t) {}

  UA_NodeId sid(const std::string& s) { return UA_NODEID_STRING_ALLOC(ns, s.c_str()); }

  void addFolder(const std::string& id, const std::string& name, const UA_NodeId& parent, UA_NodeId* out) {
    UA_ObjectAttributes a = UA_ObjectAttributes_default;
    a.displayName = UA_LOCALIZEDTEXT_ALLOC("en-US", name.c_str());
    UA_NodeId nid = sid(id);
    UA_QualifiedName qn = UA_QUALIFIEDNAME_ALLOC(ns, name.c_str());
    UA_Server_addObjectNode(server, nid, parent, UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES), qn,
                            UA_NODEID_NUMERIC(0, UA_NS0ID_BASEOBJECTTYPE), a, nullptr, out);
    UA_NodeId_clear(&nid);
    UA_QualifiedName_clear(&qn);
    UA_ObjectAttributes_clear(&a);
  }

  void addVar(const std::string& folder, const std::string& name, const UA_Variant& init, bool writable, const UA_NodeId& parent) {
    UA_VariableAttributes a = UA_VariableAttributes_default;
    UA_Variant_copy(&init, &a.value);
    a.dataType = init.type->typeId;
    UA_UInt32 dims[1] = {UA_UInt32(init.arrayLength)};
    if (!UA_Variant_isScalar(&init)) {
      a.valueRank = UA_VALUERANK_ONE_DIMENSION;
      a.arrayDimensionsSize = 1;
      a.arrayDimensions = dims;
    }
    a.displayName = UA_LOCALIZEDTEXT_ALLOC("en-US", name.c_str());
    a.accessLevel = UA_ACCESSLEVELMASK_READ | (writable ? UA_ACCESSLEVELMASK_WRITE : 0);
    a.userAccessLevel = a.accessLevel;
    UA_NodeId nid = sid(folder + "." + name);
    UA_QualifiedName qn = UA_QUALIFIEDNAME_ALLOC(ns, name.c_str());
    UA_Server_addVariableNode(server, nid, parent, UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT), qn,
                              UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE), a, this, nullptr);
    if (writable) {
      UA_ValueCallback cb{};
      cb.onWrite = &Impl::onControlWrite;
      UA_Server_setVariableNode_valueCallback(server, nid, cb);
    }
    UA_NodeId_clear(&nid);
    UA_QualifiedName_clear(&qn);
    a.arrayDimensions = nullptr;  // points to the stack array above
    a.arrayDimensionsSize = 0;
    UA_VariableAttributes_clear(&a);
  }

  template <typename T>
  void addScalar(const std::string& folder, const std::string& name, T v, const UA_DataType* type, bool writable, const UA_NodeId& parent) {
    UA_Variant var;
    UA_Variant_setScalar(&var, &v, type);
    addVar(folder, name, var, writable, parent);
  }

  void addString(const std::string& folder, const std::string& name, bool writable, const UA_NodeId& parent) {
    UA_String s = UA_STRING_ALLOC("");
    UA_Variant var;
    UA_Variant_setScalar(&var, &s, &UA_TYPES[UA_TYPES_STRING]);
    addVar(folder, name, var, writable, parent);
    UA_String_clear(&s);
  }

  static void onControlWrite(UA_Server*, const UA_NodeId*, void*, const UA_NodeId* nodeId, void* nodeContext,
                             const UA_NumericRange*, const UA_DataValue* data) {
    auto* self = static_cast<Impl*>(nodeContext);
    if (!self || !data || !data->hasValue || nodeId->identifierType != UA_NODEIDTYPE_STRING) return;
    std::string id(reinterpret_cast<const char*>(nodeId->identifier.string.data), nodeId->identifier.string.length);
    const UA_Variant& v = data->value;
    PlcControl c;
    {
      std::lock_guard<std::mutex> l(self->ctlMu);
      auto b = [&] { return UA_Variant_hasScalarType(&v, &UA_TYPES[UA_TYPES_BOOLEAN]) && *static_cast<UA_Boolean*>(v.data); };
      if (id == "Control.Trigger") self->ctl.trigger = b();
      else if (id == "Control.ResultAck") self->ctl.resultAck = b();
      else if (id == "Control.ClearError") self->ctl.clearError = b();
      else if (id == "Control.JobNumber" && UA_Variant_hasScalarType(&v, &UA_TYPES[UA_TYPES_INT32])) self->ctl.jobNumber = *static_cast<UA_Int32*>(v.data);
      else if (id == "Control.PartId" && UA_Variant_hasScalarType(&v, &UA_TYPES[UA_TYPES_STRING])) {
        auto* s = static_cast<UA_String*>(v.data);
        self->ctl.partId.assign(reinterpret_cast<const char*>(s->data), s->length);
      }
      c = self->ctl;
    }
    self->table.writeControl(c, "opcua");
  }

  template <typename T>
  void write(const char* id, T v, const UA_DataType* type) {
    UA_Variant var;
    UA_Variant_setScalar(&var, &v, type);
    UA_NodeId nid = sid(id);
    UA_Server_writeValue(server, nid, var);
    UA_NodeId_clear(&nid);
  }

  static void syncStatus(UA_Server*, void* data) {
    auto* self = static_cast<Impl*>(data);
    uint64_t ver = self->table.version();
    if (ver == self->lastVersion) return;
    self->lastVersion = ver;
    PlcStatus s = self->table.status();
    auto B = &UA_TYPES[UA_TYPES_BOOLEAN];
    auto I = &UA_TYPES[UA_TYPES_INT32];
    self->write("Status.Online", UA_Boolean(s.online), B);
    self->write("Status.Ready", UA_Boolean(s.ready), B);
    self->write("Status.Busy", UA_Boolean(s.busy), B);
    self->write("Status.Done", UA_Boolean(s.done), B);
    self->write("Status.Pass", UA_Boolean(s.pass), B);
    self->write("Status.Fail", UA_Boolean(s.fail), B);
    self->write("Status.Error", UA_Boolean(s.error), B);
    self->write("Status.ErrorCode", UA_Int32(s.errorCode), I);
    self->write("Status.ActiveJob", UA_Int32(s.activeJob), I);
    self->write("Status.ResultCount", UA_Int32(s.resultCount), I);
    self->write("Status.TriggerCount", UA_UInt32(s.triggerCount), &UA_TYPES[UA_TYPES_UINT32]);
    UA_String ps = UA_STRING_ALLOC(s.partId.c_str());
    self->write("Status.PartId", ps, &UA_TYPES[UA_TYPES_STRING]);
    UA_String_clear(&ps);
    UA_Variant arr;
    UA_Variant_setArray(&arr, s.results.data(), s.results.size(), &UA_TYPES[UA_TYPES_DOUBLE]);
    UA_NodeId nid = self->sid("Results.Values");
    UA_Server_writeValue(self->server, nid, arr);
    UA_NodeId_clear(&nid);
    UA_String names[kPlcResultSlots];
    for (int i = 0; i < kPlcResultSlots; ++i) names[i] = UA_STRING_ALLOC(s.resultNames[i].c_str());
    UA_Variant_setArray(&arr, names, kPlcResultSlots, &UA_TYPES[UA_TYPES_STRING]);
    nid = self->sid("Results.Names");
    UA_Server_writeValue(self->server, nid, arr);
    UA_NodeId_clear(&nid);
    for (auto& n : names) UA_String_clear(&n);
  }
};

OpcUaServer::OpcUaServer(PlcTable& table) : impl_(std::make_unique<Impl>(table)) {}
OpcUaServer::~OpcUaServer() { stop(); }
bool OpcUaServer::available() { return true; }
bool OpcUaServer::running() const { return impl_->running; }

void OpcUaServer::start(int port) {
  stop();
  auto& d = *impl_;
  d.server = UA_Server_new();
  UA_ServerConfig* cfg = UA_Server_getConfig(d.server);
  UA_ServerConfig_setMinimal(cfg, UA_UInt16(port), nullptr);
  UA_String_clear(&cfg->applicationDescription.applicationUri);
  cfg->applicationDescription.applicationUri = UA_STRING_ALLOC("urn:skvision:runtime");
  UA_LocalizedText_clear(&cfg->applicationDescription.applicationName);
  cfg->applicationDescription.applicationName = UA_LOCALIZEDTEXT_ALLOC("en-US", "SKVision Runtime");
  d.ns = UA_Server_addNamespace(d.server, "urn:skvision");

  UA_NodeId root, ctl, st, res;
  d.addFolder("SKVision", "SKVision", UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER), &root);
  d.addFolder("Control", "Control", root, &ctl);
  d.addFolder("Status", "Status", root, &st);
  d.addFolder("Results", "Results", root, &res);
  auto B = &UA_TYPES[UA_TYPES_BOOLEAN];
  auto I = &UA_TYPES[UA_TYPES_INT32];
  for (auto n : {"Trigger", "ResultAck", "ClearError"}) d.addScalar("Control", n, UA_Boolean(false), B, true, ctl);
  d.addScalar("Control", "JobNumber", UA_Int32(0), I, true, ctl);
  d.addString("Control", "PartId", true, ctl);
  for (auto n : {"Online", "Ready", "Busy", "Done", "Pass", "Fail", "Error"}) d.addScalar("Status", n, UA_Boolean(false), B, false, st);
  for (auto n : {"ErrorCode", "ActiveJob", "ResultCount"}) d.addScalar("Status", n, UA_Int32(0), I, false, st);
  d.addScalar("Status", "TriggerCount", UA_UInt32(0), &UA_TYPES[UA_TYPES_UINT32], false, st);
  d.addString("Status", "PartId", false, st);
  {
    double zeros[kPlcResultSlots] = {};
    UA_Variant v;
    UA_Variant_setArray(&v, zeros, kPlcResultSlots, &UA_TYPES[UA_TYPES_DOUBLE]);
    d.addVar("Results", "Values", v, false, res);
    UA_String empty[kPlcResultSlots];
    for (auto& e : empty) e = UA_STRING_NULL;
    UA_Variant_setArray(&v, empty, kPlcResultSlots, &UA_TYPES[UA_TYPES_STRING]);
    d.addVar("Results", "Names", v, false, res);
  }
  d.ctl = d.table.control();
  d.lastVersion = 0;
  Impl::syncStatus(d.server, &d);
  UA_Server_addRepeatedCallback(d.server, &Impl::syncStatus, &d, 10.0, nullptr);

  if (UA_Server_run_startup(d.server) != UA_STATUSCODE_GOOD) {
    UA_Server_delete(d.server);
    d.server = nullptr;
    throw std::runtime_error("opcua: cannot start server on port " + std::to_string(port));
  }
  d.running = true;
  d.thread = std::thread([&d] {
    while (d.running) UA_Server_run_iterate(d.server, true);
  });
}

void OpcUaServer::stop() {
  auto& d = *impl_;
  if (!d.server) return;
  d.running = false;
  if (d.thread.joinable()) d.thread.join();
  UA_Server_run_shutdown(d.server);
  UA_Server_delete(d.server);
  d.server = nullptr;
}

}  // namespace skv::rt
#endif
