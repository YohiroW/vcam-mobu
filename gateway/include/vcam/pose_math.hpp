#pragma once

#include <array>

namespace vcam {

/// Row-major 4x4 matrix matching Unreal Engine's FMatrix layout (left-handed, Z-up, X-forward, cm).
struct UeMatrix4x4 {
  std::array<std::array<float, 4>, 4> m{};
};

/// MotionBuilder camera pose converted from Unreal Engine camera space.
/// Stage alignment: UE forward (+X) -> Mobu -Z, UE right (+Y) -> Mobu +X, UE up (+Z) -> Mobu +Y, cm.
struct MobuCameraPose {
  std::array<float, 3> positionCm{};
  /// Column-major 4x4 OpenGL camera-to-world matrix (local -Z forward, columns [R, U, -F, P]).
  std::array<float, 16> opticalColMajor{};
  /// Column-major 4x4 unconstrained FBX camera node matrix (local +X forward, columns [F, U, R, P]).
  std::array<float, 16> fbxNodeColMajor{};
  /// Extrinsic XYZ Euler angles (degrees) extracted from opticalColMajor for telemetry.
  std::array<float, 3> eulerDegXYZ{};
};

/// Converts a UE-space camera transform matrix (cm) into MotionBuilder world space (cm).
MobuCameraPose convertUePoseToMobu(const UeMatrix4x4& ue);

} // namespace vcam
