// SKVision runtime service: camera + job engine + PLC servers + web designer.
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "skv/runtime/demo.hpp"
#include "skv/runtime/http_api.hpp"
#include "skv/runtime/modbus_server.hpp"
#include "skv/runtime/opcua_server.hpp"
#include "skv/runtime/station.hpp"

namespace fs = std::filesystem;
using namespace skv::rt;

namespace {
HttpApi* gHttp = nullptr;
void onSignal(int) {
  if (gHttp) gHttp->stop();
}

void usage() {
  std::puts(
      "SKVision runtime 0.1.0\n"
      "usage: skvision [options]\n"
      "  --host ADDR          HTTP bind address (default 127.0.0.1; use 0.0.0.0 to allow other PCs)\n"
      "  --port N             HTTP port for the designer and REST API (default 8080)\n"
      "  --token T            require this bearer token for API calls\n"
      "  --web DIR            designer folder (default: ./designer next to the executable)\n"
      "  --jobs DIR           job folder (default ./jobs); files named <n>_<name>.json are PLC job n\n"
      "  --job FILE           job to load at start (default: jobs/1_*.json, or the built-in demo)\n"
      "  --camera TYPE        sim | folder | pylon (default sim)\n"
      "  --source S           folder path, or camera serial number for pylon\n"
      "  --trigger MODE       software | hardware | freerun (default software)\n"
      "  --trigger-line L     hardware trigger input (default Line1)\n"
      "  --exposure US        exposure time in microseconds\n"
      "  --modbus-port N      Modbus TCP port (default 502, 0 = off)\n"
      "  --opcua-port N       OPC UA port (default 4840, 0 = off)\n");
}
}  // namespace

int main(int argc, char** argv) {
  HttpOptions http;
  CameraConfig cam;
  std::string jobFile;
  int modbusPort = 502, opcuaPort = 4840;
  fs::path exeDir = fs::absolute(argv[0]).parent_path();
  http.webRoot = (exeDir / "designer").string();
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto next = [&]() -> std::string {
      if (i + 1 >= argc) { std::cerr << "missing value for " << a << "\n"; std::exit(2); }
      return argv[++i];
    };
    if (a == "--host") http.host = next();
    else if (a == "--port") http.port = std::stoi(next());
    else if (a == "--token") http.token = next();
    else if (a == "--web") http.webRoot = next();
    else if (a == "--jobs") http.jobsDir = next();
    else if (a == "--job") jobFile = next();
    else if (a == "--camera") cam.type = next();
    else if (a == "--source") cam.source = next();
    else if (a == "--trigger") cam.trigger = triggerModeFromString(next());
    else if (a == "--trigger-line") cam.triggerLine = next();
    else if (a == "--exposure") cam.exposureUs = std::stod(next());
    else if (a == "--modbus-port") modbusPort = std::stoi(next());
    else if (a == "--opcua-port") opcuaPort = std::stoi(next());
    else if (a == "-h" || a == "--help") { usage(); return 0; }
    else { std::cerr << "unknown option " << a << "\n"; usage(); return 2; }
  }
#ifdef SKV_SOURCE_DESIGNER_DIR
  if (!fs::exists(fs::path(http.webRoot) / "index.html")) http.webRoot = SKV_SOURCE_DESIGNER_DIR;
#endif

  Station station(http.jobsDir);
  // First start: write the demo job so there is something to run.
  fs::create_directories(http.jobsDir);
  if (station.listJobs().empty()) {
    std::ofstream(fs::path(http.jobsDir) / "1_bracket_demo.json") << makeDemoJob().dump(2);
  }
  try {
    if (!jobFile.empty()) station.loadJob(jobFile);
    else if (!station.loadJobNumber(1)) station.setJob(makeDemoJob());
  } catch (const std::exception& e) {
    std::cerr << "job: " << e.what() << "\n";
    return 1;
  }
  station.plc().setError(0);
  station.configureCamera(cam);
  station.start();
  if (station.cameraConfig().type == "sim") station.setLastImage(demoTeachImage());

  ModbusTcpServer modbus(station.plc());
  if (modbusPort > 0) {
    try {
      modbus.start(modbusPort);
      std::printf("Modbus TCP server on port %d\n", modbus.port());
    } catch (const std::exception& e) {
      std::fprintf(stderr, "warning: %s\n", e.what());
    }
  }
  OpcUaServer opcua(station.plc());
  if (opcuaPort > 0 && OpcUaServer::available()) {
    try {
      opcua.start(opcuaPort);
      std::printf("OPC UA server on opc.tcp://<this-pc>:%d (namespace urn:skvision)\n", opcuaPort);
    } catch (const std::exception& e) {
      std::fprintf(stderr, "warning: %s\n", e.what());
    }
  }

  HttpApi api(station, http);
  gHttp = &api;
  std::signal(SIGINT, onSignal);
  std::signal(SIGTERM, onSignal);
  std::printf("SKVision designer: http://%s:%d/  (camera: %s, trigger: %s)\n",
              http.host == "0.0.0.0" ? "localhost" : http.host.c_str(), http.port, cam.type.c_str(), toString(cam.trigger).c_str());
  std::fflush(stdout);
  try {
    api.run();
  } catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
  }
  opcua.stop();
  modbus.stop();
  station.stop();
  return 0;
}
