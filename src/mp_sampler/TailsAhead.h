// SPDX-License-Identifier: GPL-3.0-only
// Release tails ahead of time (VoiceEngine::setTailsAhead). Nothing the player
// does reaches the tail of a pipe let go, so what it sounds in the next
// hundredths of a second is known. Rendered then, for several blocks at one
// visit, it costs its frames and one visit for them all; and the block that
// strikes the next chord finds most of the tails done. What is done waits
// here, a stretch of sound for each bus, until its block comes.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "ZeroPages.h"

namespace mp {

// The stretches. Audio thread, except prepare(). A stretch has a plane for each
// channel, and two more for the wind's tilt (#1322): the sound times each
// pipe's tilt, of which the part above a low-pass is added as it is played.
class TailRings {
public:
  // `reach`: the farthest a stretch ever goes past the start of a block. The
  // memory of a stretch is taken from the system when it is first used, that
  // of the first few now.
  void prepare(int channels, int reach, int rings) {
    channels_ = std::max(1, channels);
    planes_ = channels_ + kTilts;
    reach_ = std::max(1, reach);
    room_ = static_cast<size_t>(reach_) * 2;
    rings_.assign(static_cast<size_t>(std::max(0, rings)), Ring{});
    used_ = 0;
    const size_t each = static_cast<size_t>(planes_) * room_ * sizeof(float);
    if (rings_.empty() || !data_.assign(rings_.size() * each)) {
      data_.clear();
      rings_.clear();
      return;
    }
    std::memset(data_.data(), 0, std::min<size_t>(kReady, rings_.size()) * each);
  }
  int reach() const { return reach_; }
  int count() const { return static_cast<int>(rings_.size()); }
  int used() const { return used_; }
  bool used(int ring) const { return at(ring).used; }
  int mixBus(int ring) const { return at(ring).mixBus; }
  int bus(int ring) const { return at(ring).bus; }
  bool sounds(int ring) const { return at(ring).used && at(ring).fill > 0; }

  // A stretch for this bus, from frame `now` on. -1 when every one is taken.
  int take(int mixBus, int bus, uint32_t now) {
    for (size_t r = 0; r < rings_.size(); ++r) {
      if (rings_[r].used) continue;
      rings_[r] = Ring{true, false, mixBus, bus, now, 0, 0, {0.0f, 0.0f}};
      ++used_;
      return static_cast<int>(r);
    }
    return -1;
  }

  // Every plane from frame `now` on, with room to the reach. What an earlier
  // block left unplayed is dropped.
  void begin(int ring, uint32_t now) {
    Ring& x = at(ring);
    const auto late = static_cast<int32_t>(now - x.now);
    if (late != 0) drop(ring, late < 0 ? x.fill : std::min(late, x.fill));
    x.now = now;
    if (x.read + static_cast<size_t>(reach_) <= room_) return;
    // To the front, and silence where it stood.
    for (int p = 0; p < planes_; ++p) {
      float* const d = base(ring, p);
      std::memmove(d, d + x.read, static_cast<size_t>(x.fill) * sizeof(float));
      std::fill(d + x.fill, d + x.read + static_cast<size_t>(x.fill), 0.0f);
    }
    x.read = 0;
  }
  float* plane(int ring, int channel) { return base(ring, channel) + at(ring).read; }
  float* tilt(int ring, int channel) { return base(ring, channels_ + channel) + at(ring).read; }
  // Sound was added up to `to` frames past the block's start, tilted or not.
  void wrote(int ring, int to, bool tilted) {
    Ring& x = at(ring);
    x.fill = std::max(x.fill, std::min(to, reach_));
    x.tilted = x.tilted || tilted;
  }

  // The block's own frames, in a line from level `from` to level `to`, added to
  // `out` and gone from the stretch. False when there were none: the stretch is
  // free again. The tilt's filter plays on to the end of the block, and one
  // block past the last sound, so what it holds dies away.
  bool play(int ring, float* const* out, int channels, int frames, float from, float to, float tiltCoef) {
    Ring& x = at(ring);
    const bool over = x.fill <= 0;
    if (over && !x.tilted) {
      x.used = false;
      --used_;
      return false;
    }
    const int n = std::min(frames, x.tilted ? reach_ : x.fill);
    const float step = from == to ? 0.0f : (to - from) / static_cast<float>(frames);
    for (int c = 0; c < std::min(channels, channels_); ++c) {
      float* const p = plane(ring, c);
      if (x.tilted && c < kTilts) {
        const float* const t = tilt(ring, c);
        float low = x.low[c];
        for (int i = 0; i < n; ++i) {
          low += tiltCoef * (t[i] - low);
          p[i] += t[i] - low;
        }
        x.low[c] = std::fabs(low) < 1.0e-20f ? 0.0f : low;
      }
      float* const o = out[c];
      if (step != 0.0f)
        for (int i = 0; i < n; ++i) o[i] += p[i] * (from + step * static_cast<float>(i));
      else if (to == 1.0f)
        for (int i = 0; i < n; ++i) o[i] += p[i];
      else
        for (int i = 0; i < n; ++i) o[i] += p[i] * to;
    }
    drop(ring, n);
    x.tilted = x.tilted && !over;
    x.now += static_cast<uint32_t>(frames);
    return true;
  }

  void clear() {
    for (size_t r = 0; r < rings_.size(); ++r) {
      if (!rings_[r].used) continue;
      drop(static_cast<int>(r), rings_[r].fill);
      rings_[r].used = false;
    }
    used_ = 0;
  }

  static constexpr int kTilts = 2;

private:
  static constexpr size_t kReady = 4;
  struct Ring {
    bool used = false, tilted = false;
    int mixBus = 0, bus = 0;
    uint32_t now = 0;  // the frame that stands at `read`
    size_t read = 0;
    int fill = 0;      // frames from `read` on that may hold sound
    float low[kTilts] = {0.0f, 0.0f};
  };
  Ring& at(int ring) { return rings_[static_cast<size_t>(ring)]; }
  const Ring& at(int ring) const { return rings_[static_cast<size_t>(ring)]; }
  float* base(int ring, int plane) {
    return reinterpret_cast<float*>(data_.data()) +
           (static_cast<size_t>(ring) * static_cast<size_t>(planes_) + static_cast<size_t>(plane)) * room_;
  }
  // The first `frames` of a stretch played or passed over: silence behind them,
  // which is what the next sound added there is added to.
  void drop(int ring, int frames) {
    Ring& x = at(ring);
    for (int p = 0; p < planes_; ++p) {
      float* const d = base(ring, p) + x.read;
      std::fill(d, d + frames, 0.0f);
    }
    x.read += static_cast<size_t>(frames);
    x.fill = std::max(0, x.fill - frames);
  }
  int channels_ = 2, planes_ = 2 + kTilts, reach_ = 0, used_ = 0;
  size_t room_ = 0;
  std::vector<Ring> rings_;
  ZeroPages data_;
};

// How much of the tails' work a block takes on. What it has to do is not
// chosen: the pipes held, those that start and stop, the tails whose sound
// ends inside it. Beside that it works ahead up to a level a little above what
// the blocks have done on average, so the quiet ones do the work of those that
// strike a chord. In frames of one voice, counted from what there is to do and
// never read off a clock: the same playing gives the same work.
struct AheadPlan {
  // What a visit to a voice costs beside its frames, and a start and a release
  // beside the visit.
  static constexpr double kVisit = 200.0, kStart = 250.0, kRelease = 450.0;
  static constexpr double kLevel = 1.25, kLeast = 0.25, kMemorySeconds = 0.27;
  // A stretch goes this far, or three blocks where those are more, and a tail
  // is taken up again once less than three sevenths of that is left of it.
  static constexpr int kReach = 1792;
  static int reachFor(int frames, int most) { return std::min(most, std::max(kReach, 3 * frames)); }
  static int marginFor(int reach) { return reach * 3 / 7; }

  double average = 0.0;
  // Work past `must` this block has room for. A block in which nothing much
  // starts or stops always has some, so a level that began low rises.
  double room(double must, bool struck) const {
    return std::max(kLevel * average - must, struck ? 0.0 : kLeast * must);
  }
  void did(double work, double seconds) {
    average += (work - average) * std::min(1.0, std::max(0.0, seconds) / kMemorySeconds);
  }
};

}  // namespace mp
