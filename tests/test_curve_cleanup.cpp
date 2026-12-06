#include "vcam/curve_cleanup.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <iostream>
#include <random>
#include <source_location>
#include <stdexcept>

namespace {
using namespace vcam;
using Angles = std::array<double, 3>;
using Matrix = std::array<double, 9>;
using Keys = std::vector<Keyframe3D>;

void require(bool condition, std::source_location loc = std::source_location::current()) {
  if (!condition) {
    throw std::runtime_error(std::format("Curve cleanup assertion failed on line {}", loc.line()));
  }
}

void sameMatrix(const Matrix& a, const Matrix& b) {
  for (int i = 0; i < 9; ++i) {
    require(std::abs(a[i] - b[i]) < 1e-9);
  }
}

Angles otherBranch(Angles angles, EulerOrder order) {
  int middle = order == EulerOrder::XZY ? 2 : 1;
  for (int axis = 0; axis < 3; ++axis) {
    if (axis == middle) {
      angles[axis] = 180 - angles[axis];
    } else {
      angles[axis] += 180;
    }
  }
  return angles;
}

void testMatrices() {
  // FBRotationToMatrix in MotionBuilder 2026 with local camera channels (7,33,-3).
  // Transpose the SDK's column-major storage into our documented row-major layout.
  sameMatrix(eulerToMatrix3x3({7, 33, -3}, EulerOrder::XZY),
             {0.837521199079693, 0.109940258756973, 0.535230212709039,
              -0.052335956242944, 0.991185901636016, -0.121702325705528,
              -0.543892626146237, 0.073916492763439, 0.835893033420726});
  sameMatrix(eulerToMatrix3x3({7, 33, -3}, EulerOrder::XYZ),
             {0.837521199079693, 0.118229689192746, 0.533460384363731,
              -0.043892626146237, 0.987712112924363, -0.149994064390820,
              -0.544639035015027, 0.102208231448731, 0.832419244709073});

  std::mt19937 random(43);
  std::uniform_real_distribution<double> degrees(-1440, 1440);
  for (auto order : {EulerOrder::XYZ, EulerOrder::XZY}) {
    for (int i = 0; i < 2000; ++i) {
      Angles angles{degrees(random), degrees(random), degrees(random)};
      if (i < 6) {
        constexpr std::array singular{-90.000001, -90.0, -89.999999, 89.999999, 90.0, 90.000001};
        angles[order == EulerOrder::XYZ ? 1 : 2] = singular[i];
      }
      auto matrix = eulerToMatrix3x3(angles, order);
      for (int a = 0; a < 3; ++a) {
        for (int b = 0; b < 3; ++b) {
          double dot = 0;
          for (int c = 0; c < 3; ++c) {
            dot += matrix[3*a + c] * matrix[3*b + c];
          }
          require(std::abs(dot - (a == b ? 1 : 0)) < 1e-12);
        }
      }
      sameMatrix(matrix, eulerToMatrix3x3(otherBranch(angles, order), order));
      sameMatrix(matrix, eulerToMatrix3x3({angles[0]-720, angles[1]+360, angles[2]+1080}, order));
      Keys pair{{0, {degrees(random), degrees(random), degrees(random)}}, {1, angles}};
      unwrapEulerKeys(pair, order);
      sameMatrix(matrix, eulerToMatrix3x3(pair[1].value, order));
    }
  }
}

void testUnwrap() {
  for (auto order : {EulerOrder::XZY, EulerOrder::XYZ}) {
    Keys crossing{{1, {179, 2, 3}}, {2, {-179, 2, 3}}};
    std::size_t flips = 0;
    unwrapEulerKeys(crossing, order, &flips);
    require(crossing[1].value == Angles{181, 2, 3} && flips == 1);

    Keys spin;
    for (int frame = 0; frame < 200; ++frame) {
      spin.push_back({frame / 60.0, {std::remainder(15.0 * frame, 360.0), 6, 4}});
    }
    unwrapEulerKeys(spin, order);
    for (int frame = 0; frame < 200; ++frame) {
      require(spin[frame].timeSec == frame / 60.0);
      require(spin[frame].value == Angles{15.0 * frame, 6, 4});
    }

    const int middle = order == EulerOrder::XZY ? 2 : 1;
    const int outer = 3 - middle;
    for (double sign : {-1.0, 1.0}) {
      Angles before{13, -7, 4}, after = before;
      before[middle] = sign * 89.99;
      after[middle] = sign * 90.01;
      Keys gimbal{{0, before}, {0.012, otherBranch(after, order)}};
      unwrapEulerKeys(gimbal, order, &flips);
      require(flips == 1);
      for (int axis = 0; axis < 3; ++axis) {
        require(std::abs(gimbal[1].value[axis] - after[axis]) < 1e-10);
      }
      Angles locked = after;
      locked[middle] = sign * 90;
      Angles equivalent = locked;
      equivalent[0] += 73;
      equivalent[outer] += 73 * sign * (order == EulerOrder::XZY ? -1 : 1);
      gimbal = {{0, before}, {1, equivalent}};
      unwrapEulerKeys(gimbal, order);
      require(gimbal[1].value == locked);
      sameMatrix(eulerToMatrix3x3(gimbal[1].value, order), eulerToMatrix3x3(equivalent, order));
    }
  }
}

void testSmoothing() {
  Keys signal;
  for (int frame = -40; frame <= 40; ++frame) {
    signal.push_back({frame * 0.01, {frame == 0 ? 1.0 : 0.0, frame % 2 ? 1.0 : -1.0, 17}});
  }
  const auto raw = signal;
  smoothCurveZeroPhase(signal, 0.04);
  require(signal.front().value == raw.front().value && signal.back().value == raw.back().value);
  require(signal[40].value[0] > signal[39].value[0] && signal[40].value[0] < 1);
  for (std::size_t i = 0; i < signal.size(); ++i) {
    require(raw[i].timeSec == signal[i].timeSec);
    require(std::abs(signal[i].value[0] - signal[signal.size()-1-i].value[0]) < 1e-12);
    if (i > 15 && i < 65) {
      require(std::abs(signal[i].value[1]) < 0.01);
    }
  }
  Keys irregular{{0, {1, 0, 0}}, {0.01, {0, 0, 0}}, {1, {100, 0, 0}}};
  smoothCurveZeroPhase(irregular, 0.01);
  const double w = std::exp(-0.5);
  require(std::abs(irregular[1].value[0] - w / (1 + w)) < 1e-12);
}

void testReduction() {
  Keys line, wave;
  constexpr double tolerance = 0.08;
  for (int i = 0; i < 400; ++i) {
    const double t = 0.0001 * i * i + 0.001 * i;
    line.push_back({t, {t * 3, t + 6, 7 - 2*t}});
    wave.push_back({t, {std::sin(t), std::cos(t * 2), std::sin(t * 3)}});
  }
  const auto raw = wave;
  reduceKeysRdp(line, tolerance);
  require(line.size() == 2);
  reduceKeysRdp(wave, tolerance);
  require(wave.size() > 2 && wave.size() < raw.size());
  require(wave.front().timeSec == raw.front().timeSec && wave.back().timeSec == raw.back().timeSec);
  std::size_t right = 1;
  for (const auto& sample : raw) {
    if (sample.timeSec > wave[right].timeSec) {
      ++right;
    }
    const auto& a = wave[right-1];
    const auto& b = wave[right];
    const double t = (sample.timeSec - a.timeSec) / (b.timeSec - a.timeSec);
    for (int axis = 0; axis < 3; ++axis) {
      require(std::abs(sample.value[axis] - std::lerp(a.value[axis], b.value[axis], t)) <= tolerance);
    }
  }
}

void testPipeline() {
  CurveCleanupConfig config;
  config.smoothCurves = config.reduceKeys = true;
  Keys pos, rot;
  for (std::size_t count = 0; count <= 2; ++count) {
    pos.resize(count);
    rot.resize(count);
    const auto stats = cleanupCameraCurves(pos, rot, config);
    require(stats.inputPosKeys == count && stats.outputPosKeys == count);
    require(stats.inputRotKeys == count && stats.outputRotKeys == count);
    require(stats.flipsFixed == 0);
  }
  pos = {{0, {}}, {1, {1,2,3}}, {2, {2,4,6}}};
  rot = {{0, {179,0,0}}, {1, {-179,0,0}}, {2, {-177,0,0}}};
  auto stats = cleanupCameraCurves(pos, rot, config);
  require(stats.inputPosKeys == 3 && stats.inputRotKeys == 3);
  require(stats.outputPosKeys == 2 && stats.outputRotKeys == 2 && stats.flipsFixed == 2);
  require(rot.back().value[0] == 183);

  Keys duplicate{{1, {}}, {1, {7,8,9}}, {1, {1,2,3}}};
  const auto raw = duplicate;
  reduceKeysRdp(duplicate, 100);
  smoothCurveZeroPhase(duplicate, 0);
  reduceKeysRdp(duplicate, -1);
  require(std::ranges::equal(duplicate, raw, {}, &Keyframe3D::value, &Keyframe3D::value));
  smoothCurveZeroPhase(duplicate, 0.06);
  require(std::abs(duplicate[1].value[0] - 8.0 / 3) < 1e-12);
}
}

int main() {
  try {
    testMatrices();
    testUnwrap();
    testSmoothing();
    testReduction();
    testPipeline();
    std::cout << "Verified Euler matrices, unwrap, zero-phase smoothing, joint reduction and cleanup stats\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
