#include "ORDeviceVCamLayout.h"

#include <format>

FBDeviceLayoutImplementation(ORDeviceVCamLayout);
FBRegisterDeviceLayout(ORDeviceVCamLayout, "ORDeviceVCam", FB_DEFAULT_SDK_ICON);

namespace {
struct Edge {
  FBAttachType anchor;
  int offset;
};
constexpr Edge left(int offset) { return {kFBAttachLeft, offset}; }
constexpr Edge middle(int offset) { return {kFBAttachCenter, offset}; }
constexpr Edge right(int offset) { return {kFBAttachRight, offset}; }

void place(FBLayout& layout, const char* name, FBVisualComponent& control,
           int y, Edge start, Edge end, int height = 22) {
  layout.AddRegion(name, name, start.offset, start.anchor, "", 1, y, kFBAttachTop, "", 1,
                   end.offset, end.anchor, "", 1, height, kFBAttachNone, "", 1);
  layout.SetControl(name, control);
}

void label(FBLayout& layout, FBLabel& control, const char* title, int y, int width) {
  control.Caption = title;
  place(layout, title, control, y, left(6), left(width));
}

void button(FBButton& control, const char* caption, FBButtonStyle style) {
  control.Style = style;
  control.Caption = caption;
}

void number(FBEditNumber& control, double precision, double min, double max,
            double smallStep, double largeStep) {
  control.Precision = precision;
  control.Min = min;
  control.Max = max;
  control.SmallStep = smallStep;
  control.LargeStep = largeStep;
}

void setCaption(FBLabel& label, const std::string& text) {
  const char* current = label.Caption;
  if (!current || text != current) {
    label.Caption = text.c_str();
  }
}
}

bool ORDeviceVCamLayout::FBCreate() {
  device_ = static_cast<ORDeviceVCam*>(static_cast<FBDevice*>(Device));
  place(*this, "Telemetry", telemetry_, 3, left(4), right(-4), 62);
  SetBorder("Telemetry", kFBEmbossBorder, false, true, 1, 0, 90, 0);
  place(telemetry_, "Status", status_, 1, left(6), right(-6), 18);
  place(telemetry_, "Stream", video_, 20, left(6), right(-6), 18);
  place(telemetry_, "Pose", pose_, 39, left(6), right(-6), 18);

  place(*this, "Camera & Capture", cameraGroup_, 68, left(4), middle(-2), 210);
  place(*this, "Modifiers & Filtering", modifierGroup_, 68, middle(2), right(-4), 210);
  SetBorder("Camera & Capture", kFBEmbossBorder, true, true, 1, 0, 90, 0);
  SetBorder("Modifiers & Filtering", kFBEmbossBorder, true, true, 1, 0, 90, 0);
  buildCameraGroup();
  buildModifierGroup();
  place(*this, "Curve Cleanup", cleanupGroup_, 282, left(4), right(-4), 150);
  SetBorder("Curve Cleanup", kFBEmbossBorder, true, true, 1, 0, 90, 0);
  buildCleanupGroup();
  refresh(nullptr, nullptr);
  setCallbacks(true);
  return true;
}

void ORDeviceVCamLayout::buildCameraGroup() {
  auto& group = cameraGroup_;
  constexpr int field = 83;
  label(group, cameraLabel_, "Target Camera", 14, field);
  cameras_.Style = kFBDropDownList;
  place(group, "Camera", cameras_, 14, left(field), right(-6));

  button(create_, "Create VCam Camera", kFBPushButton);
  button(detach_, "Detach Interest", kFBPushButton);
  place(group, "Create", create_, 40, left(6), middle(14));
  place(group, "Detach", detach_, 40, middle(18), right(-6));
  button(autoDetach_, "Auto Detach Interest", kFBCheckbox);
  place(group, "AutoDetach", autoDetach_, 66, left(6), right(-6));

  label(group, modeLabel_, "Capture Mode", 92, field);
  modes_.Style = kFBDropDownList;
  modes_.Items.Add("Auto (Offscreen -> Viewport)");
  modes_.Items.Add("OffscreenCamera");
  modes_.Items.Add("MainViewport");
  place(group, "Mode", modes_, 92, left(field), right(-6));

  label(group, sizeLabel_, "Capture Size", 118, field);
  number(width_, 4.0, 320, 3840, 2, 16);
  number(height_, 4.0, 320, 3840, 2, 16);
  width_.Hint = "Width in pixels";
  height_.Hint = "Height in pixels";
  constexpr int sizeMiddle = (field - 6) / 2;
  place(group, "Width", width_, 118, left(field), middle(sizeMiddle - 8));
  times_.Caption = "x";
  times_.Justify = kFBTextJustifyCenter;
  place(group, "Times", times_, 118, middle(sizeMiddle - 8), middle(sizeMiddle + 8));
  place(group, "Height", height_, 118, middle(sizeMiddle + 8), right(-6));

  label(group, fpsLabel_, "Max FPS", 144, field);
  number(fps_, 3.0, 1, 240, 1, 5);
  place(group, "FPS", fps_, 144, left(field), right(-6));
  button(forceShm_, "Force PBO/SHM (CPU Readback)", kFBCheckbox);
  place(group, "ForceShm", forceShm_, 170, left(6), right(-6));
}

void ORDeviceVCamLayout::buildModifierGroup() {
  auto& group = modifierGroup_;
  constexpr int field = 93;
  button(hold_, "Hold (Clutch)", kFBCheckbox);
  button(killRoll_, "Kill Roll", kFBCheckbox);
  place(group, "Hold", hold_, 14, left(6), middle(-2));
  place(group, "KillRoll", killRoll_, 14, middle(2), right(-6));

  label(group, scaleLabel_, "Axis Scale", 40, field);
  place(group, "Scale", scale_, 40, left(field), right(-6));
  label(group, posLabel_, "Pos Cutoff (Hz)", 66, field);
  number(posCutoff_, 4.2, 0, 60, 0.1, 1.0);
  posCutoff_.Hint = "0 disables position smoothing";
  place(group, "PositionCutoff", posCutoff_, 66, left(field), right(-6));
  label(group, rotLabel_, "Rot Cutoff (Hz)", 92, field);
  number(rotCutoff_, 4.2, 0, 60, 0.1, 1.0);
  rotCutoff_.Hint = "0 disables rotation smoothing";
  place(group, "RotationCutoff", rotCutoff_, 92, left(field), right(-6));

  button(zero_, "Zero Out", kFBPushButton);
  button(reset_, "Reset Modifiers", kFBPushButton);
  place(group, "Zero", zero_, 118, left(6), middle(-2));
  place(group, "Reset", reset_, 118, middle(2), right(-6));
}

void ORDeviceVCamLayout::buildCleanupGroup() {
  auto& group = cleanupGroup_;
  button(autoCleanup_, "Auto Cleanup", kFBCheckbox);
  button(unwrap_, "Unwrap Euler", kFBCheckbox);
  button(smooth_, "Smooth", kFBCheckbox);
  button(reduce_, "Reduce Keys", kFBCheckbox);
  place(group, "AutoCleanup", autoCleanup_, 14, left(6), left(110));
  place(group, "Unwrap", unwrap_, 14, left(112), middle(-2));
  place(group, "Smooth", smooth_, 14, middle(2), middle(96));
  place(group, "Reduce", reduce_, 14, middle(100), right(-6));

  label(group, windowLabel_, "Smooth (s)", 40, 84);
  number(window_, 4.3, 0, 0.5, 0.005, 0.05);
  place(group, "Window", window_, 40, left(88), middle(-6));
  label(group, posToleranceLabel_, "Pos Tol (cm)", 66, 84);
  number(posTolerance_, 4.3, 0, 10, 0.01, 0.1);
  place(group, "PosTolerance", posTolerance_, 66, left(88), middle(-6));
  rotToleranceLabel_.Caption = "Rot Tol (deg)";
  place(group, "RotTolLabel", rotToleranceLabel_, 66, middle(2), middle(86));
  number(rotTolerance_, 4.3, 0, 10, 0.01, 0.1);
  place(group, "RotTolerance", rotTolerance_, 66, middle(88), right(-6));

  button(cleanLast_, "Clean Last Rec", kFBPushButton);
  button(cleanFull_, "Clean Full Take", kFBPushButton);
  button(restore_, "Restore Raw", kFBPushButton);
  place(group, "CleanLast", cleanLast_, 92, left(6), left(108));
  place(group, "CleanFull", cleanFull_, 92, left(112), left(216));
  place(group, "Restore", restore_, 92, left(220), left(324));
  place(group, "Result", cleanupSummary_, 118, left(6), right(-6));
}

void ORDeviceVCamLayout::setCallbacks(bool add) {
  auto bind = [&](FBPropertyEvent& event, FBCallback callback) {
    if (add) {
      event.Add(this, callback);
    } else {
      event.Remove(this, callback);
    }
  };
  for (auto* event : {&cameras_.OnChange, &modes_.OnChange, &width_.OnChange, &height_.OnChange,
                      &fps_.OnChange, &scale_.OnChange, &posCutoff_.OnChange, &rotCutoff_.OnChange,
                      &create_.OnClick, &detach_.OnClick, &autoDetach_.OnClick, &forceShm_.OnClick,
                      &hold_.OnClick, &killRoll_.OnClick, &zero_.OnClick, &reset_.OnClick,
                      &autoCleanup_.OnClick, &unwrap_.OnClick, &smooth_.OnClick, &reduce_.OnClick,
                      &cleanLast_.OnClick, &cleanFull_.OnClick, &restore_.OnClick,
                      &window_.OnChange, &posTolerance_.OnChange, &rotTolerance_.OnChange}) {
    bind(*event, (FBCallback)&ORDeviceVCamLayout::onControl);
  }
  bind(OnIdle, (FBCallback)&ORDeviceVCamLayout::refresh);
}

void ORDeviceVCamLayout::FBDestroy() {
  setCallbacks(false);
}

void ORDeviceVCamLayout::refreshCameras() {
  auto* selected = device_->camera();
  auto& cameras = FBSystem::TheOne().Scene->Cameras;
  std::vector<std::string> names{"Select camera"};
  int index = 0;
  for (int i = 0; i < cameras.GetCount(); ++i) {
    auto* camera = cameras[i];
    if (camera->SystemCamera && camera != selected) {
      continue;
    }
    if (camera == selected) {
      index = static_cast<int>(names.size());
    }
    names.emplace_back(static_cast<const char*>(camera->LongName));
  }
  if (names_ != names) {
    names_ = std::move(names);
    cameras_.Items.Clear();
    for (const auto& name : names_) {
      cameras_.Items.Add(name.c_str());
    }
    lastCameraIndex_ = -1;
  }
  if (index != lastCameraIndex_) {
    cameras_.ItemIndex = index;
    lastCameraIndex_ = index;
  }
}

void ORDeviceVCamLayout::refresh(HISender, HKEvent) {
  const auto now = std::chrono::steady_clock::now();
  if (refreshing_ || now < nextRefresh_) {
    return;
  }
  nextRefresh_ = now + std::chrono::milliseconds(200);
  refreshing_ = true;
  refreshCameras();

  auto sync = [&](auto& field, auto value, auto& last) {
    if (firstRefresh_ || value != last) {
      field = value;
      last = value;
    }
  };
  sync(modes_.ItemIndex, int(device_->CaptureMode), lastMode_);
  sync(width_.Value, int(device_->Width), lastWidth_);
  sync(height_.Value, int(device_->Height), lastHeight_);
  sync(fps_.Value, int(device_->MaxFps), lastMaxFps_);
  sync(posCutoff_.Value, double(device_->PositionCutoff), lastPosCutoff_);
  sync(rotCutoff_.Value, double(device_->RotationCutoff), lastRotCutoff_);
  sync(scale_.Value, FBVector3d(device_->AxisScale), lastAxisScale_);
  sync(hold_.State, bool(device_->Hold), lastHold_);
  sync(killRoll_.State, bool(device_->KillRoll), lastKillRoll_);
  sync(forceShm_.State, bool(device_->ForceShm), lastForceShm_);
  sync(autoDetach_.State, bool(device_->AutoDetachInterest), lastAutoDetach_);
  autoCleanup_.State = bool(device_->AutoCleanupCurves);
  unwrap_.State = bool(device_->CleanupUnwrapEuler);
  smooth_.State = bool(device_->CleanupSmooth);
  reduce_.State = bool(device_->CleanupReduceKeys);
  sync(window_.Value, double(device_->CleanupSmoothWindow), lastWindow_);
  sync(posTolerance_.Value, double(device_->CleanupPosTolerance), lastPosTolerance_);
  sync(rotTolerance_.Value, double(device_->CleanupRotTolerance), lastRotTolerance_);
  window_.Enabled = bool(device_->CleanupSmooth);
  posTolerance_.Enabled = bool(device_->CleanupReduceKeys);
  rotTolerance_.Enabled = bool(device_->CleanupReduceKeys);
  cleanLast_.Enabled = device_->hasRecordedRange();
  cleanFull_.Enabled = device_->camera() != nullptr;
  restore_.Enabled = device_->hasCleanupBackup();
  setCaption(cleanupSummary_, device_->cleanupSummary());

  auto* camera = device_->camera();
  const bool hasInterest = device_->hasCameraInterest();
  detach_.Enabled = hasInterest;
  std::string cameraState = "None";
  if (camera) {
    cameraState = std::format("{} ({})", static_cast<const char*>(camera->LongName),
                              hasInterest ? "Interest attached, rotation locked" : "Free");
  }
  setCaption(status_, std::format("Status: {} | Camera: {}", static_cast<const char*>(device_->Status), cameraState));
  const auto stream = device_->captureStats();
  if (stream.width && stream.height) {
    setCaption(video_, std::format("Stream: {} | {} | {} x {} | {:.1f} fps | {} frames",
               stream.mode, stream.transport, stream.width, stream.height, stream.fps, stream.frames));
  } else {
    setCaption(video_, std::format("Stream: {}", stream.mode));
  }
  const auto pose = device_->poseStats();
  if (pose.valid) {
    const auto& t = pose.translationCm;
    const auto& r = pose.rotationDeg;
    setCaption(pose_, std::format("Pose: T({:.1f}, {:.1f}, {:.1f}) cm | R({:.1f}, {:.1f}, {:.1f}) deg | {:.1f} Hz",
                                 t[0], t[1], t[2], r[0], r[1], r[2], pose.poseHz));
  } else {
    setCaption(pose_, "Pose: Waiting for ARKit...");
  }
  firstRefresh_ = false;
  refreshing_ = false;
}

void ORDeviceVCamLayout::chooseCamera() {
  const int index = cameras_.ItemIndex;
  if (index == 0) {
    device_->TargetCamera.Clear();
    lastCameraIndex_ = 0;
    return;
  }
  if (index > 0 && static_cast<size_t>(index) < names_.size()) {
    if (auto* target = FBCast<FBCamera>(FBFindModelByLabelName(names_[index].c_str()))) {
      device_->TargetCamera.Clear();
      device_->TargetCamera.Add(target);
      lastCameraIndex_ = index;
    }
  }
}

void ORDeviceVCamLayout::onControl(HISender sender, HKEvent) {
  if (refreshing_) {
    return;
  }
  auto* control = FBGetFBComponent((HIObject)sender);
  if (!control) {
    return;
  }
  const auto source = control->GetHIObject();
  refreshing_ = true;
  auto commitInteger = [](FBEditNumber& edit, FBPropertyInt& property, int& cache, int value) {
    property = value;
    cache = property;
    if (static_cast<double>(edit.Value) != cache) {
      edit.Value = cache;
    }
  };
  if (source == width_.GetHIObject()) {
    commitInteger(width_, device_->Width, lastWidth_, ORDeviceVCam::captureDimension(int(width_.Value)));
  } else if (source == height_.GetHIObject()) {
    commitInteger(height_, device_->Height, lastHeight_, ORDeviceVCam::captureDimension(int(height_.Value)));
  } else if (source == fps_.GetHIObject()) {
    commitInteger(fps_, device_->MaxFps, lastMaxFps_, int(fps_.Value));
  } else if (source == scale_.GetHIObject()) {
    lastAxisScale_ = scale_.Value;
    device_->AxisScale = lastAxisScale_;
  } else if (source == posCutoff_.GetHIObject()) {
    device_->PositionCutoff = lastPosCutoff_ = posCutoff_.Value;
  } else if (source == rotCutoff_.GetHIObject()) {
    device_->RotationCutoff = lastRotCutoff_ = rotCutoff_.Value;
  } else if (source == hold_.GetHIObject()) {
    device_->Hold = lastHold_ = hold_.State != 0;
  } else if (source == killRoll_.GetHIObject()) {
    device_->KillRoll = lastKillRoll_ = killRoll_.State != 0;
  } else if (source == autoDetach_.GetHIObject()) {
    device_->AutoDetachInterest = lastAutoDetach_ = autoDetach_.State != 0;
  } else if (source == forceShm_.GetHIObject()) {
    device_->ForceShm = lastForceShm_ = forceShm_.State != 0;
  } else if (source == modes_.GetHIObject()) {
    device_->CaptureMode = lastMode_ = modes_.ItemIndex;
  } else if (source == cameras_.GetHIObject()) {
    chooseCamera();
  } else if (source == create_.GetHIObject()) {
    device_->createVCamCamera();
  } else if (source == detach_.GetHIObject()) {
    device_->detachCameraInterest();
  } else if (source == zero_.GetHIObject()) {
    device_->zeroOut();
  } else if (source == reset_.GetHIObject()) {
    device_->resetModifiers();
  } else if (source == autoCleanup_.GetHIObject()) {
    device_->AutoCleanupCurves = autoCleanup_.State != 0;
  } else if (source == unwrap_.GetHIObject()) {
    device_->CleanupUnwrapEuler = unwrap_.State != 0;
  } else if (source == smooth_.GetHIObject()) {
    device_->CleanupSmooth = smooth_.State != 0;
  } else if (source == reduce_.GetHIObject()) {
    device_->CleanupReduceKeys = reduce_.State != 0;
  } else if (source == window_.GetHIObject()) {
    device_->CleanupSmoothWindow = window_.Value;
  } else if (source == posTolerance_.GetHIObject()) {
    device_->CleanupPosTolerance = posTolerance_.Value;
  } else if (source == rotTolerance_.GetHIObject()) {
    device_->CleanupRotTolerance = rotTolerance_.Value;
  } else if (source == cleanLast_.GetHIObject()) {
    device_->cleanupLastRecordedRange();
  } else if (source == cleanFull_.GetHIObject()) {
    device_->cleanupFullTake();
  } else if (source == restore_.GetHIObject()) {
    device_->restoreRaw();
  }
  device_->notifyStateChanged();
  refreshing_ = false;
  nextRefresh_ = {};
  refresh(nullptr, nullptr);
}
