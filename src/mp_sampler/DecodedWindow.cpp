// Masterpiece -- a voice's decoded frames of a sample held coded. See
// DecodedWindow.h.
#include "DecodedWindow.h"

#include <algorithm>
#include <cstring>
#include <iterator>

namespace mp {
namespace {

constexpr int64_t kBlock = static_cast<int64_t>(kSplitRiceBlockFrames);

// The block's frames into the window, from frame `at` of the window on, in
// the window's storage, with the zeroed pad after them.
bool putBlock(DecodedWindow& w, const SplitRiceStream& s, int64_t block, int64_t at,
              DecodeScratch& sc) {
  const size_t n = static_cast<size_t>(s.framesInBlock(static_cast<size_t>(block))) *
                   static_cast<size_t>(s.channels);
  const size_t first = static_cast<size_t>(at) * static_cast<size_t>(s.channels);
  const size_t pad = static_cast<size_t>(kWindowPad) * static_cast<size_t>(s.channels);
  const size_t bytes = valueBytes(w.form);
  // A block one of the scratch's blocks holds is stored from there; any
  // other is decoded straight into the window.
  const int32_t* v = nullptr;
  for (const auto& b : sc.blocks)
    if (b.serial == s.serial && b.block == block) v = b.values.data();
  if (v != nullptr) {
    storeSplitRiceValues(v, n, w.form, w.data + first * bytes);
  } else {
    if (!decodeSplitRiceBlockInto(s, static_cast<size_t>(block), w.form, w.data + first * bytes, sc.rice))
      return false;
    sc.decodes.fetch_add(1, std::memory_order_relaxed);
  }
  std::memset(w.data + (first + n) * bytes, 0, pad * bytes);
  return true;
}

// Points the window at a cached block, which it lets go of when it moves on.
void readCached(DecodedWindow& w, const SplitRiceStream& s, CachedBlock* c) {
  DecodedBlockCache::release(w.pinned);
  w.pinned = c;
  w.data = c->data;
  w.stream = &s;
  w.serial = s.serial;
  w.form = valueFormFor(s.bitDepth);
  w.start = c->start;
  w.count = c->count;
  w.block = c->block;
}

// Frames `first` to `last`, and as far as the audio block plays, decoded by
// groups into `own`: on from the frames it holds, when
// `first` lies in its last few. False when the block is not coded in groups.
bool holdGroups(DecodedWindow& w, const SplitRiceStream& s, int64_t first, int64_t last, DecodeScratch& sc,
                unsigned char* own) {
  constexpr int64_t kGroup = kSplitRiceGroupFrames;
  const auto frames = static_cast<int64_t>(s.numFrames);
  const size_t frameBytes = static_cast<size_t>(s.channels) * valueBytes(valueFormFor(s.bitDepth));
  const int64_t held = w.start + w.count;
  const bool onward = w.pinned == nullptr && w.data == own && w.serial == s.serial && w.count > 0 &&
                      held % kGroup == 0 && first >= std::max(w.start, held - kWindowMargin) && first <= held;
  int64_t at = first / kGroup * kGroup;
  int64_t keep = 0;
  if (onward) {
    at = held;
    keep = std::min(kWindowMargin, w.count);
    std::memmove(own, own + static_cast<size_t>(w.count - keep) * frameBytes,
                 static_cast<size_t>(keep) * frameBytes);
  } else if (w.pinned != nullptr) {
    w.clear();
  }
  w.data = own;
  w.serial = 0;  // until the groups are in
  const int64_t start = at - keep;
  const int64_t end = std::min({std::max(last, first + sc.ahead) + 1, frames, start + kWindowFrames - kGroup});
  int64_t count = keep;
  while (start + count < end || count == keep) {
    const int64_t from = start + count;
    if (from >= frames) break;
    const int64_t blockEnd = std::min((from / kBlock + 1) * kBlock, frames);
    const int groups = static_cast<int>(
        std::max<int64_t>(1, (std::min(std::max(end, from + 1), blockEnd) - from + kGroup - 1) / kGroup));
    int got = 0;
    if (!decodeSplitRiceGroups(s, from / kGroup, groups, valueFormFor(s.bitDepth),
                               own + static_cast<size_t>(count) * frameBytes, sc.rice, w.groups, &got))
      return false;
    count += got;
  }
  std::memset(own + static_cast<size_t>(count) * frameBytes, 0, static_cast<size_t>(kWindowPad) * frameBytes);
  w.stream = &s;
  w.serial = s.serial;
  w.form = valueFormFor(s.bitDepth);
  w.start = start;
  w.count = count;
  w.block = (start + count - 1) / kBlock;
  return first >= start && last < start + count;
}

// One of the thread's two windows for this one: the one it has, or a free
// one; its own when both are lent.
unsigned char* sharedFor(DecodedWindow& w, DecodeScratch& sc) {
  for (int free = 0; free < 2; ++free)
    for (int k = 0; k < 2; ++k)
      if (sc.sharedBy[k] == (free == 0 ? &w : nullptr)) {
        sc.sharedBy[k] = &w;
        return sc.shared[k].data();
      }
  return w.own;
}

}  // namespace

DecodeScratch::DecodeScratch() {
  for (auto& b : shared) b.assign(kWindowBytes, 0);
  for (auto& b : blocks) b.values.assign(static_cast<size_t>(kBlock) * kSplitRiceMaxChannels, 0);
}

bool holdFrames(DecodedWindow& w, const SplitRiceStream& s, int64_t first, int64_t last,
                DecodeScratch& sc) {
  const auto frames = static_cast<int64_t>(s.numFrames);
  if (frames <= 0 || s.channels < 1 || s.channels > kSplitRiceMaxChannels) return false;
  first = std::clamp<int64_t>(first, 0, frames - 1);
  last = std::clamp<int64_t>(last, first, frames - 1);
  if (w.holds(&s, first, last)) return true;
  const bool adaptive = splitRiceIsAdaptive(s);
  if (adaptive && !sc.shareBlocks) {
    if (holdGroups(w, s, first, last, sc, sc.shareWindows ? sharedFor(w, sc) : w.own)) return true;
    w.clear();
    return false;
  }
  // Frames the voice plays once: only the groups this audio block reads.
  if (sc.groupReads && (sc.onceUnlessCached ? sc.groupTails : first < sc.onceBefore) && splitRiceHasGroups(s)) {
    if (sc.onceUnlessCached && sc.cache != nullptr) {
      CachedBlock* c = sc.cache->acquireReady(s, first / kBlock);
      if (c != nullptr && first >= c->start && last < c->start + c->count) {
        if (w.pinned != c) sc.cache->want(s, c->block + 1);
        readCached(w, s, c);
        return true;
      }
      DecodedBlockCache::release(c);
    }
    if (holdGroups(w, s, first, last, sc, adaptive && sc.shareWindows ? sharedFor(w, sc) : w.own)) {
      // The loop's first block decoded ahead, off this thread, as the voice
      // gets to the block before it.
      const int64_t next = w.block + 1;
      if (!sc.onceUnlessCached && sc.cache != nullptr && next * kBlock >= sc.onceBefore) sc.cache->want(s, next);
      return true;
    }
    w.clear();
  }
  // From the blocks every voice shares: the block the last frame is in,
  // whose margin often holds the first too, or the first frame's.
  if (sc.cache != nullptr && sc.cache->active()) {
    const int64_t blocks[2] = {last / kBlock, first / kBlock};
    for (int i = 0; i < (blocks[0] == blocks[1] ? 1 : 2); ++i) {
      if (blocks[i] * kBlock - kWindowMargin > first) continue;
      CachedBlock* c = sc.cache->acquire(s, blocks[i], sc);
      if (c == nullptr) break;
      if (first >= c->start && last < c->start + c->count) {
        // The next one decoded ahead, off this thread, when the window first
        // moves into this block.
        if (w.pinned != c) sc.cache->want(s, c->block + 1);
        if (sc.loopFrames > 0 && c->block * kBlock >= sc.onceBefore) sc.cache->readInLoop(*c, sc.loopFrames);
        readCached(w, s, c);
        return true;
      }
      DecodedBlockCache::release(c);
    }
  }
  // Decoded into the window's own storage.
  if (w.pinned != nullptr) {
    w.clear();
    w.data = w.own;
  }

  // On from the block it holds, when the frames wanted begin in its last
  // few: those are kept, and only the next block is decoded.
  const bool onward = w.serial == s.serial && w.block >= 0 && last / kBlock == w.block + 1 &&
                      w.start + w.count == (w.block + 1) * kBlock &&
                      first >= w.start + w.count - kWindowMargin;
  if (!onward) {
    // Anywhere else: the block the first frame is in.
    w.stream = &s;
    w.serial = s.serial;
    w.form = valueFormFor(s.bitDepth);  // the sample's own width
    const int64_t b = first / kBlock;
    if (!putBlock(w, s, b, 0, sc)) {
      w.clear();
      return false;
    }
    w.start = b * kBlock;
    w.count = s.framesInBlock(static_cast<size_t>(b));
    w.block = b;
    if (last < w.start + w.count) return true;
    // The frames run on into the next block: moved on below.
  }
  const size_t bytes = static_cast<size_t>(s.channels) * valueBytes(w.form);
  const int64_t keep = std::min(kWindowMargin, w.count);
  std::memmove(w.data, w.data + static_cast<size_t>(w.count - keep) * bytes,
               static_cast<size_t>(keep) * bytes);
  const int64_t b = w.block + 1;
  if (!putBlock(w, s, b, keep, sc)) {
    w.clear();
    return false;
  }
  w.start += w.count - keep;
  w.count = keep + s.framesInBlock(static_cast<size_t>(b));
  w.block = b;
  return w.holds(&s, first, last);
}

int32_t codedValue(const SplitRiceStream& s, const DecodedWindow* a, const DecodedWindow* b,
                   int64_t frame, int channel, DecodeScratch& sc) {
  if (frame < 0 || frame >= static_cast<int64_t>(s.numFrames)) return 0;
  const int ch = channel < s.channels ? channel : s.channels - 1;
  if (a != nullptr && a->holdsFrame(&s, frame)) return a->value(frame, ch);
  if (b != nullptr && b->holdsFrame(&s, frame)) return b->value(frame, ch);
  if (splitRiceIsAdaptive(s) && !(sc.shareBlocks && sc.cache != nullptr && sc.cache->active())) {
    constexpr int64_t kGroup = kSplitRiceGroupFrames;
    const int64_t group = frame / kGroup;
    const auto value = [&](const DecodeScratch::Group& g) { return g.values[(frame - group * kGroup) * s.channels + ch]; };
    for (const auto& g : sc.groups)
      if (g.serial == s.serial && g.group == group) return value(g);
    auto& g = sc.groups[sc.nextGroup];
    sc.nextGroup = (sc.nextGroup + 1) % static_cast<int>(std::size(sc.groups));
    g.serial = 0;
    if (!decodeSplitRiceGroup(s, group, g.values)) return 0;
    g.serial = s.serial;
    g.group = group;
    return value(g);
  }
  const int64_t block = frame / kBlock;
  // From the blocks every voice shares, through the ones this thread holds.
  if (sc.cache != nullptr && sc.cache->active()) {
    const uint64_t gen = sc.cache->generation();
    const ValueForm form = valueFormFor(s.bitDepth);
    const auto read = [&](const CachedBlock& c) -> int32_t {
      const size_t i = static_cast<size_t>((frame - c.start) * s.channels + ch);
      const unsigned char* p = c.data + i * valueBytes(form);
      if (form == ValueForm::I16) {
        int16_t v;
        std::memcpy(&v, p, 2);
        return v;
      }
      const int32_t v = p[0] | (p[1] << 8) | (p[2] << 16);
      return (v ^ 0x800000) - 0x800000;
    };
    for (const auto& pin : sc.pins)
      if (pin.block != nullptr && pin.generation == gen && pin.block->serial == s.serial &&
          frame >= pin.block->start && frame < pin.block->start + pin.block->count)
        return read(*pin.block);
    if (CachedBlock* c = sc.cache->acquire(s, block, sc); c != nullptr) {
      auto& pin = sc.pins[sc.nextPin];
      sc.nextPin = (sc.nextPin + 1) % static_cast<int>(std::size(sc.pins));
      if (pin.block != nullptr && pin.generation == gen) DecodedBlockCache::release(pin.block);
      pin = {c, gen};
      if (frame >= c->start && frame < c->start + c->count) return read(*c);
    }
  }
  DecodeScratch::Block* hit = nullptr;
  for (auto& k : sc.blocks)
    if (k.serial == s.serial && k.block == block) hit = &k;
  if (hit == nullptr) {
    hit = &sc.blocks[sc.next];
    sc.next ^= 1;
    if (!decodeSplitRiceBlock(s, static_cast<size_t>(block), hit->values.data(), sc.rice)) {
      hit->serial = 0;
      hit->block = -1;
      return 0;
    }
    sc.decodes.fetch_add(1, std::memory_order_relaxed);
    hit->serial = s.serial;
    hit->block = block;
  }
  return hit->values[static_cast<size_t>((frame - block * kBlock) * s.channels + ch)];
}

}  // namespace mp
