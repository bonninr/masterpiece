// EQ per rank and per division: a parametric EQ each, as a pipe has (#1771),
// coming as a bass shelf and a brightness shelf, set on the Voicing tab and
// saved with the voicing; and where the rank stands, its pan and its stereo
// width, applied to the same groups after the EQ. A rank hears its
// division's EQ, then its own; the pans add (held to -1..+1), the widths
// multiply.
//
// A filter per voice would cost a full organ thousands of filters. Instead,
// the ranks that have an EQ play into buses of their own, one per EQ group
// and per enclosure bus they would otherwise have played into, and each such
// bus is filtered once per block and added into that enclosure bus before
// its shades act. So a rank with an EQ is still behind its swell box, and
// still goes to its output pair: the pairs are rendered one at a time, and
// each pair keeps its own filter memory.
//
// An EQ group is the thing whose EQ it is: a rank with an EQ of its own (its
// division's added to it), or a division whose ranks have none of their own.
// So moving a slider changes the filters of a group that exists, and the
// pipes already sounding hear it at once; a rank given its first EQ is heard
// with it from its next note.
//
// Costs nothing while no rank and no division has an EQ: no group exists,
// no bus is added, and the voices play into the enclosure buses exactly as
// before. A group whose EQ is taken away stays until the last of its pipes
// has stopped, and then goes.
//
// A pipe with a parametric EQ of its own (#1453) plays into a group of its
// own the same way: its rank's EQs and pan, then the pipe's bands. While
// no pipe has one, nothing of it runs.
//
// JUCE-free: the tests drive it without audio.
#pragma once

#include "OutputLimits.h"
#include "VoicingEq.h"
#include "../mp_dsp/SilentBlock.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <vector>

namespace mp {

// A rank's or a division's EQ and where it stands.
struct ShelfEq {
  VoicingEqSettings eq = toneeq::asComes();  // heard while on
  float pan = 0.0f;    // -1 left, +1 right
  float width = 1.0f;  // 0 mono, 1 as recorded, 2 twice as wide
  float spread = 0.0f;  // a rank's C side this far to the left, its C# side as far to the right (#1820)
  bool flat() const { return !toneeq::heard(eq) && pan == 0.0f && width == 1.0f && spread == 0.0f; }
  // The two shelves of earlier versions, a bass below 200 Hz and a
  // brightness above 3 kHz, with a pan and a width.
  static ShelfEq tone(float bassDb, float brightDb, float pan = 0.0f, float width = 1.0f) {
    return {toneeq::fromShelves(bassDb, brightDb), pan, width};
  }
};

class RankEq {
public:
  static constexpr int kMaxGroups = 32;    // buses at once: EQ'd ranks and sounding EQ'd pipes
  static constexpr int kMaxPairs = kMaxOutputs;  // mixer outputs, each its own filter memory
  static constexpr int kMaxChannels = 8;   // channels of a bus filtered
  static constexpr double kBassHz = toneeq::kBassHz;
  static constexpr double kBrightHz = toneeq::kBrightHz;
  static constexpr float kMaxDb = 12.0f;  // a pipe's own shelves, on its voice
  static constexpr float kMaxWidth = 2.0f;

  // The organ's ranks, each with its division's index or -1, how many
  // divisions, how many enclosure buses there are, and the rate. Clears
  // every EQ and every group. Only while no block is rendered.
  void configure(std::vector<int> rankDivision, int divisions, int baseBuses, double sampleRate) {
    rankDivision_ = std::move(rankDivision);
    for (int& d : rankDivision_)
      if (d >= divisions) d = -1;
    ranks_.assign(rankDivision_.size(), {});
    divisions_.assign(static_cast<size_t>(std::max(0, divisions)), {});
    ownerOfRank_.assign(rankDivision_.size(), -1);
    baseBuses_ = std::max(1, baseBuses);
    sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
    for (auto& g : groups_) {
      g = Group{};
      g.state.assign(stateSize(), {0.0f, 0.0f});
    }
    highWater_ = 0;
    wanted_ = false;
  }

  // The mixer's outputs in use: each group keeps filter memory for this many
  // (#1396), not for every output the program could have. Only while no
  // block is rendered.
  void setPairs(int pairs) {
    pairs_ = std::clamp(pairs, 1, kMaxPairs);
    for (auto& g : groups_) g.state.assign(stateSize(), {0.0f, 0.0f});
  }
  int pairs() const { return pairs_; }

  int rankCount() const { return static_cast<int>(ranks_.size()); }
  int divisionCount() const { return static_cast<int>(divisions_.size()); }
  int baseBuses() const { return baseBuses_; }

  // Every rank's and every division's EQ, in the orders configure() was
  // given; shorter lists leave the rest flat. Only while no block is
  // rendered: under the audio lock.
  void setParams(const std::vector<ShelfEq>& ranks, const std::vector<ShelfEq>& divisions) {
    for (size_t i = 0; i < ranks_.size(); ++i) ranks_[i] = i < ranks.size() ? clamp(ranks[i]) : ShelfEq{};
    for (size_t i = 0; i < divisions_.size(); ++i)
      divisions_[i] = i < divisions.size() ? clamp(divisions[i]) : ShelfEq{};
    wanted_ = false;
    for (size_t r = 0; r < ranks_.size(); ++r) {
      ownerOfRank_[r] = ownerFor(static_cast<int>(r));
      if (ownerOfRank_[r] >= 0) wanted_ = true;
    }
    // Groups that exist follow their owner's EQ now, so a held note hears it.
    for (auto& g : groups_)
      if (g.used) {
        if (g.pipe >= 0) designPipe(g);
        else design(g, g.owner);
      }
  }

  ShelfEq rank(int i) const { return i >= 0 && i < rankCount() ? ranks_[static_cast<size_t>(i)] : ShelfEq{}; }
  ShelfEq division(int i) const {
    return i >= 0 && i < divisionCount() ? divisions_[static_cast<size_t>(i)] : ShelfEq{};
  }

  // Every pipe's own EQ, by a slot the caller keeps for each pipe; groups that
  // exist follow at once. Only while no block is rendered.
  void setPipeEqs(std::vector<VoicingEqSettings> pipes) {
    pipeEqs_ = std::move(pipes);
    for (auto& g : groups_)
      if (g.used && g.pipe >= 0) designPipe(g);
  }
  int pipeEqCount() const { return static_cast<int>(pipeEqs_.size()); }

  // Whether any rank has an EQ: only then does a starting note need busFor().
  bool wanted() const { return wanted_; }
  // How many group buses are in use, from the first: the buses past the
  // enclosure buses that a block renders. 0 while nothing has an EQ.
  int groupBuses() const { return highWater_; }
  int busCount() const { return baseBuses_ + highWater_; }
  // The enclosure bus a group bus adds into.
  int parentOf(int group) const { return groups_[static_cast<size_t>(group)].parent; }

  // Audio thread, as a note starts: the bus a pipe of this rank plays into,
  // given the enclosure bus it would otherwise play into.
  // `pipe` the pipe's slot in setPipeEqs(), or -1: a pipe with an EQ heard
  // plays into a group of its own, with its rank's shelves too.
  // `side` the side of the chest it stands on, -1 the C side and +1 the C#
  // side: a rank with a spread has a group for each.
  int busFor(int rank, int parentBus, int pipe = -1, int side = 0) {
    if (rank >= rankCount()) rank = -1;
    if (pipe >= 0 && !pipeWanted(pipe)) pipe = -1;
    const int owner = pipe >= 0 ? -1 : rank < 0 ? -1 : ownerOfRank_[static_cast<size_t>(rank)];
    if (owner < 0 && pipe < 0) return parentBus;
    const int rankOwner = rank < 0 ? -1 : ownerOfRank_[static_cast<size_t>(rank)];
    if (rankOwner < 0 || rankOwner >= rankCount() || ranks_[static_cast<size_t>(rankOwner)].spread == 0.0f) side = 0;
    int free = -1, otherSide = -1;
    for (int i = 0; i < kMaxGroups; ++i) {
      const Group& g = groups_[static_cast<size_t>(i)];
      if (g.used && g.parent == parentBus && (pipe >= 0 ? g.pipe == pipe : g.pipe < 0 && g.owner == owner)) {
        if (g.side == side) return baseBuses_ + i;
        otherSide = i;
      }
      if (!g.used && free < 0) free = i;
    }
    if (free < 0 && otherSide >= 0) return baseBuses_ + otherSide;  // every bus taken: with its EQ, on the other side
    if (free < 0) return parentBus;  // every bus taken: this pipe plays without its EQ
    Group& g = groups_[static_cast<size_t>(free)];
    // Its memory kept, cleared: the audio thread makes nothing.
    auto state = std::move(g.state);
    g = Group{};
    g.state = std::move(state);
    std::fill(g.state.begin(), g.state.end(), std::array<float, 2>{0.0f, 0.0f});
    g.used = true;
    g.owner = owner;
    g.parent = parentBus;
    g.pipe = pipe;
    g.rank = rank;
    g.side = side;
    if (pipe >= 0) designPipe(g);
    else design(g, owner);
    highWater_ = std::max(highWater_, free + 1);
    return baseBuses_ + free;
  }

  // Audio thread, once a block before rendering: a group no longer wanted
  // goes once `voicesOn(bus)` says none of its pipes sounds. Nothing to do
  // while no group exists.
  template <class VoicesOn>
  void beginBlock(VoicesOn voicesOn) {
    if (highWater_ == 0) return;
    for (int i = 0; i < highWater_; ++i) {
      Group& g = groups_[static_cast<size_t>(i)];
      const bool wanted = g.pipe >= 0 ? pipeWanted(g.pipe) : ownerWanted(g.owner);
      if (g.used && !wanted && voicesOn(baseBuses_ + i) == 0) g.used = false;
    }
    while (highWater_ > 0 && !groups_[static_cast<size_t>(highWater_ - 1)].used) --highWater_;
  }

  // Audio thread: a group's bus filtered in place, with the filter memory of
  // this output pair.
  void process(int group, int pair, float* const* planes, int numChannels, int numFrames) {
    Group& g = groups_[static_cast<size_t>(group)];
    if (!g.used || g.bypass) return;
    pair = std::clamp(pair, 0, pairs_ - 1);
    const int channels = std::min(numChannels, kMaxChannels);
    if (g.state.size() < stateSize()) return;
    // A channel of silence through filters at rest stays silence: its
    // filters are left out (see atRest()).
    const bool skipping = skipsOn();
    bool quiet[kMaxChannels] = {};
    for (int c = 0; c < channels; ++c) {
      float* x = planes[c];
      if (skipping && dsp::blockIsPlusZero(x, numFrames) && atRest(g, pair, c)) {
        quiet[c] = true;
        continue;
      }
      for (int s = 0; s < g.filters; ++s) {
        const Biquad& f = g.filter[static_cast<size_t>(s)];
        if (f.unity) continue;
        float* z = g.state[(static_cast<size_t>(pair) * kMaxChannels + static_cast<size_t>(c)) * kFilters + static_cast<size_t>(s)].data();
        float z1 = z[0], z2 = z[1];
        for (int i = 0; i < numFrames; ++i) {
          const float in = x[i];
          const float out = f.b0 * in + z1;
          z1 = f.b1 * in - f.a1 * out + z2;
          z2 = f.b2 * in - f.a2 * out;
          x[i] = out;
        }
        z[0] = z1;
        z[1] = z2;
      }
    }
    // Where it stands: the width by mid and side, then the pan, on the first
    // two channels. At a width of 100% and the pan in the middle nothing is
    // done, so the samples are the shelves' own.
    if (channels < 2 || (g.width == 1.0f && g.pan == 0.0f)) return;
    // The width and the pan of two silent channels leave +0.0f in both.
    if (quiet[0] && quiet[1]) return;
    float* left = planes[0];
    float* right = planes[1];
    if (g.width != 1.0f) {
      const float w = g.width;
      for (int i = 0; i < numFrames; ++i) {
        const float mid = (left[i] + right[i]) * 0.5f;
        const float side = (left[i] - right[i]) * 0.5f * w;
        left[i] = mid + side;
        right[i] = mid - side;
      }
    }
    if (g.pan != 0.0f)
      for (int i = 0; i < numFrames; ++i) {
        left[i] *= g.gainLeft;
        right[i] *= g.gainRight;
      }
  }

  // Tests only: the skips of silent channels off, to compare the output
  // with and without them.
  static void setSkipsForTest(bool on) { skipSwitch().store(on, std::memory_order_relaxed); }

private:
  struct Biquad {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    bool unity = true;
  };
  static std::atomic<bool>& skipSwitch() {
    static std::atomic<bool> on{true};
    return on;
  }
  static bool skipsOn() { return skipSwitch().load(std::memory_order_relaxed); }
  // A group's filters: its division's bands and gain, its rank's, then a
  // pipe's. Each band keeps its place while its gain moves, so a held note
  // keeps the memory of each filter.
  static constexpr size_t kFilters = 3 * (VoicingEqSettings::kMaxBands + 1);
  struct Group {
    bool used = false;
    int owner = -1;   // a rank's index, or rankCount() + a division's; -1 for a pipe's
    int pipe = -1;    // a pipe's slot, for a pipe's own EQ
    int rank = -1;    // that pipe's rank
    int side = 0;     // -1 the C side, +1 the C# side, of a rank with a spread
    int parent = 0;   // the enclosure bus it adds into
    bool bypass = true;
    int filters = 0;  // in use, from the first
    std::array<Biquad, kFilters> filter{};
    float pan = 0.0f, width = 1.0f;
    float gainLeft = 1.0f, gainRight = 1.0f;
    // Transposed direct form II memory, [pair][channel][filter] each two
    // floats, for the pairs in use (setPairs).
    std::vector<std::array<float, 2>> state;
  };

  // Whether this channel's filters in use hold nothing: every memory is zero
  // and every b0 is not negative, so +0.0f in makes +0.0f out (b0 * +0 + +-0
  // is +0 for a b0 of zero or more) and leaves the memory zero again.
  bool atRest(const Group& g, int pair, int c) const {
    const size_t base = (static_cast<size_t>(pair) * kMaxChannels + static_cast<size_t>(c)) * kFilters;
    for (int s = 0; s < g.filters; ++s) {
      const Biquad& f = g.filter[static_cast<size_t>(s)];
      if (f.unity) continue;
      const auto& z = g.state[base + static_cast<size_t>(s)];
      if (!(f.b0 >= 0.0f) || z[0] != 0.0f || z[1] != 0.0f) return false;
    }
    return true;
  }

  static ShelfEq clamp(ShelfEq e) {
    e.pan = std::clamp(e.pan, -1.0f, 1.0f);
    e.width = std::clamp(e.width, 0.0f, kMaxWidth);
    e.spread = std::clamp(e.spread, -1.0f, 1.0f);
    return e;
  }
  int ownerFor(int r) const {
    if (!ranks_[static_cast<size_t>(r)].flat()) return r;
    const int d = rankDivision_[static_cast<size_t>(r)];
    if (d >= 0 && !divisions_[static_cast<size_t>(d)].flat()) return rankCount() + d;
    return -1;
  }
  bool ownerWanted(int owner) const {
    if (owner < 0) return false;
    if (owner < rankCount()) return !ranks_[static_cast<size_t>(owner)].flat();
    const int d = owner - rankCount();
    return d < divisionCount() && !divisions_[static_cast<size_t>(d)].flat();
  }

  bool pipeWanted(int pipe) const {
    return pipe >= 0 && pipe < pipeEqCount() && toneeq::heard(pipeEqs_[static_cast<size_t>(pipe)]);
  }
  // A pipe's group: its rank's EQs, pan and width, then its own bands.
  void designPipe(Group& g) const {
    design(g, g.rank >= 0 ? ownerOfRank_[static_cast<size_t>(g.rank)] : -1);
    if (g.pipe >= 0 && g.pipe < pipeEqCount()) addBands(g, pipeEqs_[static_cast<size_t>(g.pipe)]);
  }
  // A group's sound: a rank's division's EQ and its own, or a division's
  // alone; where it stands, a rank's pan added to its division's and its
  // width by the division's.
  void design(Group& g, int owner) const {
    g.filters = 0;
    g.bypass = true;
    float pan = 0.0f, width = 1.0f;
    if (owner >= 0 && owner < rankCount()) {
      const ShelfEq& r = ranks_[static_cast<size_t>(owner)];
      const int d = rankDivision_[static_cast<size_t>(owner)];
      pan = std::clamp(r.pan + r.spread * static_cast<float>(g.side), -1.0f, 1.0f);
      width = r.width;
      if (d >= 0) {
        const ShelfEq& div = divisions_[static_cast<size_t>(d)];
        addBands(g, div.eq);
        pan = std::clamp(pan + div.pan, -1.0f, 1.0f);
        width = std::clamp(width * div.width, 0.0f, kMaxWidth);
      }
      addBands(g, r.eq);
    } else if (owner >= rankCount() && owner - rankCount() < divisionCount()) {
      const ShelfEq& div = divisions_[static_cast<size_t>(owner - rankCount())];
      addBands(g, div.eq);
      pan = div.pan;
      width = div.width;
    }
    g.pan = pan;
    g.width = width;
    // A constant-power law, cos and sin of (pan + 1) pi/4, scaled so the
    // middle is unity and neither side is lifted: hard left is the left
    // channel as it was and the right one silent.
    const double theta = (static_cast<double>(pan) + 1.0) * 3.14159265358979323846 / 4.0;
    g.gainLeft = static_cast<float>(std::min(1.0, std::sqrt(2.0) * std::cos(theta)));
    g.gainRight = static_cast<float>(std::min(1.0, std::sqrt(2.0) * std::sin(theta)));
    if (pan <= -1.0f) g.gainRight = 0.0f;
    if (pan >= 1.0f) g.gainLeft = 0.0f;
    if (pan != 0.0f || width != 1.0f) g.bypass = false;
  }
  // An EQ's bands after the filters already there, one place each and one
  // for its gain; a band that does nothing, or an EQ that is off, passes
  // the sound through.
  void addBands(Group& g, const VoicingEqSettings& eq) const {
    const int count = std::clamp(eq.count, 0, VoicingEqSettings::kMaxBands);
    if (static_cast<size_t>(g.filters + count + 1) > kFilters) return;
    const auto c = VoicingEq::designAll(eq, sampleRate_);
    for (int b = 0; b < count; ++b) {
      Biquad& f = g.filter[static_cast<size_t>(g.filters++)];
      f = Biquad{};
      if (!eq.on || !c.active[static_cast<size_t>(b)]) continue;
      const auto& q = c.bands[static_cast<size_t>(b)];
      f = {static_cast<float>(q.b0), static_cast<float>(q.b1), static_cast<float>(q.b2), static_cast<float>(q.a1),
           static_cast<float>(q.a2), false};
      g.bypass = false;
    }
    // The EQ's own gain, as a band that only scales.
    Biquad& gain = g.filter[static_cast<size_t>(g.filters++)];
    gain = Biquad{};
    if (eq.on && c.gain != 1.0f) {
      gain = {c.gain, 0.0f, 0.0f, 0.0f, 0.0f, false};
      g.bypass = false;
    }
  }

  std::vector<int> rankDivision_;
  std::vector<ShelfEq> ranks_, divisions_;
  std::vector<int> ownerOfRank_;
  int baseBuses_ = 1;
  double sampleRate_ = 48000.0;
  std::array<Group, kMaxGroups> groups_{};
  int pairs_ = 1;
  size_t stateSize() const { return static_cast<size_t>(pairs_) * kMaxChannels * kFilters; }
  std::vector<VoicingEqSettings> pipeEqs_;
  int highWater_ = 0;
  bool wanted_ = false;
};

}  // namespace mp
