#include "vcam/camera_modifiers.hpp"
#include "quaternion_math.hpp"

namespace vcam {
namespace {

double heading(Quaternion q) {
  const auto back = detail::rotate(q, {0, 0, 1});
  if (std::hypot(back[0], back[2]) > 1e-8) {
    return std::atan2(back[0], back[2]);
  }
  const auto right = detail::rotate(q, {1, 0, 0});
  return std::atan2(-right[2], right[0]);
}

Quaternion yawRotation(double yaw) {
  return {0, std::sin(yaw / 2), 0, std::cos(yaw / 2)};
}

Quaternion withoutRoll(Quaternion q) {
  const auto back = detail::rotate(q, {0, 0, 1});
  const double pitch = std::atan2(-back[1], std::hypot(back[0], back[2]));
  return detail::product(yawRotation(heading(q)), {std::sin(pitch / 2), 0, 0, std::cos(pitch / 2)});
}

std::array<float, 16> matrix(PositionCm pos, Quaternion q) {
  std::array<float, 16> result{};
  for (size_t col = 0; col < 3; ++col) {
    PositionCm axis{};
    axis[col] = 1;
    const auto basis = detail::rotate(q, axis);
    for (size_t row = 0; row < 3; ++row) {
      result[4 * col + row] = static_cast<float>(basis[row]);
    }
    result[12 + col] = static_cast<float>(pos[col]);
  }
  result[15] = 1;
  return result;
}

} // namespace

void CameraModifierChain::triggerZeroOut() noexcept {
  zeroPending_ = true;
}

void CameraModifierChain::setHold(bool held) noexcept {
  if (held_ && !held && hasOutput_) {
    releasePending_ = true;
  }
  held_ = held;
}

ModifiedCameraPose CameraModifierChain::apply(PositionCm position, Quaternion orientation,
                                             double dtSec) noexcept {
  if (held_ && hasOutput_) {
    return last_;
  }
  orientation = detail::normalized(orientation);
  if (zeroPending_ || releasePending_) {
    rawAnchor_ = position;
    if (zeroPending_) {
      stageAnchor_ = {};
      rotationOffset_ = yawRotation(-heading(orientation));
    } else {
      stageAnchor_ = last_.positionCm;
      rotationOffset_ = detail::product(last_.orientation, detail::inverse(orientation));
    }
    zeroPending_ = false;
    releasePending_ = false;
    positionFilter_.reset();
    rotationFilter_.reset();
  }

  PositionCm delta{};
  for (size_t i = 0; i < 3; ++i) {
    delta[i] = position[i] - rawAnchor_[i];
  }
  delta = detail::rotate(rotationOffset_, delta);
  for (size_t i = 0; i < 3; ++i) {
    position[i] = stageAnchor_[i] + params.axisScale[i] * delta[i];
  }

  positionFilter_.setParams(params.posMinCutoff, params.posBeta);
  rotationFilter_.setParams(params.rotMinCutoff, params.rotBeta);
  last_.positionCm = positionFilter_.filter(position, dtSec);
  auto rotation = rotationFilter_.filter(detail::product(rotationOffset_, orientation), dtSec);
  if (params.killRoll) {
    rotation = detail::aligned(withoutRoll(rotation), rotation);
  }
  last_.orientation = rotation;
  last_.opticalColMajor = matrix(last_.positionCm, rotation);
  hasOutput_ = true;
  return last_;
}

} // namespace vcam
