#include "vcam/curve_cleanup.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace vcam {
namespace {
using Angles = std::array<double, 3>;

double distanceSquared(const Angles& a, const Angles& b) {
  double sum = 0;
  for (int axis = 0; axis < 3; ++axis) {
    const double delta = a[axis] - b[axis];
    sum += delta * delta;
  }
  return sum;
}

Angles nearestBranch(Angles angles, const Angles& previous, EulerOrder order) {
  for (int axis = 0; axis < 3; ++axis) {
    const double delta = previous[axis] - angles[axis];
    if (std::abs(delta) > 180) {
      angles[axis] += 360 * std::round(delta / 360);
    }
  }
  const int middle = order == EulerOrder::XZY ? 2 : 1;
  const double pitch = std::remainder(angles[middle], 360.0);
  if (std::abs(pitch) == 90) {
    // At the singularity both outer angles can move together along this line.
    const int outer = 3 - middle;
    const double direction = std::copysign(1.0, pitch) * (order == EulerOrder::XZY ? -1 : 1);
    const double step = ((previous[0] - angles[0]) + direction * (previous[outer] - angles[outer])) / 2;
    angles[0] += step;
    angles[outer] += direction * step;
  }
  return angles;
}
}

std::array<double, 9> eulerToMatrix3x3(const Angles& degrees, EulerOrder order) {
  constexpr double radians = std::numbers::pi / 180;
  const double cx = std::cos(degrees[0] * radians), sx = std::sin(degrees[0] * radians);
  const double cy = std::cos(degrees[1] * radians), sy = std::sin(degrees[1] * radians);
  const double cz = std::cos(degrees[2] * radians), sz = std::sin(degrees[2] * radians);
  if (order == EulerOrder::XZY) {
    return {cy*cz, sy*sx - cy*sz*cx, sy*cx + cy*sz*sx,
            sz, cz*cx, -cz*sx,
            -sy*cz, cy*sx + sy*sz*cx, cy*cx - sy*sz*sx};
  }
  return {cz*cy, cz*sy*sx - sz*cx, cz*sy*cx + sz*sx,
          sz*cy, sz*sy*sx + cz*cx, sz*sy*cx - cz*sx,
          -sy, cy*sx, cy*cx};
}

void unwrapEulerKeys(std::vector<Keyframe3D>& keys, EulerOrder order, std::size_t* flipsFixed) {
  std::size_t fixed = 0;
  const int middle = order == EulerOrder::XZY ? 2 : 1;
  for (std::size_t i = 1; i < keys.size(); ++i) {
    auto& raw = keys[i].value;
    const auto& previous = keys[i - 1].value;
    const auto direct = nearestBranch(raw, previous, order);
    Angles alternate{raw[0] + 180, raw[1] + 180, raw[2] + 180};
    alternate[middle] = 180 - raw[middle];
    alternate = nearestBranch(alternate, previous, order);
    if (distanceSquared(alternate, previous) < distanceSquared(direct, previous)) {
      raw = alternate;
      ++fixed;
    } else if (direct != raw) {
      raw = direct;
      ++fixed;
    }
  }
  if (flipsFixed) {
    *flipsFixed = fixed;
  }
}

void smoothCurveZeroPhase(std::vector<Keyframe3D>& keys, double windowSec) {
  if (windowSec <= 0 || keys.size() < 3) {
    return;
  }
  const auto original = keys;
  const double radius = 3 * windowSec;
  std::size_t first = 0;
  for (std::size_t i = 1; i + 1 < keys.size(); ++i) {
    const double center = keys[i].timeSec;
    while (center - original[first].timeSec > radius) {
      ++first;
    }
    Angles sum{};
    double total = 0;
    for (std::size_t j = first; j < original.size() && original[j].timeSec - center <= radius; ++j) {
      const double dt = (original[j].timeSec - center) / windowSec;
      const double weight = std::exp(-0.5 * dt * dt);
      total += weight;
      for (int axis = 0; axis < 3; ++axis) {
        sum[axis] += weight * original[j].value[axis];
      }
    }
    for (int axis = 0; axis < 3; ++axis) {
      keys[i].value[axis] = sum[axis] / total;
    }
  }
}

void reduceKeysRdp(std::vector<Keyframe3D>& keys, double tolerance) {
  if (tolerance <= 0 || keys.size() < 3) {
    return;
  }
  std::vector<bool> keep(keys.size());
  keep.front() = keep.back() = true;
  std::vector<std::pair<std::size_t, std::size_t>> spans;
  std::size_t first = 0;
  for (std::size_t i = 1; i < keys.size(); ++i) {
    if (keys[i].timeSec == keys[i - 1].timeSec) {
      keep[i - 1] = keep[i] = true;
      spans.emplace_back(first, i - 1);
      first = i;
    }
  }
  spans.emplace_back(first, keys.size() - 1);
  while (!spans.empty()) {
    const auto [a, b] = spans.back();
    spans.pop_back();
    double worst = tolerance;
    std::size_t split = a;
    for (std::size_t i = a + 1; i < b; ++i) {
      const double t = (keys[i].timeSec - keys[a].timeSec) / (keys[b].timeSec - keys[a].timeSec);
      for (int axis = 0; axis < 3; ++axis) {
        const double estimate = std::lerp(keys[a].value[axis], keys[b].value[axis], t);
        const double error = std::abs(keys[i].value[axis] - estimate);
        if (error > worst) {
          worst = error;
          split = i;
        }
      }
    }
    if (split != a) {
      keep[split] = true;
      spans.emplace_back(a, split);
      spans.emplace_back(split, b);
    }
  }
  std::size_t out = 0;
  for (std::size_t i = 0; i < keys.size(); ++i) {
    if (keep[i]) {
      keys[out++] = keys[i];
    }
  }
  keys.resize(out);
}

CurveCleanupStats cleanupCameraCurves(std::vector<Keyframe3D>& posKeys, std::vector<Keyframe3D>& rotKeys,
                                      const CurveCleanupConfig& config) {
  CurveCleanupStats stats;
  stats.inputPosKeys = posKeys.size();
  stats.inputRotKeys = rotKeys.size();
  if (config.unwrapEuler) {
    unwrapEulerKeys(rotKeys, config.eulerOrder, &stats.flipsFixed);
  }
  if (config.smoothCurves) {
    smoothCurveZeroPhase(posKeys, config.smoothWindowSec);
    smoothCurveZeroPhase(rotKeys, config.smoothWindowSec);
  }
  if (config.reduceKeys) {
    reduceKeysRdp(posKeys, config.posToleranceCm);
    reduceKeysRdp(rotKeys, config.rotToleranceDeg);
  }
  stats.outputPosKeys = posKeys.size();
  stats.outputRotKeys = rotKeys.size();
  return stats;
}
}
