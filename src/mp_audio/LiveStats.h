// SPDX-License-Identifier: GPL-3.0-only
// Block times for the live statistics (#1421): a histogram in 5% steps of the
// time a block may take, the last bucket for late blocks, and the share read
// back at a given fraction of the blocks (the median, the slowest 1 in 100).
#pragma once

#include <array>
#include <cstdint>

namespace mp {

inline constexpr int kLoadBuckets = 21;

// The bucket of a block that took `permille` of its time: 5% steps, 20 for a
// late block.
inline int loadBucket(int permille) {
  if (permille < 0) permille = 0;
  return permille >= 1000 ? kLoadBuckets - 1 : permille / 50;
}

// The share of its time, in percent, under which the given fraction of the
// blocks fell: the upper edge of the bucket holding that block. A late block
// reads as 105; no blocks read as 0.
inline double loadPercentile(const std::array<int64_t, kLoadBuckets>& hist, double fraction) {
  int64_t total = 0;
  for (const int64_t n : hist) total += n;
  if (total <= 0) return 0.0;
  int64_t rank = static_cast<int64_t>(fraction * static_cast<double>(total) + 0.999999);
  if (rank < 1) rank = 1;
  int64_t seen = 0;
  for (int b = 0; b < kLoadBuckets; ++b) {
    seen += hist[static_cast<size_t>(b)];
    if (seen >= rank) return 5.0 * (b + 1);
  }
  return 5.0 * kLoadBuckets;
}

}  // namespace mp
