#include "skv/runtime/camera.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <random>
#include <stdexcept>
#include <thread>

#include "skv/draw.hpp"
#include "skv/filters.hpp"
#include "skv/io.hpp"

namespace skv::rt {

std::unique_ptr<Camera> createPylonCamera();  // camera_pylon.cpp (SKV_WITH_PYLON)

std::string toString(TriggerMode m) {
  switch (m) {
    case TriggerMode::Software: return "software";
    case TriggerMode::Hardware: return "hardware";
    case TriggerMode::FreeRun: return "freerun";
  }
  return "software";
}
TriggerMode triggerModeFromString(const std::string& s) {
  if (s == "hardware") return TriggerMode::Hardware;
  if (s == "freerun") return TriggerMode::FreeRun;
  return TriggerMode::Software;
}

json CameraConfig::toJson() const {
  return {{"type", type}, {"source", source}, {"trigger", toString(trigger)}, {"triggerLine", triggerLine},
          {"triggerActivation", triggerActivation}, {"exposureUs", exposureUs}, {"gain", gain},
          {"simTriggerIntervalMs", simTriggerIntervalMs}, {"simDefectRate", simDefectRate}};
}
CameraConfig CameraConfig::fromJson(const json& j) {
  CameraConfig c;
  c.type = j.value("type", c.type);
  c.source = j.value("source", c.source);
  c.trigger = triggerModeFromString(j.value("trigger", toString(c.trigger)));
  c.triggerLine = j.value("triggerLine", c.triggerLine);
  c.triggerActivation = j.value("triggerActivation", c.triggerActivation);
  c.exposureUs = j.value("exposureUs", c.exposureUs);
  c.gain = j.value("gain", c.gain);
  c.simTriggerIntervalMs = j.value("simTriggerIntervalMs", c.simTriggerIntervalMs);
  c.simDefectRate = j.value("simDefectRate", c.simDefectRate);
  return c;
}

double runtimeClockMs() {
  static const auto t0 = std::chrono::steady_clock::now();
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

namespace {

// Shared trigger/frame plumbing for the software-only cameras.
class QueuedCamera : public Camera {
 public:
  void open(const CameraConfig& cfg) override {
    cfg_ = cfg;
    open_ = true;
    pending_ = 0;
    lastHw_ = runtimeClockMs();
  }
  void close() override { open_ = false; cv_.notify_all(); }
  bool isOpen() const override { return open_; }
  void executeSoftwareTrigger() override {
    std::lock_guard<std::mutex> l(mu_);
    ++pending_;
    cv_.notify_all();
  }
  std::optional<Frame> grab(int timeoutMs) override {
    if (!open_) throw std::runtime_error("camera is not open");
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    if (cfg_.trigger == TriggerMode::Software) {
      std::unique_lock<std::mutex> l(mu_);
      if (!cv_.wait_until(l, deadline, [&] { return pending_ > 0 || !open_; })) return std::nullopt;
      if (!open_) return std::nullopt;
      --pending_;
    } else {
      // Hardware (simulated pulses) or free-run: produce frames on a fixed period.
      double period = cfg_.trigger == TriggerMode::Hardware ? cfg_.simTriggerIntervalMs : 50.0;
      double due = lastHw_ + period;
      double now = runtimeClockMs();
      if (due - now > timeoutMs) {
        std::this_thread::sleep_until(deadline);
        return std::nullopt;
      }
      if (due > now) std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(due - now));
      lastHw_ = std::max(due, runtimeClockMs() - period);
    }
    Frame f;
    f.image = produce();
    f.frameId = ++frameId_;
    f.timestampMs = runtimeClockMs();
    return f;
  }

 protected:
  virtual ImageU8 produce() = 0;
  CameraConfig cfg_;
  bool open_ = false;
  int64_t frameId_ = 0;

 private:
  std::mutex mu_;
  std::condition_variable cv_;
  int pending_ = 0;
  double lastHw_ = 0;
};

// Simulated camera: an L-shaped bracket with a hole and a slot at a random pose.
// A fraction of parts is defective (slot too wide, hole missing or a scratch).
class SimCamera : public QueuedCamera {
 public:
  std::string description() const override { return "Simulated camera 1024x768 (demo bracket parts)"; }

 protected:
  ImageU8 produce() override {
    std::uniform_real_distribution<double> ux(330, 700), uy(260, 500), ua(-kPi, kPi), u01(0, 1);
    Pose2D pose{ux(rng_), uy(rng_), ua(rng_), 1};
    int defect = u01(rng_) < cfg_.simDefectRate ? 1 + int(u01(rng_) * 3) % 3 : 0;
    double light = 1.0 + 0.1 * (u01(rng_) - 0.5);
    ImageF img(1024, 768, float(55 * light));
    renderBracket(img, pose, float(185 * light), float(55 * light), defect);
    img = gaussianBlur(img, 0.7);
    addNoise(img, 2.5, unsigned(rng_()));
    return toU8(img);
  }

 public:
  // Exposed for the demo job: the bracket at the teach pose (512, 384, 0).
  static void renderBracket(ImageF& img, const Pose2D& pose, float fg, float bg, int defect) {
    auto T = Transform2D::fromPose(pose);
    std::vector<Point2d> outer = {{-90, -70}, {90, -70}, {90, -10}, {-20, -10}, {-20, 70}, {-90, 70}};
    for (auto& p : outer) p = T.apply(p);
    fillPolygon(img, outer, fg);
    if (defect != 2) fillCircle(img, {T.apply({-55, 30}), 16}, bg);
    double slotW = defect == 1 ? 15.5 : 12.0;
    fillRotatedRect(img, {T.apply({40, -40}), 50, slotW, pose.angle}, bg);
    if (defect == 3) fillRotatedRect(img, {T.apply({-55, -35}), 40, 3, pose.angle + 0.6}, bg + 20);
  }

 private:
  std::mt19937 rng_{2024};
};

// Plays back the images of a folder in name order, looping.
class FolderCamera : public QueuedCamera {
 public:
  void open(const CameraConfig& cfg) override {
    files_.clear();
    namespace fs = std::filesystem;
    if (!fs::is_directory(cfg.source)) throw std::runtime_error("folder camera: not a folder: " + cfg.source);
    for (auto& e : fs::directory_iterator(cfg.source)) {
      auto ext = e.path().extension().string();
      std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
      if (ext == ".png" || ext == ".bmp" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga") files_.push_back(e.path().string());
    }
    std::sort(files_.begin(), files_.end());
    if (files_.empty()) throw std::runtime_error("folder camera: no images in " + cfg.source);
    idx_ = 0;
    QueuedCamera::open(cfg);
  }
  std::string description() const override { return "Image folder " + cfg_.source + " (" + std::to_string(files_.size()) + " images)"; }

 protected:
  ImageU8 produce() override {
    auto img = readImage(files_[idx_]);
    idx_ = (idx_ + 1) % files_.size();
    return img;
  }

 private:
  std::vector<std::string> files_;
  size_t idx_ = 0;
};

}  // namespace

std::unique_ptr<Camera> createCamera(const std::string& type) {
  if (type == "sim") return std::make_unique<SimCamera>();
  if (type == "folder") return std::make_unique<FolderCamera>();
  if (type == "pylon") {
    auto c = createPylonCamera();
    if (!c) throw std::runtime_error("this build has no Basler pylon support (rebuild with -DSKV_WITH_PYLON=ON)");
    return c;
  }
  throw std::runtime_error("unknown camera type '" + type + "'");
}

std::vector<std::string> availableCameraTypes() {
  std::vector<std::string> t = {"sim", "folder"};
  if (createPylonCamera()) t.push_back("pylon");
  return t;
}

void renderDemoBracket(ImageF& img, const Pose2D& pose, float fg, float bg, int defect) {
  SimCamera::renderBracket(img, pose, fg, bg, defect);
}

}  // namespace skv::rt
