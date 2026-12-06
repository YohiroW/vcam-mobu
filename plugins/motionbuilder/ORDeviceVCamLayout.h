#pragma once
#include "ORDeviceVCam.h"
#include <fbcontrols/fbdevicelayout.h>
#include <string>
#include <vector>

class ORDeviceVCamLayout : public FBDeviceLayout {
  FBDeviceLayoutDeclare(ORDeviceVCamLayout, FBDeviceLayout);
public:
  bool FBCreate() override;
  void FBDestroy() override;
private:
  void refresh(HISender, HKEvent);
  void buildCameraGroup();
  void buildModifierGroup();
  void buildCleanupGroup();
  void setCallbacks(bool add);
  void onControl(HISender, HKEvent);
  void refreshCameras();
  void chooseCamera();
  ORDeviceVCam* device_{};
  FBLayout telemetry_, cameraGroup_, modifierGroup_, cleanupGroup_;
  FBLabel status_, video_, pose_;
  FBLabel cameraLabel_, modeLabel_, sizeLabel_, times_, fpsLabel_, scaleLabel_, posLabel_, rotLabel_;
  FBList cameras_, modes_;
  FBEditNumber width_, height_, fps_, posCutoff_, rotCutoff_;
  FBEditVector scale_;
  FBButton create_, detach_, autoDetach_, forceShm_, hold_, killRoll_, zero_, reset_;
  FBButton autoCleanup_, unwrap_, smooth_, reduce_, cleanLast_, cleanFull_, restore_;
  FBLabel windowLabel_, posToleranceLabel_, rotToleranceLabel_, cleanupSummary_;
  FBEditNumber window_, posTolerance_, rotTolerance_;
  double lastWindow_{}, lastPosTolerance_{}, lastRotTolerance_{};
  bool refreshing_{}, firstRefresh_{true};
  int lastCameraIndex_{-1}, lastMode_{}, lastWidth_{}, lastHeight_{}, lastMaxFps_{};
  double lastPosCutoff_{}, lastRotCutoff_{};
  FBVector3d lastAxisScale_;
  bool lastHold_{}, lastKillRoll_{}, lastForceShm_{}, lastAutoDetach_{};
  std::vector<std::string> names_;
  std::chrono::steady_clock::time_point nextRefresh_{};
};
