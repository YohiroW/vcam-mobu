#pragma once

#include "vcam/one_euro_filter.hpp"

namespace vcam {

struct CameraModifierParams {
  PositionCm axisScale{1, 1, 1};
  bool killRoll{};
  double posMinCutoff{}, posBeta{}, rotMinCutoff{}, rotBeta{};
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
  void setHold(bool held) noexcept;
  ModifiedCameraPose apply(PositionCm positionCm, Quaternion orientation, double dtSec) noexcept;

private:
  PositionCm rawAnchor_{}, stageAnchor_{};
  Quaternion rotationOffset_{kIdentityQuat};
  OneEuroFilter3D positionFilter_;
  OneEuroQuatFilter rotationFilter_;
  ModifiedCameraPose last_;
  bool hasOutput_{}, held_{}, releasePending_{}, zeroPending_{};
};

} // namespace vcam
