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
  void chooseCamera(HISender, HKEvent);
  void chooseMode(HISender, HKEvent);
  void zeroOut(HISender, HKEvent);
  void row(const char* id, FBVisualComponent& control, int y, int left = 8);
  ORDeviceVCam* device_{};
  FBLabel cameraLabel_, modeLabel_, status_, video_;
  FBList cameras_, modes_;
  FBEditProperty width_, height_, fps_, shm_, hold_, killRoll_, scale_;
  FBButton zero_;
  bool refreshing_{};
  std::vector<std::string> names_;
  std::chrono::steady_clock::time_point nextRefresh_{};
};
