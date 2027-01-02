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
// The room it needs is what is sounding: every loop held, every attack
// playing. No figure at load says that, so the cache starts small and a
// watchdog grows it. A block given up is remembered by its key alone; a
// block decoded again soon after it was given up is a refault, the sign of a
// cache too small for what plays. When refaults pass a quarter of the
// decodes, the watchdog adds a chunk, up to a ceiling (1 GB). Wildervank's full
// organ, eight chords, needs about 290 MB; Melcer's fits in 256 MB.
//
// The chunks are made off the audio thread and never move. A window pins the
// block it reads, and a block is only ever given to another while nothing
// pins it, the one least recently used first. Finding and taking a block is
// done under a short lock; decoding into it is not, and a block still being
// decoded is not read: the voice that wanted it decodes its own.
//
// Most questions never come to the lock. A chord's pipes ask by the thousand
// for blocks that are not here, and ask ahead for blocks already asked for; on
// 22 threads the lock was half the time of the block that starts a chord. Two
// tables of marks answer those at a look. A mark can be wrong, where two
// blocks fall in one place: then a voice decodes for itself what was here, or
// a block is decoded when it is played and not before. The sound is the same.
//
// JUCE-free, like the rest of mp_sampler.
#pragma once

#include "SplitRice.h"
#include "WaitLock.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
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
  // Read by a voice in its loop: when, on the cache's clock, and in how many
  // frames that voice comes round to it again. 0 for a block played once.
  std::atomic<int64_t> readAt{0};
  std::atomic<int64_t> again{0};
  unsigned char* data = nullptr;
};

class DecodedBlockCache {
public:
  // Room for `bytes` of decoded blocks to start with, growing to `maxBytes`
  // as refaults ask; 0 turns the cache off. Not on the audio thread.
  void reset(size_t bytes, size_t maxBytes);
  bool active() const { return count_.load(std::memory_order_acquire) != 0; }
  // Changes at every reset: a block pinned before it is no longer the cache's.
  uint64_t generation() const { return generation_.load(std::memory_order_acquire); }
  size_t blockCount() const { return count_.load(std::memory_order_acquire); }
  size_t bytes() const;

  // Block `block` of `s`, decoded, pinned for the caller; nullptr when the
  // cache is off, every block is pinned, or the decode failed. The caller
  // lets go with release().
  CachedBlock* acquire(const SplitRiceStream& s, int64_t block, DecodeScratch& sc);
  // The same block only when it is here and decoded already, pinned; nullptr
  // otherwise. Decodes nothing.
  CachedBlock* acquireReady(const SplitRiceStream& s, int64_t block);
  static void release(CachedBlock* b) {
    if (b != nullptr) b->pins.fetch_sub(1, std::memory_order_acq_rel);
  }

  // The watchdog: a chunk more when refaults since the last call pass a
  // quarter of the decodes. Off the audio thread; true when it grew. Given a
  // scratch, it goes on decoding what is asked ahead while the chunk is made:
  // the cache grows as the loops of a chord come round, which is when the
  // voices ask for the most, and clearing a chunk takes several audio blocks.
  bool watch(DecodeScratch* sc = nullptr);

  // Hits, decodes and refaults since the last reset, for the benchmarks.
  uint64_t hits() const { return hits_.load(std::memory_order_relaxed); }
  uint64_t fills() const { return fills_.load(std::memory_order_relaxed); }
  uint64_t refaults() const { return refaults_.load(std::memory_order_relaxed); }

  // The cache's clock, in frames played: moved on by the engine each audio
  // block. A voice in its loop says when it comes back to a block it reads,
  // and a block given up before then is one the held note decodes again. The
  // cache grows on the first few of those, a round of the loop before the voices
  // would wait for them.
  void advance(int64_t frames) { clock_.fetch_add(frames, std::memory_order_relaxed); }
  void readInLoop(CachedBlock& b, int64_t loopFrames) const {
    b.readAt.store(clock_.load(std::memory_order_relaxed), std::memory_order_relaxed);
    b.again.store(loopFrames, std::memory_order_relaxed);
  }

  // Decoding ahead: a voice playing block b asks for b + 1, and the streamer
  // thread decodes it before the voice gets there, so the audio thread finds
  // it ready. Asked under the short lock; a full queue drops the request.
  void want(const SplitRiceStream& s, int64_t block);
  bool wanted() const { return wantHead_.load(std::memory_order_acquire) != wantTail_; }
  // Off the audio thread: decodes what was asked; how many.
  size_t decodeAhead(DecodeScratch& sc);
  // Forgets what was asked and waits for a block being decoded ahead to
  // finish: after it nothing reads a sample asked for before it. Called
  // before the samples are freed (an organ unloaded, the program ending),
  // with no voice rendering.
  void dropWants();
  // Called when a request lands in an empty queue: wakes the decoding thread.
  void (*onWant)(void*) = nullptr;
  void* onWantArg = nullptr;

  // The size of one chunk: what the watchdog adds at a time.
  static constexpr size_t kChunkBytes = size_t{64} << 20;

private:
  using Lock = WaitLock::Scoped;
  // The marks: what the blocks here and those asked for were called.
  class Marks {
  public:
    void make() { marks_ = std::make_unique<std::atomic<uint32_t>[]>(kPlaces); }
    void drop() { marks_.reset(); }
    void forget() {
      if (marks_ != nullptr)
        for (size_t i = 0; i < kPlaces; ++i) marks_[i].store(0, std::memory_order_relaxed);
    }
    bool has(uint64_t key) const { return marks_[place(key)].load(std::memory_order_relaxed) == name(key); }
    void set(uint64_t key) { marks_[place(key)].store(name(key), std::memory_order_relaxed); }
    void clear(uint64_t key) {
      if (has(key)) marks_[place(key)].store(0, std::memory_order_relaxed);
    }

  private:
    static constexpr size_t kPlaces = size_t{1} << 16;
    static size_t place(uint64_t key) { return static_cast<size_t>(mixed(key) & (kPlaces - 1)); }
    static uint32_t name(uint64_t key) { return static_cast<uint32_t>(mixed(key) >> 32) | 1u; }
    static uint64_t mixed(uint64_t key) { return (key ^ (key >> 29)) * 0xBF58476D1CE4E5B9ull; }
    std::unique_ptr<std::atomic<uint32_t>[]> marks_;
  };
  Marks here_, asked_;
  struct Chunk {
    std::unique_ptr<unsigned char[]> bytes;
    std::unique_ptr<CachedBlock[]> blocks;
  };
  static uint64_t keyOf(uint64_t serial, int64_t block) {
    return serial * 0x9E3779B97F4A7C15ull ^ static_cast<uint64_t>(block) * 0xC2B2AE3D27D4EB4Full;
  }
  CachedBlock& at(size_t i) { return chunks_[i / perChunk_]->blocks[i % perChunk_]; }
  // The table slot holding block (serial, block), or the empty slot it would go in.
  size_t find(uint64_t serial, int64_t block);
  void erase(size_t slot);
  // A pinned, ready block of `s` under the lock; nullptr when there is none.
  CachedBlock* lookup(uint64_t serial, int64_t block);
  // One chunk more; false at the ceiling.
  bool grow(DecodeScratch* sc = nullptr);
  // The oldest block asked ahead, decoded; false when none waits.
  bool decodeOneAhead(DecodeScratch& sc);

  std::unique_ptr<std::unique_ptr<Chunk>[]> chunks_;
  size_t maxChunks_ = 0;
  size_t chunks_made_ = 0;
  size_t perChunk_ = 0;
  std::atomic<size_t> count_{0};
  std::atomic<uint64_t> generation_{1};
  std::vector<int32_t> table_;  // index of a block, or -1; sized for the ceiling
  size_t mask_ = 0;
  size_t hand_ = 0;
  // Keys of blocks given up, one per slot: a decode of one of them is a refault.
  std::vector<uint64_t> ghosts_;
  WaitLock lock_;
  std::atomic<uint64_t> hits_{0}, fills_{0}, refaults_{0};
  // Held while one asked block is decoded, and by dropWants().
  std::mutex aheadLock_;
  struct Want {
    const SplitRiceStream* stream = nullptr;
    uint64_t serial = 0;
    int64_t block = -1;
  };
  // A full organ's chord asks for every release of every pipe it strikes.
  static constexpr size_t kWants = 4096;
  Want wants_[kWants];
  std::atomic<size_t> wantHead_{0};  // written under the lock
  std::atomic<size_t> wantTail_{0};              // the decoding thread's
  uint64_t lastFills_ = 0, lastRefaults_ = 0;
  std::atomic<int64_t> clock_{0};
  std::atomic<uint64_t> early_{0};  // blocks given up before their loop came round
  uint64_t lastEarly_ = 0;
};

}  // namespace mp
