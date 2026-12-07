#include "ORDeviceVCam.h"
#include "VCamPoseControls.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

using namespace vcam;

FBDeviceImplementation(ORDeviceVCam);
FBRegisterDevice("ORDeviceVCam", ORDeviceVCam, "Unreal VCam", "Unreal VCam camera and viewport", FB_DEFAULT_SDK_ICON);

namespace {
constexpr double mmPerInch = 25.4;
constexpr char networkInfo[] = "UDP 19850 | TCP 19851 | DXGI/PBO";
void setVCamRotationOrder(FBCamera& camera) {
  camera.RotationOrder = kFBEulerXZY;
  // SetMatrix and LRMToDof use XYZ while the model's rotation settings are inactive.
  camera.RotationActive = true;
}
void clearInterest(FBCamera& camera) {
  camera.Interest = nullptr;
  camera.Roll = 0.0;
  setVCamRotationOrder(camera);
}
void setCameraResolution(FBCamera& camera, int width, int height) {
  camera.FrameSizeMode = kFBFrameSizeFixedResolution;
  camera.ResolutionMode = kFBResolutionCustom;
  camera.ResolutionWidth = width;
  camera.ResolutionHeight = height;
}

// Camera nodes use [forward, up, right]. The optical basis is [right, up, -forward].
template<class Matrix>
FBMatrix cameraNodeMatrix(const Matrix& optical, const PositionCm& position) {
  FBMatrix node;
  for (int i = 0; i < 3; ++i) {
    node(0, i) = -optical[8 + i];
    node(1, i) = optical[4 + i];
    node(2, i) = optical[i];
    node(3, i) = position[i];
  }
  return node;
}

constexpr char apertureProperty[] = "VCam Aperture";

double readApertureValue(FBCamera& camera, double fallback = 2.8) {
  if (auto* aperture = camera.PropertyList.Find(apertureProperty);
      aperture && aperture->GetPropertyType() == kFBPT_double) {
    double value = fallback;
    aperture->GetData(&value, sizeof(value));
    return value;
  }
  return fallback;
}

bool isApertureAnimated(FBCamera& camera) {
  auto* aperture = camera.PropertyList.Find(apertureProperty);
  return aperture && aperture->GetPropertyType() == kFBPT_double && aperture->IsAnimatable() &&
         static_cast<FBPropertyAnimatable*>(aperture)->IsAnimated();
}

FBPropertyAnimatable* ensureAnimatableAperture(FBCamera& camera, const double* setValue = nullptr) {
  FBProperty* prop = camera.PropertyList.Find(apertureProperty);
  if (prop) {
    if (prop->GetPropertyType() != kFBPT_double) {
      return nullptr;
    }
    if (!prop->IsAnimatable()) {
      double existing = 2.8;
      prop->GetData(&existing, sizeof(existing));
      camera.PropertyRemove(prop);
      prop = camera.PropertyCreate(apertureProperty, kFBPT_double, ANIMATIONNODE_TYPE_NUMBER, true, true);
      if (prop && prop->GetPropertyType() == kFBPT_double && !setValue) {
        prop->SetData(&existing);
      }
    }
  } else {
    prop = camera.PropertyCreate(apertureProperty, kFBPT_double, ANIMATIONNODE_TYPE_NUMBER, true, true);
  }
  if (!prop || prop->GetPropertyType() != kFBPT_double || !prop->IsAnimatable()) {
    return nullptr;
  }
  if (setValue) {
    double value = *setValue;
    prop->SetData(&value);
  }
  return static_cast<FBPropertyAnimatable*>(prop);
}

void readPose(FBMatrix& world, FBMatrix& rotation, ipc::BookmarkInfo& result) {
  FBMatrix optical;
  for (int i = 0; i < 3; ++i) {
    optical(0, i) = rotation(2, i);
    optical(1, i) = rotation(1, i);
    optical(2, i) = -rotation(0, i);
    result.positionCm[i] = world(3, i);
  }
  FBQuaternion q;
  FBMatrixToQuaternion(q, optical);
  result.orientationQuat = {q[0], q[1], q[2], q[3]};
  const double horizontal = std::hypot(optical(2, 0), optical(2, 2));
  const double pan = horizontal > 1e-8 ? std::atan2(optical(2, 0), optical(2, 2))
                                       : std::atan2(-optical(0, 2), optical(0, 0));
  const double roll = horizontal > 1e-8 ? std::atan2(optical(0, 1), optical(1, 1)) : 0.0;
  constexpr double deg = 180.0 / std::numbers::pi;
  result.eulerDeg = {pan * deg, std::atan2(-optical(2, 1), horizontal) * deg, roll * deg};
}

void readCamera(FBCamera& camera, ipc::BookmarkInfo& result) {
  FBMatrix world, rotation;
  camera.GetMatrix(world);
  camera.GetMatrix(rotation, kModelRotation, true);
  readPose(world, rotation, result);
  result.focalLengthMm = camera.FocalLength;
  result.filmWidthMm = camera.FilmSizeWidth * mmPerInch;
  result.filmHeightMm = camera.FilmSizeHeight * mmPerInch;
  result.focusDistance = camera.FocusSpecificDistance;
  result.aperture = readApertureValue(camera, result.aperture);
}

void setLens(FBCamera& camera, const ipc::SetCameraParams& p) {
  if (p.filmWidthMm > 0 && p.filmHeightMm > 0) {
    camera.FilmBackType = kFBFilmBackCustom;
    camera.FilmSizeWidth = p.filmWidthMm / mmPerInch;
    camera.FilmSizeHeight = p.filmHeightMm / mmPerInch;
  }
  if (p.focalLengthMm > 0) {
    camera.ApertureMode = kFBApertureFocalLength;
    camera.FocalLength = p.focalLengthMm;
  }
  if (p.focusDistance > 0) {
    camera.FocusDistanceSource = kFBFocusDistanceSpecificDistance;
    camera.FocusSpecificDistance = p.focusDistance;
  }
  if (p.aperture > 0) {
    ensureAnimatableAperture(camera, &p.aperture);
  }
}

FBTake* findTake(FBScene& scene, const std::string& name) {
  for (int i = 0; i < scene.Takes.GetCount(); ++i) {
    if (name == static_cast<const char*>(scene.Takes[i]->Name)) {
      return scene.Takes[i];
    }
  }
  return nullptr;
}
}

int ORDeviceVCam::captureDimension(int value) {
  return std::clamp(value, 320, 3840) & ~1;
}

bool ORDeviceVCam::FBCreate() {
  HardwareVersionInfo = "Unreal VCam Bridge v1.0";
  Information = networkInfo;
  Status = "Offline";
  FBPropertyPublish(this, TargetCamera, "Target Camera", nullptr, nullptr);
  TargetCamera.SetSingleConnect(true);
  TargetCamera.SetFilter(FBCamera::GetInternalClassId());
  FBPropertyPublish(this, CaptureMode, "Capture Mode", nullptr, nullptr);
  FBPropertyPublish(this, ForceShm, "Force PBO/SHM", nullptr, nullptr);
  FBPropertyPublish(this, AutoDetachInterest, "Auto Detach Interest", nullptr, nullptr);
  FBPropertyPublish(this, Width, "Capture Width", nullptr, nullptr);
  FBPropertyPublish(this, Height, "Capture Height", nullptr, nullptr);
  FBPropertyPublish(this, MaxFps, "Maximum FPS", nullptr, nullptr);
  FBPropertyPublish(this, Hold, "Hold", nullptr, nullptr);
  FBPropertyPublish(this, KillRoll, "Kill Roll", nullptr, nullptr);
  FBPropertyPublish(this, AxisScale, "Axis Scale", nullptr, nullptr);
  FBPropertyPublish(this, PositionCutoff, "Position Cutoff", nullptr, nullptr);
  FBPropertyPublish(this, RotationCutoff, "Rotation Cutoff", nullptr, nullptr);
  FBPropertyPublish(this, BookmarksJson, "Bookmarks JSON", nullptr, nullptr);
  publishCleanupProperties();
  CaptureMode.SetMinMax(0, 2, true, true);
  Width.SetMinMax(320, 3840, true, true);
  Height.SetMinMax(320, 3840, true, true);
  MaxFps.SetMinMax(1, 240, true, true);
  Width = 1280;
  Height = 720;
  MaxFps = 60;
  AxisScale = FBVector3d(1, 1, 1);
  AutoDetachInterest = true;
  CaptureMode = 0;

  translation_ = AnimationNodeOutCreate(0, "Translation", ANIMATIONNODE_TYPE_LOCAL_TRANSLATION);
  rotation_ = AnimationNodeOutCreate(1, "Rotation", ANIMATIONNODE_TYPE_LOCAL_ROTATION);
  focalLength_ = AnimationNodeOutCreate(2, "FocalLength", ANIMATIONNODE_TYPE_NUMBER);
  focusDistance_ = AnimationNodeOutCreate(3, "FocusDistance", ANIMATIONNODE_TYPE_NUMBER);
  aperture_ = AnimationNodeOutCreate(4, "Aperture", ANIMATIONNODE_TYPE_NUMBER);
  FBTime period;
  period.SetSecondDouble(1.0 / 60);
  SamplingPeriod = period;
  SamplingMode = kFBSoftwareTimestamp;
  CommType = kFBCommTypeNetworkTCP | kFBCommTypeNetworkUDP | kFBCommTypeSharedMemory;
  Live = true;
  system_.OnUIIdle.Add(this, (FBCallback)&ORDeviceVCam::onIdle);
  auto& manager = FBEvaluateManager::TheOne();
  manager.OnSynchronizationEvent.Add(this, (FBCallback)&ORDeviceVCam::onSync);
  manager.OnRenderingPipelineEvent.Add(this, (FBCallback)&ORDeviceVCam::onRender);
  return true;
}

void ORDeviceVCam::FBDestroy() {
  active_ = false;
  auto& manager = FBEvaluateManager::TheOne();
  manager.OnRenderingPipelineEvent.Remove(this, (FBCallback)&ORDeviceVCam::onRender);
  manager.OnSynchronizationEvent.Remove(this, (FBCallback)&ORDeviceVCam::onSync);
  system_.OnUIIdle.Remove(this, (FBCallback)&ORDeviceVCam::onIdle);
  stop();
}

bool ORDeviceVCam::start() {
  if (active_) {
    return true;
  }
  if (!poses_.open() || !capture_.start()) {
    poses_.close();
    Status = "Pose port or frame mapping already in use";
    updateInformation();
    return false;
  }
  auto enqueue = [this](Event event) {
    std::lock_guard lock(queueMutex_);
    queue_.push_back(std::move(event));
  };
  if (!client_.start(kIpcControlPort, {[enqueue](const auto& j) { enqueue(Event{j}); },
                                       [enqueue](bool online) { enqueue(Event{online}); }})) {
    stop();
    Status = "Control client could not start";
    return false;
  }
  resumeStream_ = false;
  resetStream_ = true;
  active_ = true;
  bookmarksLoaded_ = false;
  Status = "Waiting for gateway";
  if (auto* target = camera()) {
    publishLensSample(*target);
  }
  updateInformation();
  return true;
}

void ORDeviceVCam::stop() {
  active_ = false;
  client_.stop();
  poses_.close();
  {
    std::lock_guard lock(sampleMutex_);
    clearPoseStream();
    pendingTeleport_.reset();
    lensSample_ = {};
    lastLensRecorded_ = 0;
  }
  endLensRecording();
  {
    std::lock_guard lock(captureMutex_);
    capture_.stop();
    std::lock_guard statsLock(statsMutex_);
    stats_ = {};
  }
  {
    std::lock_guard lock(queueMutex_);
    queue_.clear();
  }
  connected_ = false;
  announced_ = 0;
  Status = "Offline";
  Information = networkInfo;
}

bool ORDeviceVCam::DeviceOperation(kDeviceOperations operation) {
  switch (operation) {
    case kOpStart:
      return start();
    case kOpReset:
      stop();
      return start();
    case kOpStop:
    case kOpDone:
      stop();
      return false; // SDK expects the resulting online state
    case kOpInit:
      return true;
    default:
      return FBDevice::DeviceOperation(operation);
  }
}

FBCamera* ORDeviceVCam::camera() {
  if (TargetCamera.GetCount()) {
    return FBCast<FBCamera>(TargetCamera[0]);
  }
  return nullptr;
}

bool ORDeviceVCam::hasCameraInterest() {
  auto* target = camera();
  return target && target->Interest != nullptr;
}

bool ORDeviceVCam::detachCameraInterest() {
  auto* target = camera();
  if (!target) {
    return false;
  }
  clearInterest(*target);
  stateDirty_ = true;
  return true;
}

FBCamera* ORDeviceVCam::createVCamCamera() {
  std::string name = "UnrealVCam";
  for (int suffix = 2; FBFindModelByLabelName(name.c_str()); ++suffix) {
    name = std::format("UnrealVCam{}", suffix);
  }
  auto* target = new FBCamera(name.c_str());
  target->Show = true;
  target->Visibility = true;
  clearInterest(*target);
  setCameraResolution(*target, captureDimension(Width), captureDimension(Height));
  TargetCamera.Clear();
  TargetCamera.Add(target);
  stateDirty_ = true;
  return target;
}

void ORDeviceVCam::resetModifiers() {
  AxisScale = FBVector3d(1, 1, 1);
  PositionCutoff = 0.0;
  RotationCutoff = 0.0;
  Hold = false;
  KillRoll = false;
  stateDirty_ = true;
}

void ORDeviceVCam::updateCameraBinding() {
  auto* target = camera();
  const bool changed = target != configuredCamera_;
  if (target && AutoDetachInterest) {
    if (target->Interest != nullptr) {
      detachCameraInterest();
    } else if (changed) {
      setVCamRotationOrder(*target);
    }
  }
  const int width = captureDimension(Width);
  const int height = captureDimension(Height);
  if (changed || width != configuredWidth_ || height != configuredHeight_) {
    if (target) {
      setCameraResolution(*target, width, height);
    }
    stateDirty_ = true;
  }
  configuredCamera_ = target;
  configuredWidth_ = width;
  configuredHeight_ = height;
}

VCamCaptureSettings ORDeviceVCam::settings() {
  return {static_cast<VCamMode>(static_cast<int>(CaptureMode)),
          ForceShm ? GlTransport::SharedMemory : GlTransport::Auto,
          captureDimension(Width), captureDimension(Height), std::clamp(static_cast<int>(MaxFps), 1, 240)};
}

VCamCaptureStats ORDeviceVCam::captureStats() {
  std::lock_guard lock(statsMutex_);
  return stats_;
}

VCamPoseStats ORDeviceVCam::poseStats() {
  std::lock_guard lock(sampleMutex_);
  auto stats = poseStats_;
  if (Clock::now() - lastPacketTime_ >= std::chrono::seconds(1)) {
    stats.valid = false;
    stats.poseHz = 0;
  }
  return stats;
}

void ORDeviceVCam::clearPoseStream() {
  // Preserve keys sampled before a stop or disconnect until the UI can write them.
  sample_ = {};
  poseStats_ = {};
  lastPacketTime_ = rateStart_ = {};
  rateStartPackets_ = lastRecorded_ = 0;
  pendingCamera_ = nullptr;
}

void ORDeviceVCam::onRender(HISender, HKEvent event) {
  if (!active_ || FBEventEvalGlobalCallback(event).GetTiming() != kFBGlobalEvalCallbackAfterRender) {
    return;
  }
  // Reject nested callbacks before taking the device lock, including callbacks
  // dispatched to a different render thread by the secondary renderer.
  if (rendering_.test_and_set()) {
    return;
  }
  struct RenderGuard {
    std::atomic_flag& flag;
    ~RenderGuard() { flag.clear(); }
  } guard{rendering_};
  std::lock_guard lock(captureMutex_);
  if (active_) {
    capture_.afterRender(camera(), settings());
    std::lock_guard statsLock(statsMutex_);
    stats_ = capture_.stats();
  }
}

void ORDeviceVCam::onSync(HISender, HKEvent) {
  if (!active_) {
    return;
  }
  if (resetStream_.exchange(false)) {
    modifiers_ = {};
    lastControls_ = {};
    lastInput_ = lastSync_ = {};
    lastPoseTime_ = 0;
    hasSequence_ = zeroLevel_ = false;
    std::lock_guard lock(sampleMutex_);
    clearPoseStream();
  }
  if (resumeStream_.exchange(false)) {
    modifiers_.onStreamResumed();
    lastControls_ = {};
    hasSequence_ = zeroLevel_ = false;
    lastPoseTime_ = 0;
  }
  {
    std::lock_guard lock(sampleMutex_);
    if (pendingTeleport_) {
      modifiers_.teleportTo(pendingTeleport_->positionCm, pendingTeleport_->orientationQuat);
      pendingTeleport_.reset();
    }
  }
  if (zeroRequested_.exchange(false)) {
    modifiers_.triggerZeroOut();
  }
  std::optional<ModifiedCameraPose> latest;
  const auto now = Clock::now();
  const double elapsed = lastSync_ == Clock::time_point{} ? 1.0 / 60 :
      std::clamp(std::chrono::duration<double>(now - lastSync_).count(), 0.0, 0.1);
  lastSync_ = now;
  struct InputSample {
    IpcPosePacket packet;
    bool restarted;
  };
  std::vector<InputSample> packets;
  // Drain a burst in order so release and zero-out edges survive dropped display frames.
  for (int n = 0; n < 256; ++n) {
    auto packet = poses_.tryReceive();
    if (!packet) {
      break;
    }
    const bool restarted = hasSequence_ && packet->seq <= lastSequence_;
    if (restarted) {
      const bool idle = now - lastInput_ > std::chrono::milliseconds(500);
      const bool nearOrigin = packet->seq <= 4 && lastSequence_ > 4;
      if (!idle && !nearOrigin) {
        continue;
      }
    }
    lastInput_ = now;
    hasSequence_ = true;
    lastSequence_ = packet->seq;
    packets.push_back({*packet, restarted});
  }
  const auto received = packets.size();
  auto sticksActive = [&] {
    return lastControls_.joystickMove != std::array<float, 3>{} ||
           lastControls_.joystickLook != std::array<float, 2>{};
  };
  auto appendLensOnlyKeyLocked = [&](FBCamera* target, FBTake* currentTake, FBTime nowTime) {
    if (!target || !active_ || resetStream_) {
      return;
    }
    if (!pendingKeys_.empty()) {
      const auto& back = pendingKeys_.back();
      if (!back.sample.valid && back.camera == target && back.take == currentTake &&
          back.time.Get() == nowTime.Get()) {
        return;
      }
    }
    pendingKeys_.push_back({target, currentTake, nowTime, Sample{}});
  };
  // Let a short dropout bridge evaluation ticks. A lost neutral packet must not fly indefinitely.
  if (!received && (!(lastControls_.flags & kHasControl) || !sticksActive() ||
      now - lastInput_ > std::chrono::milliseconds(250))) {
    if (RecordMode && player_.IsRecording) {
      if (auto* target = camera()) {
        FBTake* currentTake = system_.CurrentTake;
        const FBTime nowTime = system_.LocalTime;
        std::lock_guard lock(sampleMutex_);
        appendLensOnlyKeyLocked(target, currentTake, nowTime);
      }
    }
    return;
  }
  CameraModifierParams device;
  const auto scale = static_cast<FBVector3d>(AxisScale);
  device.axisScale = {scale[0], scale[1], scale[2]};
  device.killRoll = KillRoll;
  device.posMinCutoff = PositionCutoff;
  device.rotMinCutoff = RotationCutoff;
  device.localFlight = localFlight_;
  device.moveSpeed = moveSpeed_;
  device.lookSpeed = lookSpeed_;
  const bool tcpConnected = connected_;
  const bool held = Hold;
  for (const auto& [packet, restarted] : packets) {
    if (restarted) {
      modifiers_.onStreamResumed();
      zeroLevel_ = false;
      lastPoseTime_ = 0;
    }
    lastControls_ = packet;
    if (!(packet.flags & kHasControl)) {
      latest.reset();
      zeroLevel_ = false;
      continue;
    }
    applyDeviceControls(modifiers_, device, held, packet, tcpConnected);
    const bool zero = (packet.flags & kZeroOutPulse) != 0;
    if (zero && !zeroLevel_) {
      modifiers_.triggerZeroOut();
    }
    zeroLevel_ = zero;
    // Share the elapsed evaluation time across a burst. Extrapolated ticks already
    // consumed their own intervals and must not be integrated again on packet arrival.
    const double step = elapsed / received;
    if (packet.timestampSec == kJoystickOnlyTimestamp) {
      if (sticksActive()) {
        latest = modifiers_.stepWithoutPose(step);
      }
      continue;
    }
    FBMatrix optical;
    const auto& m = packet.mobuOpticalColMajor;
    std::copy(m.begin(), m.end(), static_cast<double*>(optical));
    FBQuaternion q;
    FBMatrixToQuaternion(q, optical);
    const double dt = packet.timestampSec - lastPoseTime_;
    latest = modifiers_.apply({m[12], m[13], m[14]}, {q[0], q[1], q[2], q[3]},
                              !sticksActive() && dt > 0 && dt < 1 ? dt : step);
    lastPoseTime_ = packet.timestampSec;
    AckOneSampleReceived();
  }
  if (!received) {
    applyDeviceControls(modifiers_, device, held, lastControls_, tcpConnected);
    latest = modifiers_.stepWithoutPose(elapsed);
  }
  {
    std::lock_guard lock(sampleMutex_);
    if (!active_ || resetStream_ || pendingTeleport_) {
      return;
    }
    poseStats_.packets += received;
    if (lastPacketTime_ == Clock::time_point{} || now - lastPacketTime_ >= std::chrono::seconds(1)) {
      rateStart_ = now;
      rateStartPackets_ = poseStats_.packets;
      poseStats_.poseHz = 0;
    }
    if (received) {
      lastPacketTime_ = now;
    }
    const double seconds = std::chrono::duration<double>(now - rateStart_).count();
    if (seconds >= 0.5) {
      poseStats_.poseHz = (poseStats_.packets - rateStartPackets_) / seconds;
      rateStart_ = now;
      rateStartPackets_ = poseStats_.packets;
    }
    if (!latest) {
      if (!(lastControls_.flags & kHasControl)) {
        sample_.valid = poseStats_.valid = false;
        pendingCamera_ = nullptr;
      }
      if (RecordMode && player_.IsRecording) {
        appendLensOnlyKeyLocked(camera(), system_.CurrentTake, system_.LocalTime);
      }
      return;
    }
  }
  // FBMatrix's contiguous columns match OpenGL. An unconstrained camera model's
  // local +X looks forward: [right, up, -forward, pos] -> [forward, up, right, pos].
  FBMatrix node = cameraNodeMatrix(latest->opticalColMajor, latest->positionCm);
  auto* target = camera();
  FBMatrix local = node;
  FBVector3d r;
  if (target) {
    FBMatrix localRotation = node;
    if (FBModel* parent = target->Parent) {
      FBMatrix parentWorld;
      parent->GetMatrix(parentWorld);
      FBGetLocalMatrix(local, parentWorld, node);
      // SetMatrix inherits parent scale for translation, but uses only parent rotation for angles.
      FBMatrix parentRotation;
      parent->GetMatrix(parentRotation, kModelRotation, true);
      FBGetLocalMatrix(localRotation, parentRotation, node);
    }
    target->LRMToDof(r, localRotation);
  } else {
    FBMatrixToRotation(r, node, kFBXZY);
    // The free SDK function returns angles in rotation order, while the UI labels use X/Y/Z.
    std::swap(r[1], r[2]);
  }
  const Sample pose{{local(3, 0), local(3, 1), local(3, 2)}, {r[0], r[1], r[2]}, ++sampleSequence_, true};
  const bool live = Live;
  std::lock_guard lock(sampleMutex_);
  if (!active_ || resetStream_ || pendingTeleport_) {
    return;
  }
  poseStats_.translationCm = pose.translation;
  poseStats_.rotationDeg = pose.rotation;
  poseStats_.valid = true;
  if (!live) {
    sample_.valid = false;
    pendingCamera_ = nullptr;
    if (RecordMode && player_.IsRecording) {
      appendLensOnlyKeyLocked(target, system_.CurrentTake, system_.LocalTime);
    }
    return;
  }
  sample_ = pose;
  if (!target) {
    // Unbound animation connectors retain their default XYZ Euler convention.
    FBMatrixToRotation(r, node);
    sample_.rotation = {r[0], r[1], r[2]};
  }
  pendingMatrix_ = node;
  pendingCamera_ = target;
  if (target && RecordMode && player_.IsRecording) {
    pendingKeys_.push_back({target, system_.CurrentTake, system_.LocalTime, pose});
  }
}

void ORDeviceVCam::endLensRecording() {
  lensRecorder_.end();
  lensRecordCamera_ = nullptr;
  lensRecordTake_ = nullptr;
  lensRecordLayer_ = nullptr;
}

void ORDeviceVCam::ensureLensRecorder(FBCamera& target, FBTake* take, FBTime time) {
  if (!take) {
    endLensRecording();
    return;
  }
  FBAnimationLayer* layer = take->GetLayer(take->GetCurrentLayer());
  const LensValues current{target.FocalLength, target.FocusSpecificDistance, readApertureValue(target)};
  const LensAnimatedFlags animated{
      target.ApertureMode == kFBApertureFocalLength && target.FocalLength.IsAnimated(),
      target.FocusSpecificDistance.IsAnimated(),
      isApertureAnimated(target),
  };
  if (!lensRecorder_.active() || !lensRecordCamera_.Ok() || lensRecordCamera_() != &target ||
      !lensRecordTake_.Ok() || lensRecordTake_() != take ||
      !lensRecordLayer_.Ok() || lensRecordLayer_() != layer) {
    lensRecordCamera_ = &target;
    lensRecordTake_ = take;
    lensRecordLayer_ = layer;
    lensRecorder_.begin(time.Get(), current, animated);
  } else if (!player_.IsPlaying) {
    lensRecorder_.refreshIdleBaseline(time.Get(), current, animated);
  }
}

void ORDeviceVCam::writeLensKeys(FBCamera& target, const std::vector<LensKeyWrite>& writes, bool applyLive) {
  std::optional<double> liveFocal, liveFocus, liveAperture;
  for (const auto& w : writes) {
    FBPropertyAnimatable* prop = nullptr;
    switch (w.channel) {
      case LensChannel::FocalLength:
        if (target.ApertureMode != kFBApertureFocalLength) {
          target.ApertureMode = kFBApertureFocalLength;
        }
        prop = &target.FocalLength;
        liveFocal = w.value;
        break;
      case LensChannel::FocusDistance:
        if (target.FocusDistanceSource != kFBFocusDistanceSpecificDistance) {
          target.FocusDistanceSource = kFBFocusDistanceSpecificDistance;
        }
        prop = &target.FocusSpecificDistance;
        liveFocus = w.value;
        break;
      case LensChannel::Aperture:
        prop = ensureAnimatableAperture(target);
        liveAperture = w.value;
        break;
    }
    if (!prop) {
      continue;
    }
    prop->SetAnimated(true);
    FBAnimationNode* node = prop->GetAnimationNode();
    if (!node) {
      continue;
    }
    if (w.clearBefore && w.timeTick > w.clearAfterTick) {
      if (FBFCurve* curve = node->FCurve) {
        curve->KeyDelete(FBTime(w.clearAfterTick), FBTime(w.timeTick), false);
      }
    }
    double value = w.value;
    node->KeyAdd(FBTime(w.timeTick), &value, kFBInterpolationLinear);
  }
  if (applyLive) {
    if (liveFocal) {
      target.FocalLength = *liveFocal;
    }
    if (liveFocus) {
      target.FocusSpecificDistance = *liveFocus;
    }
    if (liveAperture) {
      ensureAnimatableAperture(target, &*liveAperture);
    }
  }
}

void ORDeviceVCam::publishLensSample(FBCamera& target) {
  const double focal = target.FocalLength;
  const double focus = target.FocusSpecificDistance;
  const double aperture = readApertureValue(target);
  std::lock_guard lock(sampleMutex_);
  if (!lensSample_.valid || focal != lensSample_.focalLengthMm || focus != lensSample_.focusDistance ||
      aperture != lensSample_.aperture) {
    lensSample_.focalLengthMm = focal;
    lensSample_.focusDistance = focus;
    lensSample_.aperture = aperture;
    lensSample_.sequence = ++lensSequence_;
    lensSample_.valid = true;
  }
}

void ORDeviceVCam::applyLensParams(FBCamera& target, const ipc::SetCameraParams& p) {
  const bool recordingNow = RecordMode && player_.IsRecording;
  FBTake* take = system_.CurrentTake;
  const FBTime nowTime = system_.LocalTime;
  if (recordingNow && take) {
    ensureLensRecorder(target, take, nowTime);
  }
  setLens(target, p);
  publishLensSample(target);
  if (recordingNow && take && lensRecorder_.active()) {
    std::vector<LensKeyWrite> writes;
    lensRecorder_.applyParams(nowTime.Get(), {p.focalLengthMm, p.focusDistance, p.aperture}, writes);
    if (!writes.empty()) {
      writeLensKeys(target, writes, true);
    }
  }
}

bool ORDeviceVCam::applyCameraUpdates() {
  FBCamera* sampledCamera;
  FBMatrix world;
  std::deque<CameraKey> keys;
  bool recording;
  {
    std::lock_guard lock(sampleMutex_);
    // Observe transport and drain the queue together. A final sync sample
    // cannot land in a new span after idle has already closed this recording.
    recording = player_.IsRecording;
    sampledCamera = pendingCamera_;
    pendingCamera_ = nullptr;
    world = pendingMatrix_;
    keys.swap(pendingKeys_);
  }
  auto* target = camera();
  if (!target) {
    endLensRecording();
    return recording;
  }
  if (target == sampledCamera && Live) {
    target->SetMatrix(world, kModelTransformation, true);
  }
  FBTake* take = system_.CurrentTake;
  if (recording && RecordMode && take) {
    ensureLensRecorder(*target, take, keys.empty() ? system_.LocalTime : keys.front().time);
  }
  const bool canRecordLens = RecordMode && (recording || !keys.empty()) && lensRecorder_.active();
  std::vector<LensKeyWrite> lensWrites;
  for (auto& key : keys) {
    if (key.camera == target && key.take == take) {
      if (key.sample.valid) {
        target->Translation.SetAnimated(true);
        target->Rotation.SetAnimated(true);
        target->Translation.GetAnimationNode()->KeyAdd(key.time, key.sample.translation.data());
        target->Rotation.GetAnimationNode()->KeyAdd(key.time, key.sample.rotation.data());
        trackRecordedKey(target, take, key.time);
      }
      if (canRecordLens) {
        ensureLensRecorder(*target, take, key.time);
        lensRecorder_.recordTick(key.time.Get(), lensWrites);
      }
    }
  }
  if (!lensWrites.empty()) {
    writeLensKeys(*target, lensWrites, recording && RecordMode);
  }
  if (!recording || !RecordMode) {
    endLensRecording();
  }
  return recording;
}

bool ORDeviceVCam::AnimationNodeNotify(FBAnimationNode* node, FBEvaluateInfo* info) {
  Sample sample;
  LensSample lens;
  {
    std::lock_guard lock(sampleMutex_);
    sample = sample_;
    lens = lensSample_;
  }
  if (!active_ || !Live) {
    return false;
  }
  if (node == translation_) {
    return sample.valid && node->WriteData(sample.translation.data(), info);
  }
  if (node == rotation_) {
    return sample.valid && node->WriteData(sample.rotation.data(), info);
  }
  if (node == focalLength_) {
    return lens.valid && node->WriteData(&lens.focalLengthMm, info);
  }
  if (node == focusDistance_) {
    return lens.valid && node->WriteData(&lens.focusDistance, info);
  }
  if (node == aperture_) {
    return lens.valid && node->WriteData(&lens.aperture, info);
  }
  return false;
}

void ORDeviceVCam::DeviceIONotify(kDeviceIOs action, FBDeviceNotifyInfo& info) {
  if (!active_ || action != kIOPlayModeRead || !RecordMode) {
    return;
  }
  Sample sample;
  LensSample lens;
  bool recordPose = false;
  bool recordLens = false;
  {
    std::lock_guard lock(sampleMutex_);
    if (sample_.valid && lastRecorded_ != sample_.sequence) {
      sample = sample_;
      lastRecorded_ = sample.sequence;
      recordPose = true;
    }
    if (lensSample_.valid && lastLensRecorded_ != lensSample_.sequence) {
      lens = lensSample_;
      lastLensRecorded_ = lens.sequence;
      recordLens = true;
    }
  }
  if (!recordPose && !recordLens) {
    return;
  }
  auto time = info.GetLocalTime();
  if (recordPose) {
    if (auto* node = translation_->GetAnimationToRecord()) {
      node->KeyAdd(time, sample.translation.data());
    }
    if (auto* node = rotation_->GetAnimationToRecord()) {
      node->KeyAdd(time, sample.rotation.data());
    }
  }
  if (recordLens) {
    if (auto* node = focalLength_->GetAnimationToRecord()) {
      node->KeyAdd(time, &lens.focalLengthMm, kFBInterpolationLinear);
    }
    if (auto* node = focusDistance_->GetAnimationToRecord()) {
      node->KeyAdd(time, &lens.focusDistance, kFBInterpolationLinear);
    }
    if (auto* node = aperture_->GetAnimationToRecord()) {
      node->KeyAdd(time, &lens.aperture, kFBInterpolationLinear);
    }
  }
}

void ORDeviceVCam::onIdle(HISender, HKEvent) {
  updateCameraBinding();
  const bool recording = applyCameraUpdates();
  if (!recording && (wasRecording_ || activeRecordHasKeys_)) {
    finishRecording();
  }
  wasRecording_ = recording;
  if (!active_) {
    updateInformation();
    return;
  }
  if (!bookmarksLoaded_) {
    loadBookmarks();
    bookmarksLoaded_ = true;
  }
  std::deque<Event> events;
  {
    std::lock_guard lock(queueMutex_);
    events.swap(queue_);
  }
  for (auto& event : events) {
    if (auto online = std::get_if<bool>(&event)) {
      connected_ = *online;
      Status = connected_ ? "Gateway connected" : "Waiting for gateway";
      announced_ = 0;
      stateDirty_ = true;
      resumeStream_ = true;
      statePublisher_.reset();
    } else {
      try {
        handle(std::get<nlohmann::json>(event));
      } catch (const nlohmann::json::exception&) {
        Status = "Invalid gateway message";
      }
    }
  }
  if (auto* target = camera()) {
    publishLensSample(*target);
  }
  updateInformation();
  if (!connected_) {
    return;
  }
  const auto stats = captureStats();
  if (stats.generation && stats.generation != announced_) {
    if (client_.sendJson(makeIpcJson(ipc::FrameReady{kDefaultFrameShm, stats.generation}))) {
      announced_ = stats.generation;
      stateDirty_ = true;
    }
  }
  statePublisher_.poll(client_, Clock::now(), std::exchange(stateDirty_, false), [this] { return readState(); });
}

void ORDeviceVCam::updateInformation() {
  std::string info = networkInfo;
  if (active_) {
    const auto stats = captureStats();
    if (stats.width && stats.height) {
      info = std::format("UDP 19850 | TCP 19851 | {} | {} | {} x {}",
                         stats.mode, stats.transport, stats.width, stats.height);
    } else {
      const auto requested = settings();
      constexpr std::array modes{"Auto", "OffscreenCamera", "MainViewport"};
      info = std::format("{} | {} | {} x {} | {}", ForceShm ? "PBO/SHM" : "DXGI/PBO",
                         modes[static_cast<int>(requested.mode)], requested.width, requested.height, stats.mode);
    }
  }
  if (hasCameraInterest()) {
    info = "Camera Interest attached (rotation locked) | " + info;
  }
  if (info != static_cast<const char*>(Information)) {
    Information = info.c_str();
  }
}

void ORDeviceVCam::updateGatewayStatus(const ipc::GatewayStatus& status) {
  if (status.connectedClients == 0) {
    Status = "Gateway connected";
    return;
  }
  const auto text = std::format("Gateway connected ({} OP, {} Viewer{}, {})",
      status.hasOperator ? 1 : 0, status.viewerCount, status.viewerCount == 1 ? "" : "s", status.controlPolicy);
  Status = text.c_str();
}

void ORDeviceVCam::handle(const nlohmann::json& j) {
  const auto type = j.at("type").get<std::string>();
  if (type == ipc::GatewayStatus::type) {
    if (connected_) {
      updateGatewayStatus(j.get<ipc::GatewayStatus>());
    }
    return;
  } else if (type == ipc::SetResolution::type) {
    const auto value = j.get<ipc::SetResolution>();
    Width = captureDimension(static_cast<int>(std::min(value.width, 3840u)));
    Height = captureDimension(static_cast<int>(std::min(value.height, 3840u)));
  } else if (type == ipc::SetCameraParams::type) {
    const auto p = j.get<ipc::SetCameraParams>();
    if (auto* target = camera()) {
      applyLensParams(*target, p);
    }
  } else if (type == ipc::SetModifiers::type) {
    const auto p = j.get<ipc::SetModifiers>();
    AxisScale = FBVector3d(p.axisScale[0], p.axisScale[1], p.axisScale[2]);
    PositionCutoff = p.posCutoff;
    RotationCutoff = p.rotCutoff;
    KillRoll = p.killRoll;
    Hold = p.hold;
    if (p.zeroOut) {
      zeroOut();
    }
  } else if (type == ipc::Transport::type) {
    transport(j.get<ipc::Transport>());
  } else if (type == ipc::SetJoystickConfig::type) {
    handleJoystickConfig(j.get<ipc::SetJoystickConfig>());
  } else if (type == ipc::TakeAction::type) {
    handleTakeAction(j.get<ipc::TakeAction>());
  } else if (type == ipc::BookmarkAction::type) {
    handleBookmarkAction(j.get<ipc::BookmarkAction>());
  } else if (type != ipc::RequestState::type) {
    return;
  }
  stateDirty_ = true;
}

void ORDeviceVCam::transport(const ipc::Transport& command) {
  const auto& action = command.action;
  if (action == "record") {
    bool overrideTake = !command.overrideTake.empty();
    if (overrideTake) {
      auto* selected = findTake(*system_.Scene, command.overrideTake);
      if (!selected) {
        Status = "Requested take does not exist";
        return;
      }
      system_.CurrentTake = selected;
    }
    RecordMode = true;
    // IPC v1 records into the current take unless a named destination was supplied.
    player_.Record(true);
    if (auto* target = camera(); target && RecordMode && player_.IsRecording) {
      ensureLensRecorder(*target, system_.CurrentTake, system_.LocalTime);
    }
  } else if (action == "play") {
    player_.Play();
  } else if (action == "stop" || action == "pause") {
    player_.Stop();
  } else if (action == "goto_start") {
    player_.GotoStart();
  } else if (action == "goto_end") {
    player_.GotoEnd();
  } else if (action == "step_back") {
    player_.StepBackward();
  } else if (action == "step_forward") {
    player_.StepForward();
  } else if (action == "toggle_loop") {
    player_.LoopMode = player_.LoopMode == kFBTransportNoLoop ? kFBTransportLoopCurrentTake : kFBTransportNoLoop;
  } else if (action == "goto_frame") {
    FBTime t;
    t.SetFrame(command.frame, player_.GetTransportFps());
    player_.Goto(t);
  }
}

void ORDeviceVCam::handleJoystickConfig(const ipc::SetJoystickConfig& command) {
  localFlight_ = command.localFlight;
  moveSpeed_ = std::clamp(command.moveSpeed, 0.1f, 5.0f);
  lookSpeed_ = std::clamp(command.lookSpeed, 0.1f, 5.0f);
}

void ORDeviceVCam::handleTakeAction(const ipc::TakeAction& command) {
  if (command.name.empty() || (command.action != "select" && command.action != "create")) {
    return;
  }
  auto* take = findTake(*system_.Scene, command.name);
  if (!take && command.action == "create") {
    FBTake* current = system_.CurrentTake;
    take = new FBTake(command.name.c_str());
    if (current) {
      take->LocalTimeSpan = static_cast<FBTimeSpan>(current->LocalTimeSpan);
    }
    system_.Scene->Takes.Add(take);
  }
  if (take) {
    system_.CurrentTake = take;
  }
}

void ORDeviceVCam::loadBookmarks() {
  bookmarks_.clear();
  activeBookmarkId_.clear();
  nextBookmarkIndex_ = 1;
  const char* saved = BookmarksJson;
  if (!saved || !*saved) {
    return;
  }
  try {
    const auto json = nlohmann::json::parse(saved);
    bookmarks_ = json.at("bookmarks").get<decltype(bookmarks_)>();
    activeBookmarkId_ = json.value("activeBookmarkId", "");
    nextBookmarkIndex_ = json.value("nextBookmarkIndex", uint64_t{1});
    for (const auto& b : bookmarks_) {
      nextBookmarkIndex_ = std::max(nextBookmarkIndex_, b.index + 1);
    }
  } catch (const nlohmann::json::exception&) {
    Status = "Invalid saved bookmarks";
  }
}

void ORDeviceVCam::storeBookmarks() {
  const nlohmann::json saved{{"bookmarks", bookmarks_}, {"activeBookmarkId", activeBookmarkId_},
                             {"nextBookmarkIndex", nextBookmarkIndex_}};
  BookmarksJson = saved.dump().c_str();
}

void ORDeviceVCam::handleBookmarkAction(const ipc::BookmarkAction& command) {
  auto* target = camera();
  if (command.action == "save") {
    ipc::BookmarkInfo b;
    if (target) {
      readCamera(*target, b);
    } else {
      std::lock_guard lock(sampleMutex_);
      if (sample_.valid) {
        readPose(pendingMatrix_, pendingMatrix_, b);
      }
    }
    b.index = nextBookmarkIndex_++;
    b.id = std::format("bm-{}", b.index);
    b.name = command.name.empty() ? std::format("Bookmark {}", b.index) : command.name;
    activeBookmarkId_ = b.id;
    bookmarks_.push_back(std::move(b));
    storeBookmarks();
    return;
  }
  if (bookmarks_.empty()) {
    return;
  }
  const bool step = command.action == "step";
  auto it = std::ranges::find(bookmarks_, step ? activeBookmarkId_ : command.id, &ipc::BookmarkInfo::id);
  if (step && (command.delta == 1 || command.delta == -1)) {
    const auto count = bookmarks_.end() - bookmarks_.begin();
    const auto base = it == bookmarks_.end() ? (command.delta > 0 ? -1 : 0) : it - bookmarks_.begin();
    it = bookmarks_.begin() + (base + command.delta + count) % count;
  } else if (it == bookmarks_.end() || step) {
    return;
  }
  if (command.action == "delete") {
    if (it->id == activeBookmarkId_) {
      activeBookmarkId_.clear();
    }
    bookmarks_.erase(it);
  } else if (command.action == "recall" || step) {
    {
      std::lock_guard lock(sampleMutex_);
      pendingTeleport_ = *it;
      pendingCamera_ = nullptr;
      sample_.valid = false;
    }
    if (target) {
      applyLensParams(*target, {it->focalLengthMm, it->filmWidthMm, it->filmHeightMm, it->focusDistance, it->aperture});
      const auto& q = it->orientationQuat;
      FBMatrix optical;
      FBQuaternionToMatrix(optical, FBQuaternion(q[0], q[1], q[2], q[3]));
      auto node = cameraNodeMatrix(static_cast<const double*>(optical), it->positionCm);
      target->SetMatrix(node, kModelTransformation, true);
    }
    activeBookmarkId_ = it->id;
  } else {
    return;
  }
  storeBookmarks();
}

ipc::MobuState ORDeviceVCam::readState() {
  ipc::MobuState state;
  state.connected = connected_;
  if (auto* target = camera()) {
    ipc::BookmarkInfo live;
    readCamera(*target, live);
    state.cameraName = static_cast<const char*>(target->LongName);
    state.focalLengthMm = live.focalLengthMm;
    state.filmWidthMm = live.filmWidthMm;
    state.filmHeightMm = live.filmHeightMm;
    state.focusDistance = live.focusDistance;
    state.aperture = live.aperture;
    state.positionCm = live.positionCm;
    state.panDeg = live.eulerDeg[0];
    state.tiltDeg = live.eulerDeg[1];
    state.rollDeg = live.eulerDeg[2];
    if (target->ApertureMode == kFBApertureFocalLength && live.focalLengthMm > 0 && live.filmWidthMm > 0) {
      state.fovDeg = 2.0 * std::atan2(live.filmWidthMm / 2.0, live.focalLengthMm) * (180.0 / std::numbers::pi);
    } else {
      state.fovDeg = target->FieldOfView;
    }
  }
  const auto rate = player_.GetTransportFps();
  FBTime time = system_.LocalTime;
  state.currentFrame = time.GetFrame(rate);
  state.timecode = static_cast<const char*>(time.GetTimeString(rate, FBTime::eSMPTE));
  state.fps = player_.GetTransportFpsValue(rate);
  state.isPlaying = player_.IsPlaying;
  state.isRecording = player_.IsRecording;
  state.isLooping = player_.LoopMode != kFBTransportNoLoop;
  const auto scale = static_cast<FBVector3d>(AxisScale);
  for (int i = 0; i < 3; ++i) {
    state.axisScale[i] = static_cast<float>(scale[i]);
  }
  state.posCutoff = static_cast<float>(PositionCutoff);
  state.rotCutoff = static_cast<float>(RotationCutoff);
  state.killRoll = KillRoll;
  state.hold = Hold;
  state.localFlight = localFlight_;
  state.moveSpeed = moveSpeed_;
  state.lookSpeed = lookSpeed_;
  auto& takes = system_.Scene->Takes;
  for (int i = 0; i < takes.GetCount(); ++i) {
    FBTake* take = takes[i];
    FBTimeSpan span = take->LocalTimeSpan;
    state.takes.push_back({static_cast<const char*>(take->Name), span.GetStart().GetFrame(rate),
                           span.GetStop().GetFrame(rate)});
  }
  state.bookmarks = bookmarks_;
  state.activeBookmarkId = activeBookmarkId_;
  if (FBTake* take = system_.CurrentTake) {
    state.takeName = static_cast<const char*>(take->Name);
    FBTimeSpan span = take->LocalTimeSpan;
    state.startFrame = span.GetStart().GetFrame(rate);
    state.stopFrame = span.GetStop().GetFrame(rate);
  }
  const auto stats = captureStats();
  state.captureMode = stats.mode;
  state.captureTransport = stats.transport;
  state.captureWidth = stats.width;
  state.captureHeight = stats.height;
  return state;
}
