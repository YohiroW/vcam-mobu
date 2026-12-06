#pragma once

#include "ORVCamCapture.h"
#include "vcam/camera_modifiers.hpp"
#include "vcam/ipc_protocol.hpp"
#include <fbsdk/fbsdk.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>
#include <variant>

struct VCamPoseStats {
  bool valid{};
  std::array<double, 3> translationCm{}, rotationDeg{};
  double poseHz{};
  uint64_t packets{};
};

class ORDeviceVCam : public FBDevice {
  FBDeviceDeclare(ORDeviceVCam, FBDevice);
public:
  bool FBCreate() override;
  void FBDestroy() override;
  bool DeviceOperation(kDeviceOperations operation) override;
  bool AnimationNodeNotify(FBAnimationNode* node, FBEvaluateInfo* info) override;
  void DeviceIONotify(kDeviceIOs action, FBDeviceNotifyInfo& info) override;

  FBPropertyListObject TargetCamera;
  FBPropertyInt CaptureMode, Width, Height, MaxFps;
  FBPropertyBool ForceShm, Hold, KillRoll, AutoDetachInterest;
  FBPropertyVector3d AxisScale;
  FBPropertyDouble PositionCutoff, RotationCutoff;
  FBCamera* camera();
  // Camera configuration and modifier commands are called on the UI thread.
  bool hasCameraInterest();
  bool detachCameraInterest();
  FBCamera* createVCamCamera();
  void resetModifiers();
  static int captureDimension(int value);
  VCamCaptureStats captureStats();
  VCamPoseStats poseStats();
  void zeroOut() { zeroRequested_ = true; }

private:
  bool start();
  void stop();
  void onIdle(HISender, HKEvent);
  void onSync(HISender, HKEvent);
  void onRender(HISender, HKEvent);
  void updateCameraBinding();
  void applyCameraUpdates();
  void clearPoseStream(); // called with sampleMutex_ held
  void updateInformation();
  void handle(const nlohmann::json& message);
  void transport(const vcam::ipc::Transport& command);
  void reportState();
  VCamCaptureSettings settings();

  FBSystem system_;
  FBPlayerControl player_;
  FBAnimationNode *translation_{}, *rotation_{};
  struct Sample {
    std::array<double, 3> translation{}, rotation{};
    uint64_t sequence{};
    bool valid{};
  };
  std::mutex sampleMutex_;
  Sample sample_;
  VCamPoseStats poseStats_;
  using Clock = std::chrono::steady_clock;
  Clock::time_point lastPacketTime_{}, rateStart_{};
  uint64_t rateStartPackets_{};
  // Only the latest transform is displayed. Keep every recorded sample at its sync time.
  FBMatrix pendingMatrix_;
  FBCamera* pendingCamera_{};
  struct CameraKey {
    FBCamera* camera;
    FBTake* take;
    FBTime time;
    Sample sample;
  };
  std::deque<CameraKey> pendingKeys_;
  uint64_t lastRecorded_{};
  vcam::UdpPoseReceiver poses_;
  vcam::CameraModifierChain modifiers_;
  double lastPoseTime_{};
  uint64_t lastSequence_{};
  FBCamera* configuredCamera_{};
  int configuredWidth_{}, configuredHeight_{};
  bool hasSequence_{}, zeroLevel_{};
  std::atomic_bool active_{}, zeroRequested_{}, resetStream_{};

  std::mutex captureMutex_;
  std::atomic_flag rendering_ = ATOMIC_FLAG_INIT;
  ORVCamCapture capture_;
  std::mutex statsMutex_;
  VCamCaptureStats stats_;
  std::mutex queueMutex_;
  using Event = std::variant<bool, nlohmann::json>;
  std::deque<Event> queue_;
  vcam::TcpJsonClient client_;
  bool connected_{}, stateDirty_{};
  uint32_t announced_{};
  std::chrono::steady_clock::time_point nextReport_{};
};
