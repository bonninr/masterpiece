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

struct SplitRiceStream;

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
  // What things cost, in frames of a tail at rest: a visit to a voice beside
  // its frames, a frame of a voice held, a frame that two samples sound in
  // while an attack crossfades into its release, and a pipe's start and its
  // release beside all that. Fitted to the times of whole blocks of up to
  // eighty thousand voices, plain and packed, on 4, 8 and 22 threads, so that
  // the blocks round a chord come out level. Half of a start is the lists that
  // one thread makes while the others wait; of a release, the match with its
  // attack.
  static constexpr double kVisit = 150.0, kHeldFrame = 1.5, kFadeFrame = 2.6, kStart = 1500.0, kRelease = 1500.0;
  static double heldVisit(double frames) { return kVisit + kHeldFrame * frames; }
  // The level kept, against the work of the last blocks. One in which many
  // pipes start or stop gets no more than that work: its tails wait for the
  // quiet blocks after it.
  static constexpr double kLevel = 1.1, kStruckLevel = 1.0, kLeast = 0.1, kMemorySeconds = 0.27;
  // A stretch goes this far, or three blocks where those are more, and a tail
  // is taken up again once less than three sevenths of that is left of it.
  static constexpr int kReach = 1792;
  static int reachFor(int frames, int most) { return std::min(most, std::max(kReach, 3 * frames)); }
  static int marginFor(int reach) { return reach * 3 / 7; }

  double average = 0.0;
  // Work past `must` this block has room for. A block in which nothing much
  // starts or stops always has some, so a level that began low rises.
  double room(double must, bool struck) const {
    return struck ? std::max(0.0, kStruckLevel * average - must) : std::max(kLevel * average - must, kLeast * must);
  }
  void did(double work, double seconds) {
    average += (work - average) * std::min(1.0, std::max(0.0, seconds) / kMemorySeconds);
  }
};

// A tail that only has to be read and added: past its crossfade, its step and
// its level at rest, with no shelf. One at the recorded pitch from a whole
// frame is added as it is stored, another is read between the frames. A visit
// to it reads this, one cache line, and the sample, and nothing else of the
// voice; what changed of the voice is written back when the run closes.
struct alignas(64) TailRun {
  enum class Form : uint8_t { None, Groups, I16, I20, I24, F32 };
  const uint8_t* at = nullptr;             // Groups: the next one; else where the sample's values start
  uint32_t room = 0;                       // Groups: the bytes from there to the end of their block
  uint32_t frame = 0;                      // the next it plays
  uint32_t part = 0;                       // and how far past it, in 32 bits of fraction
  uint32_t step = 0;                       // from frame to frame, times 2^30; 0 at the recorded pitch
  int32_t left = 0;                        // the frames of the run from there on
  int32_t rest = 0;                        // the frames until its level is looked at again
  float gain = 0.0f;                       // of its level, its pipe's own
  float scale = 0.0f;                      // and what a count is worth, at its recording's level
  float still = 0.0f;                      // what it keeps of the wind, the shades and the voicing
  float level = 0.0f;                      // that and the levels the player and the organ move, at the last visit
  float tilt = 0.0f;                       // the wind's on its harmonics (#1322)
  int16_t rank = -1, pair = 0, layer = -1, box = -1;
  uint16_t setting = 0;                    // VoiceEngine::tiltSetting_ when it opened
  Form form = Form::None;
  uint8_t channels = 0;
  bool open() const { return form != Form::None; }
  // The longest step that has room, and one as it is held.
  static constexpr double kMostStep = 3.99;
  static uint32_t held(double ratio) { return static_cast<uint32_t>(ratio * 1073741824.0 + 0.5); }
};
static_assert(sizeof(TailRun) == 64);

// Tails that read at the same places between the frames of their samples, as
// those of a chest do that were let go together: their frames are added up as
// they are stored, and the sum is read between its frames once for them all.
struct RunClock {
  uint32_t step = 0, part = 0;  // as each run has them
  int from = 0, to = 0, channels = 0;
  bool open = false, any = false, tilted = false;
  float* raw[2] = {};      // plain, and times each pipe's tilt; clear but for what the tails wrote
  float* alone = nullptr;  // one tail's, where it goes into two sums
  static constexpr int kBefore = kAdaptiveFrames;  // room for whole groups on either side
  static constexpr uint32_t kMostStep = 1105954078;  // 1.03, as a run holds it
  static constexpr size_t frames(size_t reach) { return reach + reach / 32 + 2 * kAdaptiveFrames + 112; }
  // Fewer tails than this cost less one by one.
  static constexpr int kFew = 4;
  static bool fits(const TailRun& r) { return r.open() && r.step != 0 && r.step <= kMostStep; }
  bool takes(const TailRun& r, int at, int until) const {
    return open && r.step == step && r.part == part && r.channels == channels && at == from && until == to;
  }
};

// The order a thread takes its visits in: those that read with one clock one
// after another, the others first.
struct ClockOrder {
  static constexpr size_t kMost = 512, kPlaces = 1024;
  struct Clock {
    uint32_t step, part, span;
    uint16_t channels, tails;
  };
  size_t clocks = 0;
  Clock clock[kMost];
  uint16_t place[kPlaces];       // the clocks by their hash, each plus one; 0 for none
  uint16_t of[kMost];            // the clock of a visit, plus one, as the visits came
  uint16_t at[kMost], runs[kMost];  // the visits in order, and the clock each reads with, plus one
  void clear() {
    clocks = 0;
    std::fill(place, place + kPlaces, uint16_t{0});
  }
  // The visit `i` of those that came: with this run, or with none that shares.
  void add(size_t i, const TailRun* r, uint32_t span) {
    of[i] = 0;
    if (r == nullptr) return;
    uint64_t h = (uint64_t{r->step} << 32 | r->part) ^ (uint64_t{span} << 7) ^ r->channels;
    h *= 0x9E3779B97F4A7C15ull;
    for (size_t p = static_cast<size_t>(h >> 54);; p = (p + 1) % kPlaces) {
      if (place[p] == 0) {
        clock[clocks] = {r->step, r->part, span, r->channels, 1};
        of[i] = place[p] = static_cast<uint16_t>(++clocks);
        return;
      }
      Clock& c = clock[place[p] - 1];
      if (c.step != r->step || c.part != r->part || c.span != span || c.channels != r->channels) continue;
      ++c.tails;
      of[i] = place[p];
      return;
    }
  }
  // Of `count` visits; whether any share.
  bool sort(size_t count) {
    // Where each clock's visits go, behind those that share none.
    size_t next = count;
    for (size_t k = clocks; k-- > 0;) {
      Clock& c = clock[k];
      if (c.tails < RunClock::kFew) {
        c.channels = 0;
        continue;
      }
      next -= c.tails;
      c.tails = static_cast<uint16_t>(next);
    }
    const bool any = next < count;
    size_t alone = 0;
    for (size_t i = 0; i < count; ++i) {
      const uint16_t k = of[i];
      const bool shares = k != 0 && clock[k - 1].channels != 0;
      const size_t to = shares ? clock[k - 1].tails++ : alone++;
      at[to] = static_cast<uint16_t>(i);
      runs[to] = shares ? k : uint16_t{0};
    }
    return any;
  }
};

// What the runs of one thread add up before the channels are parted: samples of
// two channels, left and right side by side, those of one by themselves, and
// the same times each pipe's tilt. Clear outside [from, to).
struct RunSums {
  float* sum[2][2] = {};  // by channels less one, and tilted or not
  float* one = nullptr;   // one pipe's, where it goes into two sums
  float* flat[2][2] = {};  // tilted or not, by channel: what is read between the frames, its channels parted
  int from[3][2] = {}, to[3][2] = {};
  // What is read between the frames, unpacked first, a channel each.
  static constexpr int kHeld = 5 * kAdaptiveFrames, kHeldRoom = kHeld + 96, kHeldBefore = 8;
  float* held[2] = {};
  RunClock clock;
  bool between = false;  // a run was read between its frames, since the last list began
  static constexpr size_t floats(size_t reach) {
    return 12 * reach + 2 * (kHeldRoom + kHeldBefore) + 6 * RunClock::frames(reach);
  }
  uint64_t frames = 0;   // played by runs, since they were last counted
  uint64_t byClock = 0;  // and of those by a clock they shared
  void wrote(int channels, bool tilted, int a, int b) { reached(channels - 1, tilted, a, b); }
  void wroteFlat(bool tilted, int a, int b) { reached(2, tilted, a, b); }
  void reached(int kind, bool tilted, int a, int b) {
    int& lo = from[kind][tilted ? 1 : 0];
    int& hi = to[kind][tilted ? 1 : 0];
    lo = hi > lo ? std::min(lo, a) : a;
    hi = std::max(hi, b);
  }
  // Into the planes, and clear again. A plane past the sample's channels gets
  // its last one, as a voice by itself gives it.
  void part(float* const* planes, int channels, float* const* tilt, int tilts) {
    for (int t = 0; t < 2; ++t) {
      float* const* const out = t == 0 ? planes : tilt;
      const int count = t == 0 ? channels : std::min(channels, tilts);
      if (int &a = from[0][t], &b = to[0][t]; b > a) {
        float* const s = sum[0][t];
        for (int c = 0; c < count; ++c)
          for (int i = a; i < b; ++i) out[c][i] += s[i];
        std::fill(s + a, s + b, 0.0f);
        a = b = 0;
      }
      if (int &a = from[2][t], &b = to[2][t]; b > a) {
        for (int c = 0; c < count; ++c) {
          const float* const s = flat[t][std::min(c, 1)];
          for (int i = a; i < b; ++i) out[c][i] += s[i];
        }
        for (float* s : flat[t]) std::fill(s + a, s + b, 0.0f);
        a = b = 0;
      }
      if (int &a = from[1][t], &b = to[1][t]; b > a) {
        float* const s = sum[1][t];
        for (int c = 0; c < count; ++c) {
          const float* const x = s + std::min(c, 1);
          float* const o = out[c];
          for (int i = a; i < b; ++i) o[i] += x[2 * i];
        }
        std::fill(s + 2 * a, s + 2 * b, 0.0f);
        a = b = 0;
      }
    }
  }
};

}  // namespace mp
