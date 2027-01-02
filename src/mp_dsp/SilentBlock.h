// Whether a block is silent to the bit: every sample is +0.0f. A filter whose
// memory is zero and whose input is such a block makes +0.0f again from every
// sample, so a caller that checks both may leave the filter out and the
// output stays what the filter would have made, bit for bit.
#pragma once

#include <cstdint>
#include <cstring>

namespace mp::dsp {

inline bool blockIsPlusZero(const float* x, int numFrames) {
  constexpr int kChunk = 32;
  for (int from = 0; from < numFrames; from += kChunk) {
    const int n = numFrames - from < kChunk ? numFrames - from : kChunk;
    std::uint32_t any = 0;
    for (int i = 0; i < n; ++i) {
      std::uint32_t bits;
      std::memcpy(&bits, x + from + i, sizeof bits);
      any |= bits;
    }
    if (any != 0) return false;
  }
  return true;
}

}  // namespace mp::dsp
