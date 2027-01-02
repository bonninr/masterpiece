// SPDX-License-Identifier: GPL-3.0-only
// What an id stands for, in one flat table: filled once, then read by any
// number of threads. Finding one reads one place or the next beside it, where
// a hash map leads through its buckets and a node of its own: three waits for
// the memory for each pipe of a chord.
#pragma once
#include "Prefetch.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace mp {

template <class T>
class FlatIdMap {
public:
  // Empty, with room for `count`.
  void reset(size_t count) {
    size_t places = 16;
    while (places < 2 * count) places *= 2;
    at_.assign(places, Place{});
    size_ = 0;
  }
  // Each id once, and no more of them than there is room for.
  void put(int64_t id, T* what) {
    if (what == nullptr || 2 * (size_ + 1) > at_.size()) return;
    size_t i = home(id);
    while (at_[i].what != nullptr) i = next(i);
    at_[i] = {id, what};
    ++size_;
  }
  size_t size() const { return size_; }
  // Null for an id that was never put in.
  T* find(int64_t id) const {
    if (at_.empty()) return nullptr;
    for (size_t i = home(id);; i = next(i))
      if (at_[i].what == nullptr || at_[i].id == id) return at_[i].what;
  }
  void prefetch(int64_t id) const {
    if (!at_.empty()) prefetchLines(&at_[home(id)], 1);
  }

private:
  struct Place {
    int64_t id = 0;
    T* what = nullptr;
  };
  size_t home(int64_t id) const {
    return static_cast<size_t>((static_cast<uint64_t>(id) * 0x9E3779B97F4A7C15ull) >> 32) & (at_.size() - 1);
  }
  size_t next(size_t i) const { return (i + 1) & (at_.size() - 1); }

  std::vector<Place> at_;
  size_t size_ = 0;
};

}  // namespace mp
