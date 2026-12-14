#pragma once
// A map from an integer key to a value with room made once, so adding and taking
// out entries on the audio thread never allocates. The entries lie together in
// insertion order (an erase moves the last one into the gap), which is what a
// walk over them reads; a separate open-addressing index finds a key.

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace mp {

template <class V>
class FixedKeyMap {
 public:
  using Entry = std::pair<int64_t, V>;
  using iterator = Entry*;
  using const_iterator = const Entry*;

  // Room for `capacity` entries (made at least 2); not on the audio thread.
  // Writes all of it, so the memory is in place before playing.
  void reset(size_t capacity) {
    capacity_ = capacity < 2 ? 2 : capacity;
    size_t places = 4;
    while (places < capacity_ * 2) places <<= 1;
    items_.assign(capacity_, Entry{});
    index_.assign(places, -1);
    mask_ = places - 1;
    shift_ = 32;
    for (size_t p = places; p > 1; p >>= 1) --shift_;
    size_ = 0;
  }

  size_t size() const { return size_; }
  bool empty() const { return size_ == 0; }
  size_t count(int64_t key) const { return find(key) != end() ? 1 : 0; }

  iterator begin() { return items_.data(); }
  iterator end() { return items_.data() + size_; }
  const_iterator begin() const { return items_.data(); }
  const_iterator end() const { return items_.data() + size_; }

  iterator find(int64_t key) { return items_.data() + position(key); }
  const_iterator find(int64_t key) const { return items_.data() + position(key); }

  // Sets the key's value, adding the key when it is new; false, and nothing
  // changed, when the map is full.
  bool set(int64_t key, const V& value) {
    const size_t at = position(key);
    if (at < size_) {
      items_[at].second = value;
      return true;
    }
    if (size_ >= capacity_) return false;
    items_[size_] = Entry{key, value};
    size_t i = home(key);
    while (index_[i] >= 0) i = (i + 1) & mask_;
    index_[i] = static_cast<int32_t>(size_);
    ++size_;
    return true;
  }

  // Takes out the entry `it` points at; `it` and the last entry's place are
  // not valid after it.
  void erase(iterator it) {
    const size_t pos = static_cast<size_t>(it - items_.data());
    unindex(pos);
    const size_t last = size_ - 1;
    if (pos != last) {
      items_[pos] = std::move(items_[last]);
      index_[slotOf(items_[pos].first, last)] = static_cast<int32_t>(pos);
    }
    size_ = last;
  }

  void clear() {
    size_ = 0;
    index_.assign(index_.size(), -1);
  }

 private:
  size_t home(int64_t key) const {
    const auto k = static_cast<uint64_t>(key);
    const auto folded = static_cast<uint32_t>(k) ^ (static_cast<uint32_t>(k >> 32) * 0x85EBCA6Bu);
    return static_cast<size_t>((folded * 0x9E3779B1u) >> shift_) & mask_;
  }
  // The entry's position, or size_ when there is none.
  size_t position(int64_t key) const {
    if (index_.empty()) return size_;
    for (size_t i = home(key); index_[i] >= 0; i = (i + 1) & mask_)
      if (items_[static_cast<size_t>(index_[i])].first == key) return static_cast<size_t>(index_[i]);
    return size_;
  }
  // The index place that holds position `pos` of the entry with this key.
  size_t slotOf(int64_t key, size_t pos) const {
    size_t i = home(key);
    while (static_cast<size_t>(index_[i]) != pos) i = (i + 1) & mask_;
    return i;
  }
  // Frees the index place of position `pos`, closing the gap by moving later
  // members of its run back: no tombstones.
  void unindex(size_t pos) {
    size_t i = slotOf(items_[pos].first, pos);
    size_t j = i;
    for (;;) {
      j = (j + 1) & mask_;
      if (index_[j] < 0) break;
      const size_t ideal = home(items_[static_cast<size_t>(index_[j])].first);
      if (((j - ideal) & mask_) >= ((j - i) & mask_)) {
        index_[i] = index_[j];
        i = j;
      }
    }
    index_[i] = -1;
  }

  std::vector<Entry> items_;
  std::vector<int32_t> index_;
  size_t capacity_ = 0, size_ = 0, mask_ = 0;
  unsigned shift_ = 32;
};

}  // namespace mp
