// Masterpiece -- a voice's decoded frames of a sample held coded (#447).
//
// A sample held split Rice coded is read through a window: a few thousand of
// its frames, decoded, as 32-bit floats of the counts: the voice reads them
// with no unpacking and the decoder writes them with one conversion. The voice's own code
// reads the window as it reads a sample held whole, counting frames from the
// frame the window starts at.
//
// A window holds one coded block and, before it, the last frames of the block
// before: the interpolation reads a frame behind the cursor, and the vector
// runs stop a few frames short of the end. As the cursor reaches the end, the
// window moves on: those last frames go to the front and the next block is
// decoded after them, so each block is decoded once as a voice plays through.
// A jump -- a loop's wrap, a release's start -- decodes the block it lands in.
//
// The windows are made when the engine is prepared, two for each voice, and
// never grow: the audio thread allocates nothing. The decoding is done on the
// thread that renders the voice, with that thread's own scratch.
//
// JUCE-free, like the rest of mp_sampler.
#pragma once

#include "DecodedBlockCache.h"
#include "SplitRice.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace mp {

// The frames a window keeps from the block before when it moves on.
inline constexpr int64_t kWindowMargin = 32;
// The most frames a window holds.
inline constexpr int64_t kWindowFrames = kWindowMargin + kSplitRiceBlockFrames;
// Zeroed frames after the last one held: the vector code reads 32 bits for a
// 16-bit tap, so up to two bytes past it.
inline constexpr int64_t kWindowPad = 4;
// What one window takes, at the widest the engine stores: two channels of
// three bytes, a 24-bit sample (ValueForm::I24). Floats are for the tests.
inline constexpr size_t kWindowBytes =
    static_cast<size_t>(kWindowFrames + kWindowPad) * kSplitRiceMaxChannels * 3;

struct DecodedWindow {
  const SplitRiceStream* stream = nullptr;  // the sample it holds frames of
  uint64_t serial = 0;                      // and its serial, which is what is compared
  int64_t start = 0;                        // the first frame held
  int64_t count = 0;                        // how many
  int64_t block = -1;                       // the block the frames end with
  ValueForm form = ValueForm::I16;          // how its values lie: the sample's own width
  unsigned char* data = nullptr;            // what is read: own, or a cached block's
  unsigned char* own = nullptr;             // kWindowBytes, owned by the engine
  CachedBlock* pinned = nullptr;            // the cached block read, when it is one
  SplitRiceGroupCursor groups;              // the next group, when it is read group by group

  bool holds(const SplitRiceStream* s, int64_t first, int64_t last) const {
    return serial != 0 && serial == s->serial && first >= start && last < start + count;
  }
  bool holdsFrame(const SplitRiceStream* s, int64_t frame) const {
    return serial != 0 && serial == s->serial && frame >= start && frame < start + count;
  }
  void clear() {
    DecodedBlockCache::release(pinned);
    pinned = nullptr;
    data = own;
    stream = nullptr;
    serial = 0;
    count = 0;
    block = -1;
  }
  // The raw count of a frame the window holds.
  int32_t value(int64_t frame, int channel) const {
    const size_t i = static_cast<size_t>((frame - start) * stream->channels + channel);
    if (form == ValueForm::I24) {
      const unsigned char* p = data + i * 3;
      const int32_t v = p[0] | (p[1] << 8) | (p[2] << 16);
      return (v ^ 0x800000) - 0x800000;
    }
    if (form == ValueForm::F32) {
      float f;
      std::memcpy(&f, data + i * 4, 4);
      return static_cast<int32_t>(f);
    }
    int16_t v;
    std::memcpy(&v, data + i * 2, 2);
    return v;
  }
};

// What a render thread decodes with. One per thread, made off the audio thread.
struct DecodeScratch {
  DecodeScratch();
  SplitRiceScratch rice;
  // Two decoded blocks for the reads no window holds: a loop's seam, a
  // release's level, where a release starts in phase. Taken in turn.
  struct Block {
    uint64_t serial = 0;  // the stream's; 0 for none
    int64_t block = -1;
    std::vector<int32_t> values;
  };
  Block blocks[2];
  int next = 0;
  // Groups of adaptive samples, for the same reads.
  struct Group {
    uint64_t serial = 0;
    int64_t group = -1;
    int32_t values[kSplitRiceGroupFrames * kSplitRiceMaxChannels];
  };
  Group groups[8];
  int nextGroup = 0;
  // The shared blocks the frame-by-frame reads hold on to (loop seams,
  // crossfades): pinned until replaced, so a seam every held voice reads
  // round after round is decoded once. Kept with the cache's generation.
  struct Pin {
    CachedBlock* block = nullptr;
    uint64_t generation = 0;
  };
  Pin pins[4];
  int nextPin = 0;
  std::atomic<uint64_t> decodes{0};  // blocks decoded, read by the diagnostics
  // Reading group by group (#1676): a block of 4096 frames decoded for a
  // voice's first audio block plays a few hundred of them, and a chord of a
  // full registration strikes two thousand voices in one audio block, so the
  // render threads waited for memory. A sample coded in groups is decoded as
  // far as the audio block plays while it runs through frames it plays once:
  // an attack up to its loop, a tail. A loop's blocks come from the cache, as
  // they are read round after round.
  bool groupReads = true;
  // Adaptive samples so whatever groupReads says, on every number of threads.
  // A struck chord unpacked a block of 4096 frames for each pipe's first few
  // hundred: on four threads a stroke of 384 pipes took up to ten times its
  // time.
  bool adaptiveReads = true;
  bool byGroups(const SplitRiceStream& s) const {
    return (groupReads || (adaptiveReads && splitRiceIsAdaptive(s))) && splitRiceHasGroups(s);
  }
  bool groupTails = true;  // and the tails so, or whole from the cache
  int64_t onceBefore = 0;  // frames before this one are played once by the voice rendered
  int64_t loopFrames = 0;  // the frames from one read of a loop's block to the next; 0 for a voice in no loop
  bool onceUnlessCached = false;  // a tail: from the cache when its block is there, else by groups
  int64_t ahead = 0;       // frames the voice rendered plays in this audio block
  // The blocks every voice shares, when the engine keeps them (#1343).
  DecodedBlockCache* cache = nullptr;
  // Where adaptive samples unpack: two windows of the thread's own, lent to
  // the voice it renders and used again for the next. A window for each of
  // thousands of voices was written to memory and read back from it, which
  // cost more than unpacking the voice's groups again in the next block.
  bool shareWindows = true;
  // Adaptive samples read as the light level's are: loops, and tails whose
  // block is there, from the blocks every voice shares. Off, every read
  // unpacks its groups.
  bool shareBlocks = true;
  std::vector<unsigned char> shared[2];
  DecodedWindow* sharedBy[2] = {nullptr, nullptr};
};

// Takes back the thread's windows lent to a voice, when its rendering ends.
class SharedWindows {
public:
  explicit SharedWindows(DecodeScratch* scratch) : scratch_(scratch) {}
  ~SharedWindows() {
    if (scratch_ == nullptr) return;
    for (auto*& w : scratch_->sharedBy)
      if (w != nullptr) {
        w->clear();
        w = nullptr;
      }
  }
  SharedWindows(const SharedWindows&) = delete;
  SharedWindows& operator=(const SharedWindows&) = delete;

private:
  DecodeScratch* scratch_;
};

// Makes the window hold frames `first` to `last` of the sample, both clamped
// to the sample, decoding what it lacks. `last - first` stays under
// kWindowMargin. False when the sample's bytes do not decode.
bool holdFrames(DecodedWindow& w, const SplitRiceStream& s, int64_t first, int64_t last,
                DecodeScratch& scratch);

// The raw count of one frame of the sample: from a window that holds it,
// else from the scratch's blocks, decoding the block into one of them. 0
// outside the sample, and when it does not decode.
int32_t codedValue(const SplitRiceStream& s, const DecodedWindow* a, const DecodedWindow* b,
                   int64_t frame, int channel, DecodeScratch& scratch);

}  // namespace mp
