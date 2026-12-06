#include "vcam/pose_math.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace vcam {
namespace {

struct Vec3 {
  float x{};
  float y{};
  float z{};
};

/// Maps UE (X=forward, Y=right, Z=up) into MotionBuilder (X=right, Y=up, Z=-forward).
constexpr Vec3 mapUeToMobu(float x, float y, float z) noexcept {
  return Vec3{y, z, -x};
}

constexpr Vec3 negate(Vec3 v) noexcept {
  return Vec3{-v.x, -v.y, -v.z};
}

void setCol(std::array<float, 16>& colMajor, int col, Vec3 v, float w) noexcept {
  const int base = col * 4;
  colMajor[base + 0] = v.x;
  colMajor[base + 1] = v.y;
  colMajor[base + 2] = v.z;
  colMajor[base + 3] = w;
}

std::array<float, 3> extractEulerDegXYZ(const std::array<float, 16>& m) noexcept {
  // Column-major helper: element at (row, col) is m[col * 4 + row].
  auto at = [&m](int r, int c) noexcept { return static_cast<double>(m[c * 4 + r]); };

  const double r20 = std::clamp(at(2, 0), -1.0, 1.0);
  double rx = 0.0;
  double ry = 0.0;
  double rz = 0.0;

  if (std::abs(r20) < 0.999999) {
    ry = std::asin(-r20);
    rx = std::atan2(at(2, 1), at(2, 2));
    rz = std::atan2(at(1, 0), at(0, 0));
  } else {
    ry = (r20 < 0.0) ? (std::numbers::pi * 0.5) : (-std::numbers::pi * 0.5);
    rx = std::atan2(-at(1, 2), at(1, 1));
    rz = 0.0;
  }

  constexpr double kRadToDeg = 180.0 / std::numbers::pi;
  return {
      static_cast<float>(rx * kRadToDeg),
      static_cast<float>(ry * kRadToDeg),
      static_cast<float>(rz * kRadToDeg),
  };
}

} // namespace

MobuCameraPose convertUePoseToMobu(const UeMatrix4x4& ue) {
  const Vec3 fwd = mapUeToMobu(ue.m[0][0], ue.m[0][1], ue.m[0][2]);
  const Vec3 right = mapUeToMobu(ue.m[1][0], ue.m[1][1], ue.m[1][2]);
  const Vec3 up = mapUeToMobu(ue.m[2][0], ue.m[2][1], ue.m[2][2]);
  const Vec3 pos = mapUeToMobu(ue.m[3][0], ue.m[3][1], ue.m[3][2]);

  MobuCameraPose out{};
  out.positionCm = {pos.x, pos.y, pos.z};

  setCol(out.opticalColMajor, 0, right, 0.0f);
  setCol(out.opticalColMajor, 1, up, 0.0f);
  setCol(out.opticalColMajor, 2, negate(fwd), 0.0f);
  setCol(out.opticalColMajor, 3, pos, 1.0f);

  setCol(out.fbxNodeColMajor, 0, fwd, 0.0f);
  setCol(out.fbxNodeColMajor, 1, up, 0.0f);
  setCol(out.fbxNodeColMajor, 2, right, 0.0f);
  setCol(out.fbxNodeColMajor, 3, pos, 1.0f);

  out.eulerDegXYZ = extractEulerDegXYZ(out.opticalColMajor);
  return out;
}

} // namespace vcam
