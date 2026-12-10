// Basler pylon camera backend (USB3 Vision and GigE Vision via the pylon SDK).
// Built only with -DSKV_WITH_PYLON=ON; the pylon SDK (free from Basler) must be installed.
#include <memory>

#include "skv/runtime/camera.hpp"

#ifndef SKV_WITH_PYLON
namespace skv::rt {
std::unique_ptr<Camera> createPylonCamera() { return nullptr; }
}  // namespace skv::rt
#else

#include <pylon/BaslerUniversalInstantCamera.h>
#include <pylon/PylonIncludes.h>

#include <cstring>
#include <stdexcept>

namespace skv::rt {
namespace {

class PylonCamera : public Camera {
 public:
  PylonCamera() { Pylon::PylonInitialize(); }
  ~PylonCamera() override {
    close();
    Pylon::PylonTerminate();
  }

  void open(const CameraConfig& cfg) override {
    close();
    cfg_ = cfg;
    try {
      auto& tl = Pylon::CTlFactory::GetInstance();
      if (cfg.source.empty()) {
        cam_.Attach(tl.CreateFirstDevice());
      } else {
        Pylon::CDeviceInfo info;
        info.SetSerialNumber(cfg.source.c_str());
        cam_.Attach(tl.CreateDevice(info));
      }
      cam_.Open();
      if (cam_.PixelFormat.IsWritable() && cam_.PixelFormat.CanSetValue("Mono8")) cam_.PixelFormat.SetValue("Mono8");
      if (!cam_.ExposureTime.TrySetValue(cfg.exposureUs)) cam_.ExposureTimeAbs.TrySetValue(cfg.exposureUs);
      if (cfg.gain > 0 && !cam_.Gain.TrySetValue(cfg.gain)) cam_.GainRaw.TrySetValue(int64_t(cfg.gain));
      cam_.TriggerSelector.TrySetValue("FrameStart");
      if (cfg.trigger == TriggerMode::FreeRun) {
        cam_.TriggerMode.SetValue("Off");
      } else {
        cam_.TriggerMode.SetValue("On");
        if (cfg.trigger == TriggerMode::Software) {
          cam_.TriggerSource.SetValue("Software");
        } else {
          cam_.TriggerSource.SetValue(cfg.triggerLine.c_str());
          cam_.TriggerActivation.TrySetValue(cfg.triggerActivation.c_str());
          // Make the line an input where the camera has configurable lines.
          if (cam_.LineSelector.TrySetValue(cfg.triggerLine.c_str())) cam_.LineMode.TrySetValue("Input");
        }
      }
      cam_.StartGrabbing(Pylon::GrabStrategy_OneByOne);
      desc_ = std::string(cam_.GetDeviceInfo().GetModelName().c_str()) + " (" + cam_.GetDeviceInfo().GetSerialNumber().c_str() + ")";
    } catch (const Pylon::GenericException& e) {
      close();
      throw std::runtime_error(std::string("pylon: ") + e.GetDescription());
    }
  }

  void close() override {
    try {
      if (cam_.IsGrabbing()) cam_.StopGrabbing();
      if (cam_.IsOpen()) cam_.Close();
      if (cam_.IsPylonDeviceAttached()) cam_.DestroyDevice();
    } catch (...) {
    }
  }

  bool isOpen() const override { return cam_.IsOpen(); }

  void executeSoftwareTrigger() override {
    if (cfg_.trigger != TriggerMode::Software) return;
    try {
      if (cam_.WaitForFrameTriggerReady(1000, Pylon::TimeoutHandling_Return)) cam_.ExecuteSoftwareTrigger();
    } catch (const Pylon::GenericException& e) {
      throw std::runtime_error(std::string("pylon trigger: ") + e.GetDescription());
    }
  }

  std::optional<Frame> grab(int timeoutMs) override {
    Pylon::CGrabResultPtr r;
    try {
      if (!cam_.RetrieveResult(timeoutMs, r, Pylon::TimeoutHandling_Return)) return std::nullopt;
    } catch (const Pylon::GenericException& e) {
      throw std::runtime_error(std::string("pylon grab: ") + e.GetDescription());
    }
    if (!r || !r->GrabSucceeded())
      throw std::runtime_error("pylon grab failed: " + std::string(r ? r->GetErrorDescription().c_str() : "no result"));
    Frame f;
    int w = int(r->GetWidth()), h = int(r->GetHeight());
    f.image = ImageU8(w, h);
    if (r->GetPixelType() == Pylon::PixelType_Mono8) {
      const uint8_t* src = static_cast<const uint8_t*>(r->GetBuffer());
      size_t stride = 0;
      if (!r->GetStride(stride)) stride = size_t(w);
      for (int y = 0; y < h; ++y) std::memcpy(f.image.row(y), src + y * stride, size_t(w));
    } else {
      Pylon::CImageFormatConverter conv;
      conv.OutputPixelFormat = Pylon::PixelType_Mono8;
      Pylon::CPylonImage out;
      conv.Convert(out, r);
      const uint8_t* src = static_cast<const uint8_t*>(out.GetBuffer());
      for (int y = 0; y < h; ++y) std::memcpy(f.image.row(y), src + size_t(y) * w, size_t(w));
    }
    f.frameId = int64_t(r->GetBlockID());
    f.timestampMs = runtimeClockMs();
    return f;
  }

  std::string description() const override { return "Basler " + desc_; }

 private:
  CameraConfig cfg_;
  Pylon::CBaslerUniversalInstantCamera cam_;
  std::string desc_;
};

}  // namespace

std::unique_ptr<Camera> createPylonCamera() { return std::make_unique<PylonCamera>(); }

}  // namespace skv::rt
#endif
