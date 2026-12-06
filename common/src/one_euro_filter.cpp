#include "vcam/one_euro_filter.hpp"
#include "quaternion_math.hpp"

#include <numbers>

namespace vcam {
namespace {
double alpha(double cutoff, double dt) {
  return 1 / (1 + 1 / (2 * std::numbers::pi * cutoff * dt));
}
}

void OneEuroFilter1D::reset() noexcept {
  initialized_ = false;
}

void OneEuroFilter1D::setParams(double minCutoff, double beta, double dCutoff) noexcept {
  minCutoff_ = minCutoff;
  beta_ = std::max(0.0, beta);
  dCutoff_ = std::max(1e-6, dCutoff);
}

double OneEuroFilter1D::filter(double value, double dtSec) noexcept {
  if (!initialized_ || minCutoff_ <= 0 || !(dtSec > 0)) {
    initialized_ = true;
    filtered_ = value;
    derivative_ = 0;
  } else {
    const double velocity = (value - raw_) / dtSec;
    derivative_ = std::lerp(derivative_, velocity, alpha(dCutoff_, dtSec));
    const double cutoff = minCutoff_ + beta_ * std::abs(derivative_);
    filtered_ = std::lerp(filtered_, value, alpha(cutoff, dtSec));
  }
  raw_ = value;
  return filtered_;
}

void OneEuroFilter3D::reset() noexcept {
  for (auto& axis : axes_) {
    axis.reset();
  }
}

void OneEuroFilter3D::setParams(double minCutoff, double beta, double dCutoff) noexcept {
  for (auto& axis : axes_) {
    axis.setParams(minCutoff, beta, dCutoff);
  }
}

PositionCm OneEuroFilter3D::filter(PositionCm value, double dtSec) noexcept {
  for (size_t i = 0; i < axes_.size(); ++i) {
    value[i] = axes_[i].filter(value[i], dtSec);
  }
  return value;
}

void OneEuroQuatFilter::reset() noexcept {
  initialized_ = false;
}

void OneEuroQuatFilter::setParams(double minCutoff, double beta, double dCutoff) noexcept {
  minCutoff_ = minCutoff;
  beta_ = std::max(0.0, beta);
  dCutoff_ = std::max(1e-6, dCutoff);
}

Quaternion OneEuroQuatFilter::filter(Quaternion value, double dtSec) noexcept {
  value = detail::normalized(value);
  if (initialized_) {
    value = detail::aligned(value, raw_);
  }
  if (!initialized_ || minCutoff_ <= 0 || !(dtSec > 0)) {
    initialized_ = true;
    filtered_ = value;
    angularSpeed_ = 0;
  } else {
    const double radians = 2 * std::acos(std::clamp(detail::dot(raw_, value), 0.0, 1.0));
    angularSpeed_ = std::lerp(angularSpeed_, radians / dtSec, alpha(dCutoff_, dtSec));
    filtered_ = detail::slerp(filtered_, value, alpha(minCutoff_ + beta_ * angularSpeed_, dtSec));
  }
  raw_ = value;
  return filtered_;
}

} // namespace vcam
