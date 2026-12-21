// Rounding to whole counts at load. The samples are stored as counts of 24,
// 20 or 16 bits, and each takes the nearest whole count, halves away from
// zero, as roundf does. The library call per sample made the conversion loop
// the longest part of a load; this form is arithmetic only and gives the same
// count for every input.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace mp {

// roundf(x) clamped to [lo, hi]; 0 for a NaN or an infinity. The value is cut
// to one past each end first, so the conversion to an integer stays in range:
// a value past an end rounds past it and lands on the end after the clamp
// either way.
//
// The fraction left after the cut, x - trunc(x), is exact in a float, and a
// half or more moves the count one away from zero: roundf's rule.
inline int32_t roundToCounts(float x, int32_t lo, int32_t hi) {
  const bool finite = std::fabs(x) <= std::numeric_limits<float>::max();
  const float y = finite ? std::min(std::max(x, static_cast<float>(lo) - 1.0f),
                                    static_cast<float>(hi) + 1.0f)
                         : 0.0f;
  int32_t i = static_cast<int32_t>(y);
  const float frac = y - static_cast<float>(i);
  i += static_cast<int32_t>(frac >= 0.5f) - static_cast<int32_t>(frac <= -0.5f);
  i = std::min(std::max(i, lo), hi);
  return finite ? i : 0;
}

}  // namespace mp
