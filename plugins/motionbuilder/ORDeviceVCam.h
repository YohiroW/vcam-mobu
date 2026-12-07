#pragma once

#include "ORVCamCapture.h"
#include "VCamLensRecorder.h"
#include "vcam/camera_modifiers.hpp"
#include "vcam/ipc_protocol.hpp"
#include <fbsdk/fbsdk.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <variant>

struct VCamPoseStats {
  bool valid{};
  std::array<double, 3> translationCm{}, rotationDeg{};
  double poseHz{};
  uint64_t packets{};
};

struct VCamRecordRange {
  HdlFBPlugTemplate<FBCamera> camera;
  HdlFBPlugTemplate<FBTake> take;
  HdlFBPlugTemplate<FBAnimationLayer> layer;
  FBTime start, stop;
  bool valid() const { return camera.Ok() && take.Ok() && layer.Ok(); }
};
struct CurveSnapshot;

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
  FBPropertyString BookmarksJson;
  FBPropertyBool AutoCleanupCurves, CleanupUnwrapEuler, CleanupSmooth, CleanupReduceKeys;
  FBPropertyDouble CleanupSmoothWindow, CleanupPosTolerance, CleanupRotTolerance;
  FBPropertyAction CleanLastRec, CleanFullTake, CleanLoopRange, RestoreRaw;
  void cleanupLastRecordedRange();
  void cleanupFullTake();
  void cleanupLoopRange();
  void restoreRaw();
  bool hasRecordedRange() const { return lastRecordRange_.valid(); }
  bool hasCleanupBackup() const;
  const std::string& cleanupSummary() const { return cleanupSummary_; }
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
  void notifyStateChanged() { stateDirty_ = true; }

private:
  bool start();
  void stop();
  void onIdle(HISender, HKEvent);
  void onSync(HISender, HKEvent);
  void onRender(HISender, HKEvent);
  void updateCameraBinding();
  bool applyCameraUpdates();
  void publishCleanupProperties();
  void trackRecordedKey(FBCamera* camera, FBTake* take, FBTime time);
  void finishRecording();
  void cleanupRange(const VCamRecordRange& range);
  void applyLensParams(FBCamera& target, const vcam::ipc::SetCameraParams& params);
  void publishLensSample(FBCamera& target);
  void ensureLensRecorder(FBCamera& target, FBTake* take, FBTime time);
  void writeLensKeys(FBCamera& target, const std::vector<vcam::LensKeyWrite>& writes, bool applyLive);
  void endLensRecording();
  void clearPoseStream(); // called with sampleMutex_ held
  void updateInformation();
  void updateGatewayStatus(const vcam::ipc::GatewayStatus& status);
  void handle(const nlohmann::json& message);
  void transport(const vcam::ipc::Transport& command);
  void handleTakeAction(const vcam::ipc::TakeAction& command);
  void handleBookmarkAction(const vcam::ipc::BookmarkAction& command);
  void handleJoystickConfig(const vcam::ipc::SetJoystickConfig& command);
  void loadBookmarks();
  void storeBookmarks();
  vcam::ipc::MobuState readState();
  VCamCaptureSettings settings();

  FBSystem system_;
  FBPlayerControl player_;
  FBAnimationNode *translation_{}, *rotation_{}, *focalLength_{}, *focusDistance_{}, *aperture_{};
  struct Sample {
    std::array<double, 3> translation{}, rotation{};
    uint64_t sequence{};
    bool valid{};
  };
  struct LensSample {
    double focalLengthMm{}, focusDistance{}, aperture{};
    uint64_t sequence{};
    bool valid{};
  };
  std::mutex sampleMutex_;
  Sample sample_;
  LensSample lensSample_;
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
  VCamRecordRange activeRecordRange_, lastRecordRange_;
  bool wasRecording_{}, activeRecordHasKeys_{};
  vcam::LensRecorder lensRecorder_;
  HdlFBPlugTemplate<FBCamera> lensRecordCamera_;
  HdlFBPlugTemplate<FBTake> lensRecordTake_;
  HdlFBPlugTemplate<FBAnimationLayer> lensRecordLayer_;
  std::shared_ptr<const CurveSnapshot> lastCleanupBackup_;
  std::string cleanupSummary_;
  uint64_t lastRecorded_{}, lastLensRecorded_{};
  vcam::UdpPoseReceiver poses_;
  vcam::CameraModifierChain modifiers_;
  vcam::IpcPosePacket lastControls_;
  double lastPoseTime_{};
  Clock::time_point lastSync_{}, lastInput_{};
  std::optional<vcam::ipc::BookmarkInfo> pendingTeleport_; // protected by sampleMutex_
  std::atomic_bool localFlight_{};
  std::atomic<float> moveSpeed_{1}, lookSpeed_{1};
  uint64_t sampleSequence_{}, lensSequence_{};
  uint64_t lastSequence_{};
  FBCamera* configuredCamera_{};
  int configuredWidth_{}, configuredHeight_{};
  bool hasSequence_{}, zeroLevel_{};
  std::atomic_bool active_{}, zeroRequested_{}, resetStream_{}, resumeStream_{};

  std::mutex captureMutex_;
  std::atomic_flag rendering_ = ATOMIC_FLAG_INIT;
  ORVCamCapture capture_;
  std::mutex statsMutex_;
  VCamCaptureStats stats_;
  std::mutex queueMutex_;
  using Event = std::variant<bool, nlohmann::json>;
  std::deque<Event> queue_;
  vcam::TcpJsonClient client_;
  std::atomic_bool connected_{};
  bool stateDirty_{}, bookmarksLoaded_{};
  std::vector<vcam::ipc::BookmarkInfo> bookmarks_;
  std::string activeBookmarkId_;
  uint64_t nextBookmarkIndex_{1};
  uint32_t announced_{};
  vcam::MobuStatePublisher statePublisher_;
};
