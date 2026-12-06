#pragma once

#include <array>
#include <cstddef>
#include <vector>

namespace vcam {
struct Keyframe3D {
  double timeSec{};
  std::array<double, 3> value{};
};

enum class EulerOrder { XZY, XYZ };

struct CurveCleanupConfig {
  bool unwrapEuler{true};
  bool smoothCurves{false};
  double smoothWindowSec{0.06};
  bool reduceKeys{false};
  double posToleranceCm{0.25};
  double rotToleranceDeg{0.15};
  EulerOrder eulerOrder{EulerOrder::XZY};
};

struct CurveCleanupStats {
  std::size_t inputPosKeys{}, outputPosKeys{}, inputRotKeys{}, outputRotKeys{}, flipsFixed{};
};

// Row-major matrix acting on column vectors. Input channels are always X, Y, Z.
std::array<double, 9> eulerToMatrix3x3(const std::array<double, 3>& eulerDegXYZ, EulerOrder order);

// Keys are in chronological order. Reduction retains coincident timestamps.
void unwrapEulerKeys(std::vector<Keyframe3D>& keys, EulerOrder order, std::size_t* flipsFixed = nullptr);
void smoothCurveZeroPhase(std::vector<Keyframe3D>& keys, double windowSec);
void reduceKeysRdp(std::vector<Keyframe3D>& keys, double tolerance);
CurveCleanupStats cleanupCameraCurves(std::vector<Keyframe3D>& posKeys, std::vector<Keyframe3D>& rotKeys,
                                      const CurveCleanupConfig& config);
}
