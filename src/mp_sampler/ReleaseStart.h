// SPDX-License-Identifier: GPL-3.0-only
// What a release says of its own start, for the match with the attack before
// it (ReleaseAlign.h): the same each time the pipe is let go, so it is worked
// out once and kept with the recording.
#pragma once
#include <atomic>

namespace mp {

namespace releasealign {

constexpr int kHarmonics = 3;

// One side in the pitch's own terms: a DFT bin for each harmonic, and the
// energy of what was read.
struct Bins {
  double re[kHarmonics] = {}, im[kHarmonics] = {};
  double energy = 0.0;
};

// Four reads' phasors of the fundamental, and what turns them by four.
struct Turn {
  float c[4] = {}, s[4] = {}, cs = 1.0f, sn = 0.0f;
};

}  // namespace releasealign

// Kept for the first place and period asked for, which a recording seldom has
// two of. Any thread that renders: the first to come writes it, the others go
// on by themselves until it is there. A copy of the recording knows nothing
// yet: its frames may be made anew.
class KnownStart {
public:
  KnownStart() = default;
  KnownStart(const KnownStart&) {}
  KnownStart& operator=(const KnownStart&) {
    state_.store(kNothing, std::memory_order_release);
    return *this;
  }
  bool has(double start, double period) const {
    return state_.load(std::memory_order_acquire) == kKnown && start_ == start && period_ == period;
  }
  bool knows(double start, double period, releasealign::Bins& bins, releasealign::Turn& turn) const {
    if (!has(start, period)) return false;
    bins = bins_;
    turn = turn_;
    return true;
  }
  void keep(double start, double period, const releasealign::Bins& bins, const releasealign::Turn& turn) {
    int nothing = kNothing;
    if (!state_.compare_exchange_strong(nothing, kWriting, std::memory_order_acquire, std::memory_order_relaxed)) return;
    start_ = start;
    period_ = period;
    bins_ = bins;
    turn_ = turn;
    state_.store(kKnown, std::memory_order_release);
  }

private:
  static constexpr int kNothing = 0, kWriting = 1, kKnown = 2;
  std::atomic<int> state_{kNothing};
  double start_ = 0.0, period_ = 0.0;
  releasealign::Bins bins_;
  releasealign::Turn turn_;
};

}  // namespace mp
