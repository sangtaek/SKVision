// SKVision runtime: camera abstraction.
#pragma once
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "skv/runtime/value.hpp"

namespace skv::rt {

enum class TriggerMode {
  Software,  // the runtime triggers (REST, PLC handshake, designer)
  Hardware,  // an electrical trigger on the camera's input line starts each exposure
  FreeRun,   // continuous acquisition (live view)
};
std::string toString(TriggerMode m);
TriggerMode triggerModeFromString(const std::string& s);

struct CameraConfig {
  std::string type = "sim";    // sim | folder | pylon
  std::string source;          // folder path, or camera serial number ("" = first camera)
  TriggerMode trigger = TriggerMode::Software;
  std::string triggerLine = "Line1";
  std::string triggerActivation = "RisingEdge";
  double exposureUs = 5000;
  double gain = 0;
  // Simulator only: interval of simulated hardware trigger pulses, and the defect rate.
  double simTriggerIntervalMs = 1000;
  double simDefectRate = 0.25;
  json toJson() const;
  static CameraConfig fromJson(const json& j);
};

struct Frame {
  ImageU8 image;
  int64_t frameId = 0;
  double timestampMs = 0;  // since runtime start
};

class Camera {
 public:
  virtual ~Camera() = default;
  virtual void open(const CameraConfig& cfg) = 0;
  virtual void close() = 0;
  virtual bool isOpen() const = 0;
  // Fires a software trigger (Software mode only).
  virtual void executeSoftwareTrigger() = 0;
  // Waits for the next frame. Returns nullopt on timeout.
  virtual std::optional<Frame> grab(int timeoutMs) = 0;
  virtual std::string description() const = 0;
};

std::unique_ptr<Camera> createCamera(const std::string& type);
std::vector<std::string> availableCameraTypes();
double runtimeClockMs();

}  // namespace skv::rt
