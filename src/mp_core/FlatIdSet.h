// SPDX-License-Identifier: GPL-3.0-only
// A set of 64-bit ids in one flat table: no memory is asked for or given back
// as ids come and go, and finding one reads one or two neighbouring places.
// For what the audio thread adds and takes away by the thousand in a block,
// the pipes a chord opens and shuts, where std::unordered_set made and freed
// a node for each.
#pragma once
#include "Prefetch.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace mp {

class FlatIdSet {
public:
  // Room for `count` ids without growing.
  void reserve(size_t count) {
    size_t places = 16;
    while (places < 2 * count) places *= 2;
    if (places > at_.size()) resize(places);
  }
  size_t size() const { return size_; }
  bool contains(uint64_t id) const {
    if (size_ == 0) return false;
    for (size_t i = home(id);; i = next(i)) {
      if (at_[i] == key(id)) return true;
      if (at_[i] == 0) return false;
    }
  }
  // Whether it was new.
  bool insert(uint64_t id) {
    if (2 * (size_ + 1) > at_.size()) resize(at_.empty() ? 16 : 2 * at_.size());
    size_t i = home(id);
    for (; at_[i] != 0; i = next(i))
      if (at_[i] == key(id)) return false;
    at_[i] = key(id);
    ++size_;
    return true;
  }
  // Whether it was there.
  bool erase(uint64_t id) {
    if (size_ == 0) return false;
    size_t i = home(id);
    for (; at_[i] != key(id); i = next(i))
      if (at_[i] == 0) return false;
    // Those after it that only stood there because it was taken move up, so
    // a search never has to pass an emptied place.
    for (size_t j = next(i); at_[j] != 0; j = next(j)) {
      const size_t from = home(at_[j] - 1);
      if (((j - from) & (at_.size() - 1)) < ((j - i) & (at_.size() - 1))) continue;
      at_[i] = at_[j];
      i = j;
    }
    at_[i] = 0;
    --size_;
    return true;
  }
  void clear() {
    if (size_ != 0) at_.assign(at_.size(), 0);
    size_ = 0;
  }
  void prefetch(uint64_t id) const {
    if (!at_.empty()) prefetchLines(&at_[home(id)], sizeof(uint64_t));
  }

private:
  // Stored one up, so an empty place is 0. The highest id of all is not used.
  static uint64_t key(uint64_t id) { return id + 1; }
  size_t home(uint64_t id) const {
    return static_cast<size_t>((id * 0x9E3779B97F4A7C15ull) >> 32) & (at_.size() - 1);
  }
  size_t next(size_t i) const { return (i + 1) & (at_.size() - 1); }
  void resize(size_t places) {
    std::vector<uint64_t> was(places, 0);
    was.swap(at_);
    size_ = 0;
    for (const uint64_t k : was)
      if (k != 0) insert(k - 1);
  }
  std::vector<uint64_t> at_;  // a power of two of places, at most half taken
  size_t size_ = 0;
};

}  // namespace mp
