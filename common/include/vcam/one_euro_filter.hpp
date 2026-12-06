#pragma once

#include <array>

namespace vcam {

using PositionCm = std::array<double, 3>;
using Quaternion = std::array<double, 4>;  // x, y, z, w
inline constexpr Quaternion kIdentityQuat{0, 0, 0, 1};

class OneEuroFilter1D {
public:
  void reset() noexcept;
  void setParams(double minCutoff, double beta, double dCutoff = 1.0) noexcept;
  double filter(double value, double dtSec) noexcept;

private:
  bool initialized_{};
  double minCutoff_{1}, beta_{}, dCutoff_{1};
  double raw_{}, filtered_{}, derivative_{};
};

class OneEuroFilter3D {
public:
  void reset() noexcept;
  void setParams(double minCutoff, double beta, double dCutoff = 1.0) noexcept;
  PositionCm filter(PositionCm value, double dtSec) noexcept;

private:
  std::array<OneEuroFilter1D, 3> axes_;
};

class OneEuroQuatFilter {
public:
  void reset() noexcept;
  void setParams(double minCutoff, double beta, double dCutoff = 1.0) noexcept;
  Quaternion filter(Quaternion value, double dtSec) noexcept;

private:
  bool initialized_{};
  double minCutoff_{1}, beta_{}, dCutoff_{1}, angularSpeed_{};
  Quaternion raw_{kIdentityQuat}, filtered_{kIdentityQuat};
};

} // namespace vcam
