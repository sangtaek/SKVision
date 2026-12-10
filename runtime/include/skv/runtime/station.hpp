// SKVision runtime: an inspection station = one camera + one active job + PLC handshake.
#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "skv/runtime/camera.hpp"
#include "skv/runtime/job.hpp"
#include "skv/runtime/plc.hpp"

namespace skv::rt {

enum PlcErrorCode { kErrNone = 0, kErrJob = 1, kErrCameraTimeout = 2, kErrCamera = 3, kErrNoJob = 4 };

class Station {
 public:
  using Listener = std::function<void(const std::string& event, const json& data)>;

  explicit Station(std::string jobsDir = "jobs");
  ~Station();

  void start();  // opens the camera and starts the acquisition thread
  void stop();

  // ---- camera
  void configureCamera(const CameraConfig& cfg);  // reopens; errors are reported in status()
  CameraConfig cameraConfig() const;

  // ---- job
  JobEngine& engine() { return engine_; }
  void setJob(const json& job);
  json job() const { return engine_.job(); }
  void saveJob(const std::string& path) const;
  void loadJob(const std::string& path);
  json listJobs() const;  // files in the jobs folder
  bool loadJobNumber(int n);  // jobs/<n>_*.json, used by PLC job change

  // ---- inspection
  void trigger(const std::string& partId = "");          // asynchronous (software trigger)
  JobResult inspect(const ImageU8& img, const std::string& source);  // synchronous, no PLC handshake
  std::optional<JobResult> rerun();                       // run the job again on the last image
  void setOnline(bool online);
  bool online() const { return online_; }

  // Trains a shape model from the last image.
  json trainShapeModel(const std::string& name, const RotatedRect& roi, const json& params);

  // ---- results
  std::optional<ImageU8> lastImage() const;
  void setLastImage(const ImageU8& img);
  std::optional<ImageU8> historyImage(int64_t runId) const;
  json lastResult() const;
  json history() const;
  json status() const;
  int subscribe(Listener l);
  void unsubscribe(int id);
  PlcTable& plc() { return plc_; }

 private:
  void acquisitionLoop();
  void process(Frame frame, const std::string& partId, bool handshake, bool live);
  void emit(const std::string& ev, const json& data);
  void openCamera();

  std::string jobsDir_;
  JobEngine engine_;
  PlcTable plc_;
  mutable std::mutex camMu_;
  std::unique_ptr<Camera> cam_;
  CameraConfig camCfg_;
  std::string camError_;
  std::atomic<bool> running_{false}, online_{true}, reconfigure_{false};
  std::thread thread_;
  std::mutex trigMu_;
  std::condition_variable trigCv_;
  std::deque<std::pair<std::string, bool>> triggers_;  // partId, fromPlc

  mutable std::mutex resMu_;
  std::optional<ImageU8> lastImage_;
  json lastResult_;
  json camInfo_ = json::object();
  std::deque<std::pair<json, ImageU8>> history_;
  uint64_t passCount_ = 0, failCount_ = 0, errorCount_ = 0;
  double lastTimeMs_ = 0;

  std::mutex lisMu_;
  std::map<int, Listener> listeners_;
  int nextListener_ = 1;
};

}  // namespace skv::rt
