#pragma once

#include "vcam/one_euro_filter.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace vcam::detail {

inline double dot(Quaternion a, Quaternion b) {
  return std::inner_product(a.begin(), a.end(), b.begin(), 0.0);
}

inline Quaternion normalized(Quaternion q) {
  const double length = std::sqrt(dot(q, q));
  if (!(length > 0)) {
    return kIdentityQuat;
  }
  for (double& component : q) {
    component /= length;
  }
  return q;
}

inline Quaternion aligned(Quaternion q, Quaternion reference) {
  if (dot(q, reference) < 0) {
    for (double& component : q) {
      component = -component;
    }
  }
  return q;
}

inline Quaternion inverse(Quaternion q) {
  return {-q[0], -q[1], -q[2], q[3]};
}

inline Quaternion product(Quaternion a, Quaternion b) {
  const auto [x, y, z, w] = a;
  const auto [i, j, k, r] = b;
  return {w*i + x*r + y*k - z*j, w*j - x*k + y*r + z*i,
          w*k + x*j - y*i + z*r, w*r - x*i - y*j - z*k};
}

inline PositionCm rotate(Quaternion q, PositionCm v) {
  auto result = product(product(q, {v[0], v[1], v[2], 0}), inverse(q));
  return {result[0], result[1], result[2]};
}

inline Quaternion slerp(Quaternion a, Quaternion b, double t) {
  b = aligned(b, a);
  const double cosine = std::clamp(dot(a, b), 0.0, 1.0);
  double left = 1 - t;
  double right = t;
  if (cosine < 0.9995) {
    const double angle = std::acos(cosine);
    left = std::sin(left * angle) / std::sin(angle);
    right = std::sin(right * angle) / std::sin(angle);
  }
  for (size_t i = 0; i < a.size(); ++i) {
    a[i] = left * a[i] + right * b[i];
  }
  return normalized(a);
}

} // namespace vcam::detail
