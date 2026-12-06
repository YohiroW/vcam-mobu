#include "vcam/camera_modifiers.hpp"
#include "quaternion_math.hpp"
#include <numbers>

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

void CameraModifierChain::onStreamResumed() noexcept {
  if (hasOutput_) {
    releasePending_ = true;
    zeroPending_ = false;
    teleportPending_ = false;
    positionFilter_.reset();
    rotationFilter_.reset();
  }
}

void CameraModifierChain::setHold(bool held) noexcept {
  if (held_ && !held && hasOutput_) {
    releasePending_ = true;
  }
  held_ = held;
}

void CameraModifierChain::teleportTo(PositionCm targetPos, Quaternion targetOrientation) noexcept {
  stageAnchor_ = targetPos;
  rawPosition_ = rawAnchor_ = {};
  rawOrientation_ = kIdentityQuat;
  rotationOffset_ = detail::normalized(targetOrientation);
  last_ = {targetPos, rotationOffset_, matrix(targetPos, rotationOffset_)};
  hasOutput_ = teleportPending_ = true;
  releasePending_ = zeroPending_ = false;
  positionFilter_.reset();
  rotationFilter_.reset();
}

PositionCm CameraModifierChain::stagePosition(PositionCm raw) const noexcept {
  for (size_t i = 0; i < 3; ++i) {
    raw[i] -= rawAnchor_[i];
  }
  auto position = detail::rotate(rotationOffset_, raw);
  for (size_t i = 0; i < 3; ++i) {
    position[i] = stageAnchor_[i] + params.axisScale[i] * position[i];
  }
  return position;
}

void CameraModifierChain::advanceJoystick(double dtSec) noexcept {
  if (held_ || !(dtSec > 0)) {
    return;
  }
  const auto q = hasOutput_ ? last_.orientation : rotationOffset_;
  if (params.joystickLook != std::array<float, 2>{}) {
    // Pivot at the current camera even when tracking has moved far from the raw origin.
    stageAnchor_ = stagePosition(rawPosition_);
    rawAnchor_ = rawPosition_;
    const double halfAngle = 45.0 * std::numbers::pi / 360.0 *
                             std::clamp(params.lookSpeed, 0.1, 5.0) * dtSec;
    const double pitch = std::clamp(params.joystickLook[1], -1.f, 1.f) * halfAngle;
    const auto yaw = yawRotation(-std::clamp(params.joystickLook[0], -1.f, 1.f) * 2 * halfAngle);
    const Quaternion localPitch{std::sin(pitch), 0, 0, std::cos(pitch)};
    const auto worldPitch = detail::product(detail::product(q, localPitch), detail::inverse(q));
    rotationOffset_ = detail::normalized(detail::product(yaw, detail::product(worldPitch, rotationOffset_)));
  }
  if (params.joystickMove != std::array<float, 3>{}) {
    const auto& move = params.joystickMove;
    const auto basis = params.localFlight ? q : yawRotation(heading(q));
    const auto direction = detail::rotate(basis, {std::clamp(move[0], -1.f, 1.f),
        std::clamp(move[1], -1.f, 1.f), -std::clamp(move[2], -1.f, 1.f)});
    const double distance = 150.0 * std::clamp(params.moveSpeed, 0.1, 5.0) * dtSec;
    for (size_t i = 0; i < 3; ++i) {
      stageAnchor_[i] += distance * direction[i];
    }
  }
}

ModifiedCameraPose CameraModifierChain::stepWithoutPose(double dtSec) noexcept {
  if (held_ && hasOutput_) {
    return last_;
  }
  if (releasePending_) {
    // Fly from the last evaluated pose until a new tracking origin arrives.
    const bool zeroOnNextPose = zeroPending_;
    teleportTo(last_.positionCm, last_.orientation);
    zeroPending_ = zeroOnNextPose;
  }
  if (!hasOutput_) {
    teleportPending_ = true;
  }
  advanceJoystick(dtSec);
  return evaluate(dtSec);
}

ModifiedCameraPose CameraModifierChain::apply(PositionCm position, Quaternion orientation,
                                             double dtSec) noexcept {
  if (held_ && hasOutput_) {
    return last_;
  }
  orientation = detail::normalized(orientation);
  if (zeroPending_ || releasePending_ || teleportPending_) {
    rawPosition_ = rawAnchor_ = position;
    if (zeroPending_) {
      stageAnchor_ = {};
      rotationOffset_ = yawRotation(-heading(orientation));
    } else {
      stageAnchor_ = last_.positionCm;
      rotationOffset_ = detail::product(last_.orientation, detail::inverse(orientation));
    }
    zeroPending_ = false;
    releasePending_ = false;
    teleportPending_ = false;
    positionFilter_.reset();
    rotationFilter_.reset();
  }

  advanceJoystick(dtSec);
  rawPosition_ = position;
  rawOrientation_ = orientation;
  return evaluate(dtSec);
}

ModifiedCameraPose CameraModifierChain::evaluate(double dtSec) noexcept {
  positionFilter_.setParams(params.posMinCutoff, params.posBeta);
  rotationFilter_.setParams(params.rotMinCutoff, params.rotBeta);
  last_.positionCm = positionFilter_.filter(stagePosition(rawPosition_), dtSec);
  auto rotation = rotationFilter_.filter(detail::product(rotationOffset_, rawOrientation_), dtSec);
  if (params.killRoll) {
    rotation = detail::aligned(withoutRoll(rotation), rotation);
  }
  last_.orientation = rotation;
  last_.opticalColMajor = matrix(last_.positionCm, rotation);
  hasOutput_ = true;
  return last_;
}

} // namespace vcam
