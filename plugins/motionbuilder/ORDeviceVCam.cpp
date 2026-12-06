#include "ORDeviceVCam.h"

#include <algorithm>

using namespace vcam;

FBDeviceImplementation(ORDeviceVCam);
FBRegisterDevice("ORDeviceVCam", ORDeviceVCam, "Unreal VCam", "Unreal VCam camera and viewport", FB_DEFAULT_SDK_ICON);

namespace {
constexpr double mmPerInch = 25.4;
int dimension(int value) { return std::clamp(value, 320, 3840) & ~1; }
void setCameraResolution(FBCamera& camera, int width, int height) {
  camera.FrameSizeMode = kFBFrameSizeFixedResolution;
  camera.ResolutionMode = kFBResolutionCustom;
  camera.ResolutionWidth = width;
  camera.ResolutionHeight = height;
}
}

bool ORDeviceVCam::FBCreate() {
  FBPropertyPublish(this, TargetCamera, "Target Camera", nullptr, nullptr);
  TargetCamera.SetSingleConnect(true);
  TargetCamera.SetFilter(FBCamera::GetInternalClassId());
  FBPropertyPublish(this, CaptureMode, "Capture Mode", nullptr, nullptr);
  FBPropertyPublish(this, ForceShm, "Force PBO/SHM", nullptr, nullptr);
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
  return true;
}

void ORDeviceVCam::stop() {
  active_ = false;
  client_.stop();
  poses_.close();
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

VCamCaptureSettings ORDeviceVCam::settings() {
  return {static_cast<VCamMode>(static_cast<int>(CaptureMode)),
          ForceShm ? GlTransport::SharedMemory : GlTransport::Auto,
          dimension(Width), dimension(Height), std::clamp(static_cast<int>(MaxFps), 1, 240)};
}

VCamCaptureStats ORDeviceVCam::captureStats() {
  std::lock_guard lock(statsMutex_);
  return stats_;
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
    configuredCamera_ = nullptr;
    lastPoseTime_ = 0;
    hasSequence_ = zeroLevel_ = false;
    std::lock_guard lock(sampleMutex_);
    sample_ = {};
    lastRecorded_ = 0;
  }
  if (zeroRequested_.exchange(false)) {
    modifiers_.triggerZeroOut();
  }
  auto* target = camera();
  const int width = dimension(Width), height = dimension(Height);
  if (target != configuredCamera_ || width != configuredWidth_ || height != configuredHeight_) {
    if (target) {
      setCameraResolution(*target, width, height);
    }
    configuredCamera_ = target;
    configuredWidth_ = width;
    configuredHeight_ = height;
  }
  std::optional<ModifiedCameraPose> latest;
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
    if (!(packet->flags & kHasControl)) {
      latest.reset();
      zeroLevel_ = false;
      std::lock_guard lock(sampleMutex_);
      sample_.valid = false;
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
  if (!latest || !Live) {
    return;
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
  FBVector3d t, r;
  if (target) {
    target->SetMatrix(node, kModelTransformation, true);
    target->GetVector(t, kModelTranslation, false);
    target->GetVector(r, kModelRotation, false);
    if (RecordMode && player_.IsRecording) {
      const FBTime time = system_.LocalTime;
      target->Translation.SetAnimated(true);
      target->Rotation.SetAnimated(true);
      target->Translation.GetAnimationNode()->KeyAdd(time, t);
      target->Rotation.GetAnimationNode()->KeyAdd(time, r);
    }
  } else {
    FBMatrixToRotation(r, node);
    t = FBVector3d(node(3, 0), node(3, 1), node(3, 2));
  }
  std::lock_guard lock(sampleMutex_);
  sample_ = {{t[0], t[1], t[2]}, {r[0], r[1], r[2]}, lastSequence_, true};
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
  if (!active_) {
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

void ORDeviceVCam::handle(const nlohmann::json& j) {
  const auto type = j.at("type").get<std::string>();
  if (type == ipc::SetResolution::type) {
    const auto value = j.get<ipc::SetResolution>();
    Width = dimension(static_cast<int>(std::min(value.width, 3840u)));
    Height = dimension(static_cast<int>(std::min(value.height, 3840u)));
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
