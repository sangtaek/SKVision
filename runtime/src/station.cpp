#include "skv/runtime/station.hpp"

#include <filesystem>
#include <fstream>
#include <regex>

#include "skv/io.hpp"

namespace skv::rt {
namespace fs = std::filesystem;

namespace {
constexpr size_t kHistory = 20;
}

Station::Station(std::string jobsDir) : jobsDir_(std::move(jobsDir)) {
  plc_.onTrigger = [this](int, const std::string& partId) {
    std::lock_guard<std::mutex> l(trigMu_);
    triggers_.push_back({partId, true});
    trigCv_.notify_all();
  };
  plc_.onJobChange = [this](int n) {
    if (n > 0) loadJobNumber(n);
  };
}

Station::~Station() { stop(); }

void Station::start() {
  if (running_) return;
  openCamera();
  running_ = true;
  thread_ = std::thread([this] { acquisitionLoop(); });
}

void Station::stop() {
  if (!running_) return;
  running_ = false;
  trigCv_.notify_all();
  if (thread_.joinable()) thread_.join();
  std::lock_guard<std::mutex> l(camMu_);
  if (cam_) cam_->close();
}

void Station::openCamera() {
  json info;
  {
    std::lock_guard<std::mutex> l(camMu_);
    if (cam_) cam_->close();
    cam_.reset();
    camError_.clear();
    try {
      auto c = createCamera(camCfg_.type);
      c->open(camCfg_);
      cam_ = std::move(c);
    } catch (const std::exception& e) {
      camError_ = e.what();
    }
    info = {{"camera", camCfg_.toJson()}, {"cameraOpen", cam_ && cam_->isOpen()},
            {"cameraDescription", cam_ ? cam_->description() : ""}, {"cameraError", camError_}};
  }
  {
    std::lock_guard<std::mutex> l(resMu_);
    camInfo_ = info;
  }
  emit("status", status());
}

void Station::configureCamera(const CameraConfig& cfg) {
  {
    std::lock_guard<std::mutex> l(camMu_);
    camCfg_ = cfg;
  }
  if (running_) {
    reconfigure_ = true;
    trigCv_.notify_all();
  }
}

CameraConfig Station::cameraConfig() const {
  std::lock_guard<std::mutex> l(camMu_);
  return camCfg_;
}

void Station::setJob(const json& job) {
  engine_.setJob(job);
  emit("job", {{"name", job.value("name", "")}});
}

void Station::saveJob(const std::string& path) const {
  fs::path p(path);
  if (p.has_parent_path()) fs::create_directories(p.parent_path());
  std::ofstream f(path);
  if (!f) throw std::runtime_error("cannot write " + path);
  f << engine_.job().dump(2);
}

void Station::loadJob(const std::string& path) {
  std::ifstream f(path);
  if (!f) throw std::runtime_error("cannot read " + path);
  setJob(json::parse(f));
}

json Station::listJobs() const {
  json out = json::array();
  if (!fs::is_directory(jobsDir_)) return out;
  for (auto& e : fs::directory_iterator(jobsDir_))
    if (e.path().extension() == ".json") out.push_back(e.path().filename().string());
  std::sort(out.begin(), out.end());
  return out;
}

bool Station::loadJobNumber(int n) {
  if (!fs::is_directory(jobsDir_)) return false;
  std::regex re("^0*" + std::to_string(n) + "_.*\\.json$");
  for (auto& e : fs::directory_iterator(jobsDir_)) {
    if (!std::regex_match(e.path().filename().string(), re)) continue;
    try {
      loadJob(e.path().string());
      plc_.setActiveJob(n);
      return true;
    } catch (const std::exception&) {
      plc_.setError(kErrNoJob);
      return false;
    }
  }
  plc_.setError(kErrNoJob);
  return false;
}

void Station::trigger(const std::string& partId) {
  std::lock_guard<std::mutex> l(trigMu_);
  triggers_.push_back({partId, false});
  trigCv_.notify_all();
}

void Station::setOnline(bool online) {
  online_ = online;
  plc_.setOnline(online);
  emit("status", status());
}

void Station::acquisitionLoop() {
  while (running_) {
    if (reconfigure_.exchange(false)) openCamera();
    CameraConfig cfg = cameraConfig();
    bool haveCam;
    {
      std::lock_guard<std::mutex> l(camMu_);
      haveCam = cam_ && cam_->isOpen();
    }
    if (cfg.trigger == TriggerMode::Software || !haveCam) {
      std::unique_lock<std::mutex> l(trigMu_);
      trigCv_.wait_for(l, std::chrono::milliseconds(200), [&] { return !triggers_.empty() || !running_ || reconfigure_; });
      if (triggers_.empty() || !running_) continue;
      auto [partId, fromPlc] = triggers_.front();
      triggers_.pop_front();
      l.unlock();
      if (fromPlc) plc_.setBusy();
      if (!haveCam) {
        if (fromPlc) plc_.setError(kErrCamera);
        emit("error", {{"message", "no camera: " + camError_}});
        continue;
      }
      std::optional<Frame> f;
      try {
        std::lock_guard<std::mutex> cl(camMu_);
        cam_->executeSoftwareTrigger();
        f = cam_->grab(3000);
      } catch (const std::exception& e) {
        if (fromPlc) plc_.setError(kErrCamera);
        emit("error", {{"message", e.what()}});
        continue;
      }
      if (!f) {
        if (fromPlc) plc_.setError(kErrCameraTimeout);
        emit("error", {{"message", "camera timeout"}});
        continue;
      }
      process(std::move(*f), partId, fromPlc, false);
    } else {
      // Hardware trigger or free run: wait for frames from the camera.
      std::optional<Frame> f;
      try {
        std::lock_guard<std::mutex> cl(camMu_);
        f = cam_->grab(200);
      } catch (const std::exception& e) {
        emit("error", {{"message", e.what()}});
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        continue;
      }
      if (!f) continue;
      bool live = cfg.trigger == TriggerMode::FreeRun;
      std::string partId;
      if (!live) {
        plc_.setBusy();
        partId = plc_.control().partId;
      }
      process(std::move(*f), partId, !live, live);
    }
  }
}

void Station::process(Frame frame, const std::string& partId, bool handshake, bool live) {
  Record extra{{"partId", partId}, {"frameId", frame.frameId}};
  JobResult res = engine_.run(frame.image, extra);
  if (handshake) plc_.publishResult(res.pass, res.error, res.error ? kErrJob : 0, res.plcValues, [&] {
    std::vector<std::string> n;
    for (auto& o : res.outputs) n.push_back(o.value("name", ""));
    return n;
  }(), partId);
  json j = res.toJson();
  j["partId"] = partId;
  j["frameId"] = frame.frameId;
  j["timestampMs"] = frame.timestampMs;
  j["imageWidth"] = frame.image.width();
  j["imageHeight"] = frame.image.height();
  j["live"] = live;
  {
    std::lock_guard<std::mutex> l(resMu_);
    lastImage_ = frame.image;
    lastResult_ = j;
    if (!live) {
      (res.error ? errorCount_ : res.pass ? passCount_ : failCount_)++;
      history_.push_back({j, frame.image});
      if (history_.size() > kHistory) history_.pop_front();
    }
    lastTimeMs_ = res.timeMs;
  }
  emit("result", j);
}

JobResult Station::inspect(const ImageU8& img, const std::string& source) {
  Frame f;
  f.image = img;
  f.timestampMs = runtimeClockMs();
  JobResult res = engine_.run(img, {{"partId", source}, {"frameId", 0}});
  json j = res.toJson();
  j["partId"] = source;
  j["frameId"] = 0;
  j["imageWidth"] = img.width();
  j["imageHeight"] = img.height();
  j["live"] = false;
  {
    std::lock_guard<std::mutex> l(resMu_);
    lastImage_ = img;
    lastResult_ = j;
    lastTimeMs_ = res.timeMs;
  }
  emit("result", j);
  return res;
}

std::optional<JobResult> Station::rerun() {
  auto img = lastImage();
  if (!img) return std::nullopt;
  return inspect(*img, "rerun");
}

json Station::trainShapeModel(const std::string& name, const RotatedRect& roi, const json& params) {
  auto img = lastImage();
  if (!img) throw std::runtime_error("no image to train from: acquire or load an image first");
  ShapeModelParams p;
  p.contrast = params.value("contrast", p.contrast);
  p.minContrast = params.value("minContrast", p.minContrast);
  p.angleStart = deg2rad(params.value("angleStart", rad2deg(p.angleStart)));
  p.angleExtent = deg2rad(params.value("angleExtent", rad2deg(p.angleExtent)));
  p.scaleMin = params.value("scaleMin", p.scaleMin);
  p.scaleMax = params.value("scaleMax", p.scaleMax);
  p.numLevels = params.value("numLevels", 0);
  p.polarity = params.value("polarity", "use") == "ignore" ? Polarity::Ignore : Polarity::Use;
  ShapeModel m = skv::trainShapeModel(*img, roi, p);
  engine_.setShapeModel(name, m);
  json pts = json::array();
  for (auto& q : modelContour(m, {m.origin.x, m.origin.y, 0, 1}, 800)) pts.push_back({q.x, q.y});
  return {{"name", name}, {"levels", m.levels.size()}, {"points", m.refinePoints.size()}, {"origin", {m.origin.x, m.origin.y}}, {"contour", pts}};
}

std::optional<ImageU8> Station::lastImage() const {
  std::lock_guard<std::mutex> l(resMu_);
  return lastImage_;
}

void Station::setLastImage(const ImageU8& img) {
  std::lock_guard<std::mutex> l(resMu_);
  lastImage_ = img;
}

std::optional<ImageU8> Station::historyImage(int64_t runId) const {
  std::lock_guard<std::mutex> l(resMu_);
  for (auto& [j, img] : history_)
    if (j.value("runId", int64_t(-1)) == runId) return img;
  return std::nullopt;
}

json Station::lastResult() const {
  std::lock_guard<std::mutex> l(resMu_);
  return lastResult_;
}

json Station::history() const {
  std::lock_guard<std::mutex> l(resMu_);
  json a = json::array();
  for (auto it = history_.rbegin(); it != history_.rend(); ++it) {
    auto& j = it->first;
    a.push_back({{"runId", j["runId"]}, {"pass", j["pass"]}, {"error", j["error"]}, {"timeMs", j["timeMs"]},
                 {"partId", j["partId"]}, {"outputs", j["outputs"]}});
  }
  return a;
}

json Station::status() const {
  json s;
  {
    std::lock_guard<std::mutex> l(resMu_);
    for (auto& [k, v] : camInfo_.items()) s[k] = v;
    s["counts"] = {{"pass", passCount_}, {"fail", failCount_}, {"error", errorCount_}};
    s["lastTimeMs"] = lastTimeMs_;
  }
  s["online"] = bool(online_);
  s["job"] = engine_.job().value("name", "");
  s["plc"] = plc_.toJson();
  return s;
}

int Station::subscribe(Listener l) {
  std::lock_guard<std::mutex> g(lisMu_);
  listeners_[nextListener_] = std::move(l);
  return nextListener_++;
}

void Station::unsubscribe(int id) {
  std::lock_guard<std::mutex> g(lisMu_);
  listeners_.erase(id);
}

void Station::emit(const std::string& ev, const json& data) {
  std::lock_guard<std::mutex> g(lisMu_);
  for (auto& [id, l] : listeners_) l(ev, data);
}

}  // namespace skv::rt
