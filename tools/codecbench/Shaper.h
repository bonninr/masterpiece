// Masterpiece codec benchmark (#1469): second-order error feedback.
//
// The quantiser feeds its own past rounding errors back, so the noise has the
// transfer function 1 - 1.73 z^-1 + z^-2: a double zero at 4 kHz (at 48 kHz),
// 11 dB under the white level at 0 Hz, level with it at 1 kHz's neighbours
// and 8 to 11 dB over it from 15 kHz up. The total noise power is higher; the
// share in the ear's sensitive range is lower.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace cb {

struct Shaper {
  double e1 = 0, e2 = 0;
  // The count to keep for `x` at a step of 2^s, in [lo, hi]. s = 0 keeps x.
  int32_t quantize(int32_t x, int s, int32_t lo, int32_t hi) {
    if (s == 0) {
      e1 = e2 = 0;
      return x;
    }
    const double step = static_cast<double>(1LL << s);
    const double v = static_cast<double>(x) - (1.73 * e1 - e2);
    const int64_t q = std::clamp<int64_t>(std::llround(v / step), lo, hi);
    const double e = std::clamp(static_cast<double>(q) * step - v, -step, step);
    e2 = e1;
    e1 = e;
    return static_cast<int32_t>(q);
  }
};

}  // namespace cb
