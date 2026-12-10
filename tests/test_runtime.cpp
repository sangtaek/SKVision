#include <gtest/gtest.h>

#include <chrono>
#include <cstring>
#include <thread>

#include "skv/draw.hpp"
#include "skv/filters.hpp"
#include "skv/runtime/demo.hpp"
#include "skv/runtime/expr.hpp"
#include "skv/runtime/job.hpp"
#include "skv/runtime/modbus_server.hpp"
#include "skv/runtime/opcua_server.hpp"
#include "skv/runtime/station.hpp"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using namespace skv;
using namespace skv::rt;

namespace skv::rt {
void renderDemoBracket(ImageF& img, const Pose2D& pose, float fg, float bg, int defect);
}

namespace {
ImageU8 bracketImage(Pose2D pose, int defect = 0) {
  ImageF img(1024, 768, 55.f);
  renderDemoBracket(img, pose, 185.f, 55.f, defect);
  img = gaussianBlur(img, 0.7);
  addNoise(img, 2.5, 99);
  return toU8(img);
}
}  // namespace

TEST(Expression, Basics) {
  Record vars{{"a", 3.0}, {"b", Record{{"x", 2.5}, {"ok", true}}}, {"l", List{1.0, 5.0, 3.0}}, {"p", Pose2D{1, 2, kPi / 2, 1}}};
  auto lookup = [&](const std::string& n) -> const Value* {
    auto it = vars.find(n);
    return it == vars.end() ? nullptr : &it->second;
  };
  EXPECT_DOUBLE_EQ(evaluate("a * 2 + b.x", lookup).toNumber(), 8.5);
  EXPECT_TRUE(evaluate("b.ok && a >= 3 and not (a > 4)", lookup).toBool());
  EXPECT_DOUBLE_EQ(evaluate("max(l)", lookup).toNumber(), 5.0);
  EXPECT_DOUBLE_EQ(evaluate("l[2] + len(l)", lookup).toNumber(), 6.0);
  EXPECT_NEAR(evaluate("p.angle", lookup).toNumber(), 90.0, 1e-9);
  EXPECT_EQ(evaluate("\"id-\" + str(int(a))", lookup).toString(), "id-3");
  EXPECT_DOUBLE_EQ(evaluate("if(a > 1, 10, 20)", lookup).toNumber(), 10.0);
  EXPECT_EQ(evaluate("len(append(l, 7))", lookup).toNumber(), 4.0);
  EXPECT_THROW(evaluate("a +", lookup), std::runtime_error);
  EXPECT_THROW(evaluate("nope + 1", lookup), std::runtime_error);
}

TEST(JobEngine, BranchesAndLoops) {
  JobEngine e;
  json job = {
      {"name", "flow"},
      {"variables", {{"n", 4}, {"total", 0}}},
      {"steps", json::array({
                    {{"id", "c"}, {"tool", "Calc"}, {"params", {{"value", "=n * 2"}}}},
                    {{"id", "loop"}, {"type", "for"}, {"var", "i"}, {"to", "c.value"},
                     {"body", json::array({{{"type", "set"}, {"var", "total"}, {"expr", "total + i"}}})}},
                    {{"id", "w"}, {"type", "while"}, {"condition", "total < 100"},
                     {"body", json::array({{{"type", "set"}, {"var", "total"}, {"expr", "total * 2"}}})}},
                    {{"id", "br"}, {"type", "if"}, {"condition", "total > 100"},
                     {"then", json::array({{{"id", "big"}, {"tool", "Calc"}, {"params", {{"value", "=\"big\""}}}}})},
                     {"else", json::array({{{"type", "fail"}, {"message", "too small"}}})}},
                })},
      {"outputs", json::array({{{"name", "total"}, {"expr", "total"}}, {{"name", "label"}, {"expr", "big.value"}}})},
  };
  e.setJob(job);
  auto r = e.run(ImageU8(4, 4));
  EXPECT_FALSE(r.error) << r.errorMessage;
  EXPECT_TRUE(r.pass);
  // sum 0..7 = 28 -> 56 -> 112
  EXPECT_EQ(r.outputs[0]["value"].get<double>(), 112);
  EXPECT_EQ(r.outputs[1]["value"], "big");

  job["variables"]["n"] = 1;  // sum 0..1 = 1 -> doubles to 128 -> still > 100
  job["steps"][2]["condition"] = "total < 50";  // stops at 64
  e.setJob(job);
  r = e.run(ImageU8(4, 4));
  EXPECT_FALSE(r.pass);
  EXPECT_EQ(r.errorMessage, "too small");
}

TEST(JobEngine, ValidationCatchesMistakes) {
  json bad = {{"steps", json::array({{{"id", "a"}, {"tool", "NoSuchTool"}},
                                     {{"id", "b"}, {"tool", "Calc"}, {"params", {{"value", "=1 +"}}}},
                                     {{"type", "if"}, {"then", json::array()}}})}};
  auto errs = validateJob(bad);
  EXPECT_EQ(errs.size(), 3u);
  JobEngine e;
  EXPECT_THROW(e.setJob(bad), std::runtime_error);
}

TEST(DemoJob, GoodPartPassesDefectsFail) {
  JobEngine e;
  e.setJob(makeDemoJob());
  auto good = e.run(bracketImage({600, 420, 0.8, 1}));
  ASSERT_FALSE(good.error) << good.errorMessage;
  EXPECT_TRUE(good.pass) << good.toJson().dump(1);
  auto out = [&](const JobResult& r, const std::string& n) {
    for (auto& o : r.outputs)
      if (o["name"] == n) return o["value"].is_number() ? o["value"].get<double>() : -1.0;
    return -1.0;
  };
  EXPECT_NEAR(out(good, "x"), 600, 0.05);
  EXPECT_NEAR(out(good, "angle"), rad2deg(0.8), 0.05);
  EXPECT_NEAR(out(good, "slotWidth"), 12.0, 0.1);
  EXPECT_NEAR(out(good, "holeDiameter"), 32.0, 0.15);
  EXPECT_NEAR(out(good, "squareness"), 90.0, 0.2);
  EXPECT_NEAR(out(good, "armWidthMin"), 60.0, 0.1);

  auto wideSlot = e.run(bracketImage({500, 400, -2.0, 1}, 1));
  EXPECT_FALSE(wideSlot.pass);
  EXPECT_NEAR(out(wideSlot, "slotWidth"), 15.5, 0.1);
  EXPECT_FALSE(e.run(bracketImage({450, 350, 2.5, 1}, 2)).pass);  // hole missing
  EXPECT_FALSE(e.run(bracketImage({550, 450, 1.0, 1}, 3)).pass);  // scratch

  ImageU8 empty(1024, 768, 55);
  auto none = e.run(empty);
  EXPECT_FALSE(none.pass);
  EXPECT_EQ(none.errorMessage, "part not found");
}

// ---------------------------------------------------------------- PLC
namespace {
#ifdef _WIN32
using sock_t = SOCKET;
#else
using sock_t = int;
#endif

struct ModbusClient {
  sock_t s;
  uint16_t tid = 0;
  explicit ModbusClient(int port) {
    s = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(uint16_t(port));
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (::connect(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) throw std::runtime_error("connect failed");
  }
  ~ModbusClient() {
#ifdef _WIN32
    closesocket(s);
#else
    ::close(s);
#endif
  }
  std::vector<uint8_t> call(const std::vector<uint8_t>& pdu) {
    std::vector<uint8_t> m = {uint8_t(++tid >> 8), uint8_t(tid), 0, 0, uint8_t((pdu.size() + 1) >> 8), uint8_t(pdu.size() + 1), 1};
    m.insert(m.end(), pdu.begin(), pdu.end());
    ::send(s, reinterpret_cast<const char*>(m.data()), int(m.size()), 0);
    uint8_t hdr[7];
    recvAll(hdr, 7);
    std::vector<uint8_t> resp(size_t((hdr[4] << 8) | hdr[5]) - 1);
    recvAll(resp.data(), resp.size());
    return resp;
  }
  void recvAll(uint8_t* b, size_t n) {
    size_t g = 0;
    while (g < n) {
      int r = ::recv(s, reinterpret_cast<char*>(b + g), int(n - g), 0);
      if (r <= 0) throw std::runtime_error("recv failed");
      g += size_t(r);
    }
  }
  std::vector<uint16_t> read(uint16_t addr, uint16_t n) {
    auto r = call({3, uint8_t(addr >> 8), uint8_t(addr), uint8_t(n >> 8), uint8_t(n)});
    std::vector<uint16_t> v;
    for (int i = 0; i < n; ++i) v.push_back(uint16_t((r[2 + 2 * i] << 8) | r[3 + 2 * i]));
    return v;
  }
  void write(uint16_t addr, uint16_t v) { call({6, uint8_t(addr >> 8), uint8_t(addr), uint8_t(v >> 8), uint8_t(v)}); }
};

bool waitFor(const std::function<bool()>& f, int ms = 5000) {
  auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (std::chrono::steady_clock::now() < end) {
    if (f()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return false;
}
float regFloat(const std::vector<uint16_t>& r, int i) {
  uint32_t u = (uint32_t(r[i]) << 16) | r[i + 1];
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
}  // namespace

TEST(Plc, ModbusHandshakeRunsInspection) {
  Station st("test_jobs_unused");
  st.setJob(makeDemoJob());
  CameraConfig cc;
  cc.type = "sim";
  cc.simDefectRate = 0;
  st.configureCamera(cc);
  st.start();
  ModbusTcpServer mb(st.plc());
  mb.start(0, "127.0.0.1");
  ModbusClient c(mb.port());

  auto status = [&] { return c.read(100, 1)[0]; };
  EXPECT_TRUE(status() & 1);  // ready
  // PLC writes part id "AB12" and raises Trigger.
  c.call({0x10, 0, 2, 0, 2, 4, 'A', 'B', '1', '2'});
  c.write(0, 1);
  ASSERT_TRUE(waitFor([&] { return (status() & 4) != 0; })) << "Done never set";
  auto regs = c.read(100, 74);
  EXPECT_TRUE(regs[0] & 8) << "expected Pass";  // pass bit
  EXPECT_FALSE(regs[0] & 2);                   // not busy
  EXPECT_EQ(regs[4], 1);                       // trigger count low word
  EXPECT_EQ(regs[5], 8);                       // 8 outputs
  EXPECT_NEAR(regFloat(regs, 10 + 2 * 3), 12.0, 0.15);  // slot width is output #3
  EXPECT_EQ(st.plc().status().partId, "AB12");
  // Acknowledge: Done clears; lowering Trigger re-arms.
  c.write(0, 2);
  EXPECT_TRUE(waitFor([&] { return (status() & 4) == 0; }));
  c.write(0, 0);
  c.write(0, 1);
  EXPECT_TRUE(waitFor([&] { return c.read(103, 2)[1] == 2; }));
  // Illegal write to the status area is rejected with exception 2.
  auto ex = c.call({6, 0, 100, 0, 1});
  EXPECT_EQ(ex[0], 0x86);
  EXPECT_EQ(ex[1], 2);
  mb.stop();
  st.stop();
}

#ifdef SKV_TEST_OPCUA
#include <open62541/client_config_default.h>
#include <open62541/client_highlevel.h>

TEST(Plc, OpcUaHandshakeRunsInspection) {
  Station st("test_jobs_unused");
  st.setJob(makeDemoJob());
  CameraConfig cc;
  cc.simDefectRate = 0;
  st.configureCamera(cc);
  st.start();
  OpcUaServer srv(st.plc());
  srv.start(48410);
  UA_Client* cl = UA_Client_new();
  UA_ClientConfig_setDefault(UA_Client_getConfig(cl));
  ASSERT_EQ(UA_Client_connect(cl, "opc.tcp://127.0.0.1:48410"), UA_STATUSCODE_GOOD);
  UA_UInt16 ns = 0;
  UA_String uri = UA_STRING_STATIC("urn:skvision");
  ASSERT_EQ(UA_Client_NamespaceGetIndex(cl, &uri, &ns), UA_STATUSCODE_GOOD);
  auto readBool = [&](const char* id) {
    UA_Variant v;
    UA_Variant_init(&v);
    UA_Client_readValueAttribute(cl, UA_NODEID_STRING(ns, const_cast<char*>(id)), &v);
    bool b = UA_Variant_hasScalarType(&v, &UA_TYPES[UA_TYPES_BOOLEAN]) && *static_cast<UA_Boolean*>(v.data);
    UA_Variant_clear(&v);
    return b;
  };
  auto writeBool = [&](const char* id, bool b) {
    UA_Variant v;
    UA_Boolean x = b;
    UA_Variant_setScalar(&v, &x, &UA_TYPES[UA_TYPES_BOOLEAN]);
    return UA_Client_writeValueAttribute(cl, UA_NODEID_STRING(ns, const_cast<char*>(id)), &v);
  };
  EXPECT_TRUE(readBool("Status.Ready"));
  ASSERT_EQ(writeBool("Control.Trigger", true), UA_STATUSCODE_GOOD);
  ASSERT_TRUE(waitFor([&] { return readBool("Status.Done"); }));
  EXPECT_TRUE(readBool("Status.Pass"));
  UA_Variant v;
  UA_Variant_init(&v);
  UA_Client_readValueAttribute(cl, UA_NODEID_STRING(ns, const_cast<char*>("Results.Values")), &v);
  ASSERT_EQ(v.arrayLength, size_t(kPlcResultSlots));
  EXPECT_NEAR(static_cast<double*>(v.data)[3], 12.0, 0.15);
  UA_Variant_clear(&v);
  // Status nodes are read-only for clients.
  EXPECT_NE(writeBool("Status.Pass", false), UA_STATUSCODE_GOOD);
  writeBool("Control.ResultAck", true);
  EXPECT_TRUE(waitFor([&] { return !readBool("Status.Done"); }));
  UA_Client_disconnect(cl);
  UA_Client_delete(cl);
  srv.stop();
  st.stop();
}
#endif

TEST(Station, HardwareTriggerModeInspectsEveryPulse) {
  Station st("test_jobs_unused");
  st.setJob(makeDemoJob());
  CameraConfig cc;
  cc.trigger = TriggerMode::Hardware;
  cc.simTriggerIntervalMs = 100;  // simulated trigger pulses on Line1
  st.configureCamera(cc);
  std::atomic<int> results{0};
  st.subscribe([&](const std::string& ev, const json&) { if (ev == "result") ++results; });
  st.start();
  EXPECT_TRUE(waitFor([&] { return results >= 3; }, 5000));
  st.stop();
  EXPECT_GE(st.plc().status().triggerCount, 3u);
}
