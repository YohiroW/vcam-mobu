#pragma once

#include "GlFrameBridge.h"
#include <fbsdk/fbsdk.h>
#include <chrono>

enum class VCamMode { Auto, OffscreenCamera, MainViewport };

struct VCamCaptureSettings {
  VCamMode mode = VCamMode::Auto;
  vcam::GlTransport transport = vcam::GlTransport::Auto;
  int width = 1280, height = 720, maxFps = 60;
  bool operator==(const VCamCaptureSettings&) const = default;
};

struct VCamCaptureStats {
  const char* mode = "Waiting";
  const char* transport = "None";
  uint32_t width{}, height{}, generation{};
  uint64_t frames{};
  double fps{};
};

class ORVCamCapture {
public:
  ORVCamCapture();
  ~ORVCamCapture();
  bool start();
  void stop();
  void afterRender(FBCamera* camera, const VCamCaptureSettings& settings);
  const VCamCaptureStats& stats() const { return stats_; }
private:
  using Clock = std::chrono::steady_clock;
  struct Offscreen;
  std::unique_ptr<Offscreen> offscreen_;
  vcam::SharedFrameWriter writer_;
  vcam::GlFrameBridge bridge_;
  VCamCaptureSettings lastSettings_;
  FBCamera* lastCamera_{}; // identity only, never dereferenced
  bool viewportFallback_{};
  Clock::time_point nextFrame_{}, rateStart_{};
  uint64_t rateFrames_{};
  VCamCaptureStats stats_;
};
