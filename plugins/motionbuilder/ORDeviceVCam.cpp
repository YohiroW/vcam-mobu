#include "ORDeviceVCam.h"

#include <algorithm>
#include <format>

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
  resetStream_ = true;
  active_ = true;
  Status = "Waiting for gateway";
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
  }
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
    lastPoseTime_ = 0;
    hasSequence_ = zeroLevel_ = false;
    std::lock_guard lock(sampleMutex_);
    clearPoseStream();
  }
  if (zeroRequested_.exchange(false)) {
    modifiers_.triggerZeroOut();
  }
  std::optional<ModifiedCameraPose> latest;
  uint64_t received = 0;
  // Drain a burst in order so release and zero-out edges survive dropped display frames.
  for (int n = 0; n < 256; ++n) {
    auto packet = poses_.tryReceive();
    if (!packet) {
      break;
    }
    if (hasSequence_ && packet->seq <= lastSequence_) {
      continue;
    }
    hasSequence_ = true;
    lastSequence_ = packet->seq;
    ++received;
    if (!(packet->flags & kHasControl)) {
      latest.reset();
      zeroLevel_ = false;
      continue;
    }
    const auto scale = static_cast<FBVector3d>(AxisScale);
    for (int i = 0; i < 3; ++i) {
      modifiers_.params.axisScale[i] = scale[i] * packet->axisScale[i];
    }
    modifiers_.params.killRoll = KillRoll || (packet->flags & kKillRoll);
    modifiers_.setHold(Hold || (packet->flags & kHold));
    modifiers_.params.posMinCutoff = packet->posCutoff > 0 ? packet->posCutoff : static_cast<double>(PositionCutoff);
    modifiers_.params.rotMinCutoff = packet->rotCutoff > 0 ? packet->rotCutoff : static_cast<double>(RotationCutoff);
    const bool zero = (packet->flags & kZeroOutPulse) != 0;
    if (zero && !zeroLevel_) {
      modifiers_.triggerZeroOut();
    }
    zeroLevel_ = zero;
    FBMatrix optical;
    const auto& m = packet->mobuOpticalColMajor;
    std::copy(m.begin(), m.end(), static_cast<double*>(optical));
    FBQuaternion q;
    FBMatrixToQuaternion(q, optical);
    const double dt = packet->timestampSec - lastPoseTime_;
    latest = modifiers_.apply({m[12], m[13], m[14]}, {q[0], q[1], q[2], q[3]},
                              dt > 0 && dt < 1 ? dt : 1.0 / 60);
    lastPoseTime_ = packet->timestampSec;
    AckOneSampleReceived();
  }
  if (!received) {
    return;
  }
  const auto now = Clock::now();
  {
    std::lock_guard lock(sampleMutex_);
    if (!active_ || resetStream_) {
      return;
    }
    poseStats_.packets += received;
    if (lastPacketTime_ == Clock::time_point{} || now - lastPacketTime_ >= std::chrono::seconds(1)) {
      rateStart_ = now;
      rateStartPackets_ = poseStats_.packets;
      poseStats_.poseHz = 0;
    }
    lastPacketTime_ = now;
    const double seconds = std::chrono::duration<double>(now - rateStart_).count();
    if (seconds >= 0.5) {
      poseStats_.poseHz = (poseStats_.packets - rateStartPackets_) / seconds;
      rateStart_ = now;
      rateStartPackets_ = poseStats_.packets;
    }
    if (!latest) {
      sample_.valid = poseStats_.valid = false;
      pendingCamera_ = nullptr;
      return;
    }
  }
  // FBMatrix's contiguous columns match OpenGL. An unconstrained camera model's
  // local +X looks forward: [right, up, -forward, pos] -> [forward, up, right, pos].
  FBMatrix node;
  const auto& optical = latest->opticalColMajor;
  for (int i = 0; i < 3; ++i) {
    node(0, i) = -optical[8 + i];
    node(1, i) = optical[4 + i];
    node(2, i) = optical[i];
    node(3, i) = optical[12 + i];
  }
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
  const Sample pose{{local(3, 0), local(3, 1), local(3, 2)}, {r[0], r[1], r[2]}, lastSequence_, true};
  const bool live = Live;
  FBTake* take = nullptr;
  FBTime time;
  if (live && target && RecordMode && player_.IsRecording) {
    take = system_.CurrentTake;
    time = system_.LocalTime;
  }
  std::lock_guard lock(sampleMutex_);
  if (!active_ || resetStream_) {
    return;
  }
  poseStats_.translationCm = pose.translation;
  poseStats_.rotationDeg = pose.rotation;
  poseStats_.valid = true;
  if (!live) {
    sample_.valid = false;
    pendingCamera_ = nullptr;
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
  if (take) {
    pendingKeys_.push_back({target, take, time, pose});
  }
}

void ORDeviceVCam::applyCameraUpdates() {
  FBCamera* sampledCamera;
  FBMatrix world;
  std::deque<CameraKey> keys;
  {
    std::lock_guard lock(sampleMutex_);
    if (!pendingCamera_ && pendingKeys_.empty()) {
      return;
    }
    sampledCamera = pendingCamera_;
    pendingCamera_ = nullptr;
    world = pendingMatrix_;
    keys.swap(pendingKeys_);
  }
  auto* target = camera();
  if (!target) {
    return;
  }
  if (target == sampledCamera && Live) {
    target->SetMatrix(world, kModelTransformation, true);
  }
  FBTake* take = system_.CurrentTake;
  for (auto& key : keys) {
    if (key.camera == target && key.take == take) {
      target->Translation.SetAnimated(true);
      target->Rotation.SetAnimated(true);
      target->Translation.GetAnimationNode()->KeyAdd(key.time, key.sample.translation.data());
      target->Rotation.GetAnimationNode()->KeyAdd(key.time, key.sample.rotation.data());
    }
  }
}

bool ORDeviceVCam::AnimationNodeNotify(FBAnimationNode* node, FBEvaluateInfo* info) {
  Sample sample;
  {
    std::lock_guard lock(sampleMutex_);
    sample = sample_;
  }
  if (!active_ || !Live || !sample.valid) {
    return false;
  }
  if (node == translation_) {
    return node->WriteData(sample.translation.data(), info);
  }
  if (node == rotation_) {
    return node->WriteData(sample.rotation.data(), info);
  }
  return false;
}

void ORDeviceVCam::DeviceIONotify(kDeviceIOs action, FBDeviceNotifyInfo& info) {
  if (!active_ || action != kIOPlayModeRead || !RecordMode) {
    return;
  }
  Sample sample;
  {
    std::lock_guard lock(sampleMutex_);
    if (!sample_.valid || lastRecorded_ == sample_.sequence) {
      return;
    }
    sample = sample_;
    lastRecorded_ = sample.sequence;
  }
  auto time = info.GetLocalTime();
  if (auto* node = translation_->GetAnimationToRecord()) {
    node->KeyAdd(time, sample.translation.data());
  }
  if (auto* node = rotation_->GetAnimationToRecord()) {
    node->KeyAdd(time, sample.rotation.data());
  }
}

void ORDeviceVCam::onIdle(HISender, HKEvent) {
  updateCameraBinding();
  applyCameraUpdates();
  if (!active_) {
    updateInformation();
    return;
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
      resetStream_ = true;
    } else {
      try {
        handle(std::get<nlohmann::json>(event));
      } catch (const nlohmann::json::exception&) {
        Status = "Invalid gateway message";
      }
    }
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
  const auto now = std::chrono::steady_clock::now();
  if (now >= nextReport_ || stateDirty_) {
    reportState();
    stateDirty_ = false;
    nextReport_ = now + std::chrono::seconds(1);
  }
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

void ORDeviceVCam::handle(const nlohmann::json& j) {
  const auto type = j.at("type").get<std::string>();
  if (type == ipc::SetResolution::type) {
    const auto value = j.get<ipc::SetResolution>();
    Width = captureDimension(static_cast<int>(std::min(value.width, 3840u)));
    Height = captureDimension(static_cast<int>(std::min(value.height, 3840u)));
  } else if (type == ipc::SetCameraParams::type) {
    const auto p = j.get<ipc::SetCameraParams>();
    if (auto* target = camera()) {
      if (p.filmWidthMm > 0 && p.filmHeightMm > 0) {
        target->FilmBackType = kFBFilmBackCustom;
        target->FilmSizeWidth = p.filmWidthMm / mmPerInch;
        target->FilmSizeHeight = p.filmHeightMm / mmPerInch;
      }
      if (p.focalLengthMm > 0) {
        target->ApertureMode = kFBApertureFocalLength;
        target->FocalLength = p.focalLengthMm;
      }
      if (p.focusDistance > 0) {
        target->FocusDistanceSource = kFBFocusDistanceSpecificDistance;
        target->FocusSpecificDistance = p.focusDistance;
      }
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
      auto& takes = system_.Scene->Takes;
      FBTake* selected = nullptr;
      for (int i = 0; i < takes.GetCount(); ++i) {
        if (command.overrideTake == static_cast<const char*>(takes[i]->Name)) {
          selected = takes[i];
          break;
        }
      }
      if (!selected) {
        Status = "Requested take does not exist";
        return;
      }
      system_.CurrentTake = selected;
    }
    RecordMode = true;
    // IPC v1 records into the current take unless a named destination was supplied.
    player_.Record(true);
  } else if (action == "play") {
    player_.Play();
  } else if (action == "stop" || action == "pause") {
    player_.Stop();
  } else if (action == "goto_start") {
    player_.GotoStart();
  } else if (action == "goto_frame") {
    FBTime t;
    t.SetFrame(command.frame, player_.GetTransportFps());
    player_.Goto(t);
  }
}

void ORDeviceVCam::reportState() {
  ipc::MobuState state;
  state.connected = connected_;
  if (auto* target = camera()) {
    state.cameraName = static_cast<const char*>(target->LongName);
    state.focalLengthMm = target->FocalLength;
    state.filmWidthMm = target->FilmSizeWidth * mmPerInch;
    state.filmHeightMm = target->FilmSizeHeight * mmPerInch;
    state.fovDeg = target->FieldOfView;
  }
  const auto rate = player_.GetTransportFps();
  FBTime time = system_.LocalTime;
  state.currentFrame = time.GetFrame(rate);
  state.timecode = static_cast<const char*>(time.GetTimeString(rate, FBTime::eSMPTE));
  state.fps = player_.GetTransportFpsValue(rate);
  state.isPlaying = player_.IsPlaying;
  state.isRecording = player_.IsRecording;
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
  client_.sendJson(makeIpcJson(state));
}
