// Masterpiece -- decoded blocks of coded samples, shared by every voice. See
// DecodedBlockCache.h.
#include "DecodedBlockCache.h"

#include "DecodedWindow.h"

#include <algorithm>
#include <cstring>

namespace mp {

namespace {
constexpr int64_t kBlock = static_cast<int64_t>(kSplitRiceBlockFrames);
constexpr size_t kGhosts = 1u << 15;
}  // namespace

void DecodedBlockCache::reset(size_t bytes, size_t maxBytes) {
  // Not while dropWants() is at the marks this frees.
  const std::lock_guard<std::mutex> hold(aheadLock_);
  count_.store(0, std::memory_order_release);
  generation_.fetch_add(1, std::memory_order_acq_rel);
  wantTail_.store(wantHead_.load(std::memory_order_acquire), std::memory_order_release);
  chunks_.reset();
  chunks_made_ = 0;
  table_.clear();
  ghosts_.clear();
  here_.drop();
  asked_.drop();
  mask_ = 0;
  hand_ = 0;
  hits_.store(0, std::memory_order_relaxed);
  fills_.store(0, std::memory_order_relaxed);
  refaults_.store(0, std::memory_order_relaxed);
  lastFills_ = lastRefaults_ = lastEarly_ = 0;
  early_.store(0, std::memory_order_relaxed);
  perChunk_ = kChunkBytes / kWindowBytes;
  maxChunks_ = std::max(bytes, maxBytes) / kChunkBytes;
  if (bytes == 0 || maxChunks_ == 0 || perChunk_ == 0) {
    maxChunks_ = 0;
    return;
  }
  here_.make();
  asked_.make();
  chunks_ = std::make_unique<std::unique_ptr<Chunk>[]>(maxChunks_);
  size_t slots = 1;
  while (slots < maxChunks_ * perChunk_ * 2) slots <<= 1;
  table_.assign(slots, -1);
  mask_ = slots - 1;
  ghosts_.assign(kGhosts, 0);
  const size_t first = std::max<size_t>(1, bytes / kChunkBytes);
  for (size_t i = 0; i < first; ++i)
    if (!grow()) break;
}

size_t DecodedBlockCache::bytes() const { return blockCount() * kWindowBytes; }

bool DecodedBlockCache::grow(DecodeScratch* sc) {
  if (chunks_made_ >= maxChunks_) return false;
  auto chunk = std::make_unique<Chunk>();
  // Written once here, so no thread that plays meets a page not yet given.
  // A piece at a time, with what the voices ask for decoded in between.
  constexpr size_t kPiece = size_t{1} << 20;
  constexpr int kDecodesPerPiece = 16;
  const size_t size = perChunk_ * kWindowBytes;
  chunk->bytes.reset(new unsigned char[size]);
  for (size_t at = 0; at < size; at += kPiece) {
    std::memset(chunk->bytes.get() + at, 0, std::min(kPiece, size - at));
    for (int n = 0; sc != nullptr && n < kDecodesPerPiece && decodeOneAhead(*sc); ++n) {}
  }
  chunk->blocks = std::make_unique<CachedBlock[]>(perChunk_);
  for (size_t i = 0; i < perChunk_; ++i) chunk->blocks[i].data = chunk->bytes.get() + i * kWindowBytes;
  const Lock lock(lock_);
  chunks_[chunks_made_++] = std::move(chunk);
  count_.store(chunks_made_ * perChunk_, std::memory_order_release);
  return true;
}

bool DecodedBlockCache::watch(DecodeScratch* sc) {
  if (maxChunks_ == 0) return false;
  const uint64_t fills = fills_.load(std::memory_order_relaxed);
  const uint64_t refaults = refaults_.load(std::memory_order_relaxed);
  const uint64_t f = fills - lastFills_, r = refaults - lastRefaults_;
  // Loops being given up before they come round: grown at once.
  constexpr uint64_t kEarly = 16;
  const uint64_t early = early_.load(std::memory_order_relaxed);
  if (early - lastEarly_ >= kEarly) {
    lastFills_ = fills;
    lastRefaults_ = refaults;
    const bool grew = grow(sc);
    // Those given up while the chunk was made say nothing of its room.
    lastEarly_ = early_.load(std::memory_order_relaxed);
    return grew;
  }
  // Too few decodes to judge: a quiet moment, or a few new notes.
  if (f < 256) return false;
  lastFills_ = fills;
  lastRefaults_ = refaults;
  return r * 4 > f && grow(sc);
}

size_t DecodedBlockCache::find(uint64_t serial, int64_t block) {
  size_t i = static_cast<size_t>(keyOf(serial, block)) & mask_;
  while (table_[i] >= 0) {
    const CachedBlock& b = at(static_cast<size_t>(table_[i]));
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
    const CachedBlock& b = at(static_cast<size_t>(table_[j]));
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
  CachedBlock& b = at(static_cast<size_t>(table_[slot]));
  if (!b.ready.load(std::memory_order_acquire)) return nullptr;
  b.pins.fetch_add(1, std::memory_order_acq_rel);
  b.used = true;
  return &b;
}

void DecodedBlockCache::want(const SplitRiceStream& s, int64_t block) {
  if (!active() || block < 0 || static_cast<size_t>(block) >= s.blockCount()) return;
  const uint64_t key = keyOf(s.serial, block);
  if (here_.has(key) || asked_.has(key)) return;
  bool wake = false;
  {
    const Lock lock(lock_);
    if (table_[find(s.serial, block)] >= 0) return;  // here, or being decoded
    const size_t head = wantHead_.load(std::memory_order_relaxed);
    // The decoding thread reads the tail without the lock: a stale tail
    // only makes the queue look fuller.
    if (head - wantTail_ >= kWants) return;
    const Want& last = wants_[(head - 1) & (kWants - 1)];
    if (head != wantTail_ && last.serial == s.serial && last.block == block) return;
    wants_[head & (kWants - 1)] = {&s, s.serial, block};
    asked_.set(key);
    wake = head == wantTail_;
    wantHead_.store(head + 1, std::memory_order_release);
  }
  if (wake && onWant != nullptr) onWant(onWantArg);
}

bool DecodedBlockCache::decodeOneAhead(DecodeScratch& sc) {
  // One block at a time under the lock: dropWants() gets in between two,
  // and a sample freed after it is read by nothing here.
  const std::lock_guard<std::mutex> hold(aheadLock_);
  const size_t tail = wantTail_.load(std::memory_order_relaxed);
  if (tail == wantHead_.load(std::memory_order_acquire)) return false;
  const Want w = wants_[tail & (kWants - 1)];
  wantTail_.store(tail + 1, std::memory_order_release);
  if (w.stream != nullptr && w.stream->serial == w.serial) release(acquire(*w.stream, w.block, sc));
  asked_.clear(keyOf(w.serial, w.block));
  return true;
}

size_t DecodedBlockCache::decodeAhead(DecodeScratch& sc) {
  // What waits now and no more: the caller has voices to top up as well.
  size_t done = 0;
  for (size_t n = wantHead_.load(std::memory_order_acquire) - wantTail_.load(std::memory_order_relaxed);
       n > 0 && decodeOneAhead(sc); --n)
    ++done;
  return done;
}

void DecodedBlockCache::dropWants() {
  const std::lock_guard<std::mutex> hold(aheadLock_);
  wantTail_.store(wantHead_.load(std::memory_order_acquire), std::memory_order_release);
  asked_.forget();
}

CachedBlock* DecodedBlockCache::acquireReady(const SplitRiceStream& s, int64_t block) {
  if (!active() || block < 0 || static_cast<size_t>(block) >= s.blockCount()) return nullptr;
  if (!here_.has(keyOf(s.serial, block))) return nullptr;
  const Lock lock(lock_);
  CachedBlock* hit = lookup(s.serial, block);
  if (hit != nullptr) hits_.fetch_add(1, std::memory_order_relaxed);
  return hit;
}

CachedBlock* DecodedBlockCache::acquire(const SplitRiceStream& s, int64_t block, DecodeScratch& sc) {
  if (!active() || block < 0 || static_cast<size_t>(block) >= s.blockCount()) return nullptr;
  CachedBlock* b = nullptr;
  {
    const Lock lock(lock_);
    const size_t count = count_.load(std::memory_order_relaxed);
    const size_t slot = find(s.serial, block);
    if (table_[slot] >= 0) {
      // Being decoded by another voice: this one decodes its own.
      CachedBlock* hit = lookup(s.serial, block);
      if (hit != nullptr) hits_.fetch_add(1, std::memory_order_relaxed);
      return hit;
    }
    const uint64_t key = keyOf(s.serial, block) | 1u;
    if (ghosts_[key & (kGhosts - 1)] == key) refaults_.fetch_add(1, std::memory_order_relaxed);
    // The clock: a block nothing pins and nothing has read since it last came by.
    size_t victim = count;
    if (hand_ >= count) hand_ = 0;
    for (size_t tries = 2 * count; tries > 0; --tries) {
      CachedBlock& c = at(hand_);
      const size_t here = hand_;
      hand_ = hand_ + 1 == count ? 0 : hand_ + 1;
      if (c.pins.load(std::memory_order_acquire) != 0) continue;
      if (c.used) {
        c.used = false;
        continue;
      }
      victim = here;
      break;
    }
    if (victim == count) return nullptr;
    b = &at(victim);
    if (b->serial != 0) {
      const int64_t again = b->again.load(std::memory_order_relaxed);
      if (again > 0 && clock_.load(std::memory_order_relaxed) - b->readAt.load(std::memory_order_relaxed) < again)
        early_.fetch_add(1, std::memory_order_relaxed);
      const uint64_t gone = keyOf(b->serial, b->block) | 1u;
      ghosts_[gone & (kGhosts - 1)] = gone;
      erase(find(b->serial, b->block));
      here_.clear(keyOf(b->serial, b->block));
    }
    b->ready.store(false, std::memory_order_relaxed);
    b->pins.store(1, std::memory_order_relaxed);
    b->serial = s.serial;
    b->block = block;
    b->used = true;
    b->again.store(0, std::memory_order_relaxed);
    table_[find(s.serial, block)] = static_cast<int32_t>(victim);
    here_.set(keyOf(s.serial, block));
  }

  // The margin: the last frames of the block before, when it is here.
  const ValueForm form = valueFormFor(s.bitDepth);
  const size_t frameBytes = static_cast<size_t>(s.channels) * valueBytes(form);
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
  if (!decodeSplitRiceBlockInto(s, static_cast<size_t>(block), form, own, sc.rice)) {
    const Lock lock(lock_);
    erase(find(b->serial, b->block));
    here_.clear(keyOf(b->serial, b->block));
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
