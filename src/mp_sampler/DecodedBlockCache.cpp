// Masterpiece -- decoded blocks of coded samples, shared by every voice. See
// DecodedBlockCache.h.
#include "DecodedBlockCache.h"

#include "DecodedWindow.h"

#include <algorithm>
#include <cstring>

namespace mp {

namespace {
constexpr int64_t kBlock = static_cast<int64_t>(kSplitRiceBlockFrames);
}  // namespace

void DecodedBlockCache::reset(size_t bytes) {
  count_ = bytes / kWindowBytes;
  blocks_.reset();
  bytes_.clear();
  table_.clear();
  mask_ = 0;
  hand_ = 0;
  hits_.store(0, std::memory_order_relaxed);
  fills_.store(0, std::memory_order_relaxed);
  if (count_ == 0) return;
  bytes_.assign(count_ * kWindowBytes, 0);
  blocks_ = std::make_unique<CachedBlock[]>(count_);
  for (size_t i = 0; i < count_; ++i) blocks_[i].data = bytes_.data() + i * kWindowBytes;
  size_t slots = 1;
  while (slots < count_ * 2) slots <<= 1;
  table_.assign(slots, -1);
  mask_ = slots - 1;
}

size_t DecodedBlockCache::find(uint64_t serial, int64_t block) const {
  size_t i = static_cast<size_t>(keyOf(serial, block)) & mask_;
  while (table_[i] >= 0) {
    const CachedBlock& b = blocks_[static_cast<size_t>(table_[i])];
    if (b.serial == serial && b.block == block) return i;
    i = (i + 1) & mask_;
  }
  return i;
}

// Linear probing's deletion: the entries after the hole that would not be
// found past it move back into it.
void DecodedBlockCache::erase(size_t slot) {
  if (table_[slot] < 0) return;
  table_[slot] = -1;
  size_t j = slot;
  for (;;) {
    j = (j + 1) & mask_;
    if (table_[j] < 0) return;
    const CachedBlock& b = blocks_[static_cast<size_t>(table_[j])];
    const size_t home = static_cast<size_t>(keyOf(b.serial, b.block)) & mask_;
    const bool stays = slot <= j ? (slot < home && home <= j) : (slot < home || home <= j);
    if (stays) continue;
    table_[slot] = table_[j];
    table_[j] = -1;
    slot = j;
  }
}

CachedBlock* DecodedBlockCache::lookup(uint64_t serial, int64_t block) {
  const size_t slot = find(serial, block);
  if (table_[slot] < 0) return nullptr;
  CachedBlock& b = blocks_[static_cast<size_t>(table_[slot])];
  if (!b.ready.load(std::memory_order_acquire)) return nullptr;
  b.pins.fetch_add(1, std::memory_order_acq_rel);
  b.used = true;
  return &b;
}

CachedBlock* DecodedBlockCache::acquire(const SplitRiceStream& s, int64_t block, DecodeScratch& sc) {
  if (count_ == 0 || block < 0 || static_cast<size_t>(block) >= s.blockCount()) return nullptr;
  CachedBlock* b = nullptr;
  {
    const Lock lock(lock_);
    const size_t slot = find(s.serial, block);
    if (table_[slot] >= 0) {
      // Being decoded by another voice: this one decodes its own.
      CachedBlock* hit = lookup(s.serial, block);
      if (hit != nullptr) hits_.fetch_add(1, std::memory_order_relaxed);
      return hit;
    }
    // The clock: a block nothing pins and nothing has read since it last came by.
    size_t victim = count_;
    for (size_t tries = 2 * count_; tries > 0; --tries) {
      CachedBlock& c = blocks_[hand_];
      const size_t at = hand_;
      hand_ = hand_ + 1 == count_ ? 0 : hand_ + 1;
      if (c.pins.load(std::memory_order_acquire) != 0) continue;
      if (c.used) {
        c.used = false;
        continue;
      }
      victim = at;
      break;
    }
    if (victim == count_) return nullptr;
    b = &blocks_[victim];
    if (b->serial != 0) erase(find(b->serial, b->block));
    b->ready.store(false, std::memory_order_relaxed);
    b->pins.store(1, std::memory_order_relaxed);
    b->serial = s.serial;
    b->block = block;
    b->used = true;
    table_[find(s.serial, block)] = static_cast<int32_t>(victim);
  }

  // The margin: the last frames of the block before, when it is here.
  const size_t frameBytes = static_cast<size_t>(s.channels) * 4;
  int64_t margin = 0;
  if (block > 0) {
    CachedBlock* prev = nullptr;
    {
      const Lock lock(lock_);
      prev = lookup(s.serial, block - 1);
    }
    if (prev != nullptr) {
      margin = std::min(kWindowMargin, prev->count);
      std::memcpy(b->data, prev->data + static_cast<size_t>(prev->count - margin) * frameBytes,
                  static_cast<size_t>(margin) * frameBytes);
      release(prev);
    }
  }
  unsigned char* own = b->data + static_cast<size_t>(margin) * frameBytes;
  if (!decodeSplitRiceBlockInto(s, static_cast<size_t>(block), true, own, sc.rice)) {
    const Lock lock(lock_);
    erase(find(b->serial, b->block));
    b->serial = 0;
    b->block = -1;
    b->pins.store(0, std::memory_order_release);
    return nullptr;
  }
  sc.decodes.fetch_add(1, std::memory_order_relaxed);
  const int64_t frames = s.framesInBlock(static_cast<size_t>(block));
  std::memset(own + static_cast<size_t>(frames) * frameBytes, 0, static_cast<size_t>(kWindowPad) * frameBytes);
  b->start = block * kBlock - margin;
  b->count = margin + frames;
  b->ready.store(true, std::memory_order_release);
  fills_.fetch_add(1, std::memory_order_relaxed);
  return b;
}

}  // namespace mp
