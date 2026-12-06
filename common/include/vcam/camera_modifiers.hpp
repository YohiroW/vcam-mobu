#pragma once

#include "vcam/one_euro_filter.hpp"

namespace vcam {

struct CameraModifierParams {
  PositionCm axisScale{1, 1, 1};
  bool killRoll{};
  double posMinCutoff{}, posBeta{}, rotMinCutoff{}, rotBeta{};
  bool localFlight{};
  double moveSpeed{1.0}, lookSpeed{1.0};
  std::array<float, 3> joystickMove{};
  std::array<float, 2> joystickLook{};
};

struct ModifiedCameraPose {
  PositionCm positionCm{};
  Quaternion orientation{kIdentityQuat};
  std::array<float, 16> opticalColMajor{};
};

class CameraModifierChain {
public:
  CameraModifierParams params;
  void triggerZeroOut() noexcept;
  void onStreamResumed() noexcept;
  void setHold(bool held) noexcept;
  void teleportTo(PositionCm targetPos, Quaternion targetOrientation) noexcept;
  ModifiedCameraPose stepWithoutPose(double dtSec) noexcept;
  ModifiedCameraPose apply(PositionCm positionCm, Quaternion orientation, double dtSec) noexcept;

private:
  void advanceJoystick(double dtSec) noexcept;
  ModifiedCameraPose evaluate(double dtSec) noexcept;
  PositionCm stagePosition(PositionCm raw) const noexcept;
  PositionCm rawPosition_{};
  Quaternion rawOrientation_{kIdentityQuat};
  PositionCm rawAnchor_{}, stageAnchor_{};
  Quaternion rotationOffset_{kIdentityQuat};
  OneEuroFilter3D positionFilter_;
  OneEuroQuatFilter rotationFilter_;
  ModifiedCameraPose last_;
  bool hasOutput_{}, held_{}, releasePending_{}, zeroPending_{}, teleportPending_{};
};

} // namespace vcam
