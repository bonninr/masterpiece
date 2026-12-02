// Masterpiece -- decoded blocks of coded samples, shared by every voice (#1343).
//
// A held note plays its loop over and over, and each time round a voice's
// window decoded the same blocks again: on a held chord, nearly all the
// decoding a coded sample cost. The cache keeps a block once decoded, as the
// floats a window holds, with the last frames of the block before it in front
// (the window's margin), and a window reads it where it lies: no copy, no
// second decode. A note's loop is decoded on its first time round, and after
// that it plays at the cost of a sample held plain.
//
// The blocks are made when the engine is prepared and never grow. A window
// pins the block it reads, and a block is only ever given to another while
// nothing pins it, the one least recently used first. Finding and taking a
// block is done under a short lock; decoding into it is not, and a block
// still being decoded is not read: the voice that wanted it decodes its own.
//
// JUCE-free, like the rest of mp_sampler.
#pragma once

#include "SplitRice.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace mp {

struct DecodeScratch;

struct CachedBlock {
  uint64_t serial = 0;   // the sample's serial; 0 for a block holding nothing
  int64_t block = -1;    // which of its blocks
  int64_t start = 0;     // the first frame held: the margin's, or the block's own
  int64_t count = 0;     // how many
  std::atomic<int32_t> pins{0};
  std::atomic<bool> ready{false};
  bool used = false;     // read since the clock last passed
  unsigned char* data = nullptr;
};

class DecodedBlockCache {
public:
  // Room for `bytes` of decoded blocks; 0 turns the cache off. Not on the
  // audio thread.
  void reset(size_t bytes);
  bool active() const { return count_ != 0; }
  size_t blockCount() const { return count_; }

  // Block `block` of `s`, decoded, pinned for the caller; nullptr when the
  // cache is off, every block is pinned, or the decode failed. The caller
  // lets go with release().
  CachedBlock* acquire(const SplitRiceStream& s, int64_t block, DecodeScratch& sc);
  static void release(CachedBlock* b) {
    if (b != nullptr) b->pins.fetch_sub(1, std::memory_order_acq_rel);
  }

  // Hits and decodes since the last reset, for the benchmarks.
  uint64_t hits() const { return hits_.load(std::memory_order_relaxed); }
  uint64_t fills() const { return fills_.load(std::memory_order_relaxed); }

private:
  struct Lock {
    std::atomic_flag& f;
    explicit Lock(std::atomic_flag& flag) : f(flag) {
      while (f.test_and_set(std::memory_order_acquire)) {
      }
    }
    ~Lock() { f.clear(std::memory_order_release); }
  };
  static uint64_t keyOf(uint64_t serial, int64_t block) {
    return serial * 0x9E3779B97F4A7C15ull ^ static_cast<uint64_t>(block) * 0xC2B2AE3D27D4EB4Full;
  }
  // The table slot holding block (serial, block), or the empty slot it would go in.
  size_t find(uint64_t serial, int64_t block) const;
  void erase(size_t slot);
  // A pinned, ready block of `s` under the lock; nullptr when there is none.
  CachedBlock* lookup(uint64_t serial, int64_t block);

  std::vector<unsigned char> bytes_;
  std::unique_ptr<CachedBlock[]> blocks_;
  size_t count_ = 0;
  std::vector<int32_t> table_;  // index into blocks_, or -1
  size_t mask_ = 0;
  size_t hand_ = 0;
  std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
  std::atomic<uint64_t> hits_{0}, fills_{0};
};

}  // namespace mp
