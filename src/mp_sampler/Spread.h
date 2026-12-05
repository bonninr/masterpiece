#pragma once
// A distribution counted without locks, for the diagnostics (#1455): one
// thread records, any thread reads. Values fall in buckets `Width` wide; the
// last bucket takes everything above.
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

namespace mp {

template <int Width, int Buckets>
class Spread {
public:
  struct Summary {
    int64_t count = 0;
    double average = 0.0;
    int p99 = 0;   // the upper edge of the bucket the 99th percentile falls in
    int worst = 0;
  };

  void record(int value) {
    value = std::max(0, value);
    buckets_[static_cast<size_t>(std::min(value / Width, Buckets - 1))].fetch_add(1, std::memory_order_relaxed);
    count_.fetch_add(1, std::memory_order_relaxed);
    sum_.fetch_add(value, std::memory_order_relaxed);
    int worst = worst_.load(std::memory_order_relaxed);
    while (value > worst && !worst_.compare_exchange_weak(worst, value, std::memory_order_relaxed)) {}
  }

  Summary summary() const {
    Summary s;
    s.count = count_.load(std::memory_order_relaxed);
    if (s.count == 0) return s;
    s.average = static_cast<double>(sum_.load(std::memory_order_relaxed)) / static_cast<double>(s.count);
    s.worst = worst_.load(std::memory_order_relaxed);
    const int64_t want = (s.count * 99 + 99) / 100;
    int64_t seen = 0;
    for (int b = 0; b < Buckets; ++b) {
      seen += buckets_[static_cast<size_t>(b)].load(std::memory_order_relaxed);
      if (seen >= want) {
        s.p99 = std::min((b + 1) * Width, std::max(s.worst, b * Width));
        break;
      }
    }
    return s;
  }

  void reset() {
    for (auto& b : buckets_) b.store(0, std::memory_order_relaxed);
    count_.store(0, std::memory_order_relaxed);
    sum_.store(0, std::memory_order_relaxed);
    worst_.store(0, std::memory_order_relaxed);
  }

private:
  std::array<std::atomic<int64_t>, Buckets> buckets_{};
  std::atomic<int64_t> count_{0}, sum_{0};
  std::atomic<int> worst_{0};
};

} // namespace mp
