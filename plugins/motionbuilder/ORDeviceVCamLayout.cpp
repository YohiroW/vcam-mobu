#include "ORDeviceVCamLayout.h"
#include <format>

FBDeviceLayoutImplementation(ORDeviceVCamLayout);
FBRegisterDeviceLayout(ORDeviceVCamLayout, "ORDeviceVCam", FB_DEFAULT_SDK_ICON);

void ORDeviceVCamLayout::row(const char* id, FBVisualComponent& control, int y, int left) {
  AddRegion(id, id, left, kFBAttachLeft, "", 1, y, kFBAttachTop, "", 1,
            -8, kFBAttachRight, "", 1, 22, kFBAttachNone, "", 1);
  SetControl(id, control);
}

bool ORDeviceVCamLayout::FBCreate() {
  device_ = static_cast<ORDeviceVCam*>(static_cast<FBDevice*>(Device));
  row("Status", status_, 4);
  row("Video", video_, 27);
  cameraLabel_.Caption = "Target camera";
  modeLabel_.Caption = "Capture mode";
  row("CameraLabel", cameraLabel_, 56);
  row("Camera", cameras_, 56, 120);
  row("ModeLabel", modeLabel_, 80);
  row("Mode", modes_, 80, 120);
  cameras_.Style = kFBDropDownList;
  modes_.Style = kFBDropDownList;
  modes_.Items.Add("Auto");
  modes_.Items.Add("OffscreenCamera");
  modes_.Items.Add("MainViewport");
  auto edit = [&](const char* name, FBEditProperty& editor, FBProperty& prop, int y) {
    row(name, editor, y);
    editor.Property = &prop;
    editor.CaptionSize = 112;
  };
  edit("Width", width_, device_->Width, 106);
  edit("Height", height_, device_->Height, 130);
  edit("Rate", fps_, device_->MaxFps, 154);
  edit("Transport", shm_, device_->ForceShm, 178);
  edit("Hold", hold_, device_->Hold, 206);
  edit("KillRoll", killRoll_, device_->KillRoll, 230);
  edit("Scale", scale_, device_->AxisScale, 254);
  row("Zero", zero_, 280);
  zero_.Caption = "Zero Out";
  cameras_.OnChange.Add(this, (FBCallback)&ORDeviceVCamLayout::chooseCamera);
  modes_.OnChange.Add(this, (FBCallback)&ORDeviceVCamLayout::chooseMode);
  zero_.OnClick.Add(this, (FBCallback)&ORDeviceVCamLayout::zeroOut);
  OnIdle.Add(this, (FBCallback)&ORDeviceVCamLayout::refresh);
  refresh(nullptr, nullptr);
  return true;
}
void ORDeviceVCamLayout::FBDestroy() {
  OnIdle.Remove(this, (FBCallback)&ORDeviceVCamLayout::refresh);
  cameras_.OnChange.Remove(this, (FBCallback)&ORDeviceVCamLayout::chooseCamera);
  modes_.OnChange.Remove(this, (FBCallback)&ORDeviceVCamLayout::chooseMode);
  zero_.OnClick.Remove(this, (FBCallback)&ORDeviceVCamLayout::zeroOut);
}
void ORDeviceVCamLayout::refresh(HISender, HKEvent) {
  const auto now = std::chrono::steady_clock::now();
  if (now < nextRefresh_) {
    return;
  }
  nextRefresh_ = now + std::chrono::milliseconds(400);
  refreshing_ = true;
  auto* selected = device_->camera();
  auto& cameras = FBSystem::TheOne().Scene->Cameras;
  std::vector<std::string> names{"Select camera"};
  int index = 0;
  for (int i = 0; i < cameras.GetCount(); ++i) {
    auto* camera = cameras[i];
    if (camera->SystemCamera) {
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
  }
  cameras_.ItemIndex = index;
  modes_.ItemIndex = static_cast<int>(device_->CaptureMode);
  status_.Caption = static_cast<const char*>(device_->Status);
  const auto s = device_->captureStats();
  video_.Caption = std::format("{}   {}   {} x {}   {:.1f} fps   {} frames",
                               s.mode, s.transport, s.width, s.height, s.fps, s.frames).c_str();
  refreshing_ = false;
}
void ORDeviceVCamLayout::chooseCamera(HISender, HKEvent) {
  const int index = cameras_.ItemIndex;
  if (refreshing_ || index < 0 || static_cast<size_t>(index) >= names_.size()) {
    return;
  }
  auto& scene = FBSystem::TheOne().Scene->Cameras;
  if (index == 0) {
    device_->TargetCamera.Clear();
    return;
  }
  for (int i = 0; i < scene.GetCount(); ++i) {
    if (!scene[i]->SystemCamera && names_[index] == static_cast<const char*>(scene[i]->LongName)) {
      device_->TargetCamera.Clear();
      device_->TargetCamera.Add(scene[i]);
      return;
    }
  }
}
void ORDeviceVCamLayout::chooseMode(HISender, HKEvent) {
  if (!refreshing_) {
    device_->CaptureMode = static_cast<int>(modes_.ItemIndex);
  }
}
void ORDeviceVCamLayout::zeroOut(HISender, HKEvent) { device_->zeroOut(); }
