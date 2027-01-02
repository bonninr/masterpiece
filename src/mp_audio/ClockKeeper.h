// SPDX-License-Identifier: GPL-3.0-only
// The processor's clock while the organ plays. Linux leaves many Intel
// processors at their lowest clock while each core rests between two blocks: a
// Core i9-14900K played at 1.1 GHz of 5.7, with a quarter of its voices. While
// blocks take long and the clock stays low, a thread of the idle class on every
// processor keeps it busy, and the clock goes up. The system runs such a thread
// where nothing else wants to run, and each one steps aside every few
// microseconds.
//
// Linux on x86, nothing elsewhere. JUCE-free.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace mp {

// When the clock has to go up, from a look at the blocks every tenth of a
// second. Apart from the threads, for the tests.
class ClockRule {
public:
  static constexpr int kLookMs = 100;
  static constexpr int kHeavyPermille = 450;  // a block this full of its time asks for the clock
  static constexpr double kLow = 0.6;         // a low clock, of the highest
  static constexpr int kTrialMs = 500;        // by then it has gone up
  static constexpr double kRaised = 1.2;      // to this many times what it was
  static constexpr int kAgainMs = 60000;      // or the next trial waits this long, the one after twice as long
  static constexpr int kRestMs = 10000;       // this long with few voices, and the processor rests
  static constexpr double kFew = 0.6;         // of the voices that asked for the clock

  struct Look {
    int permille = 0;    // the longest block since the last look, in thousandths of its time
    int voices = 0;      // the most that sounded
    double clock = 1.0;  // the audio thread's processor, of the highest clock it has
  };
  // Whether the clock is to be kept up until the next look.
  bool look(const Look& l, int64_t nowMs);
  bool on() const { return on_; }

private:
  void giveUp(int64_t nowMs);
  bool on_ = false;
  int64_t onAt_ = 0, manyAt_ = 0, raisedAt_ = 0, nextAt_ = 0;
  int againMs_ = kAgainMs;
  int voicesThen_ = 0;
  double clockThen_ = 1.0;
};

class ClockKeeper {
public:
  static bool supported();

  ClockKeeper() = default;
  ~ClockKeeper() { setOn(false); }
  ClockKeeper(const ClockKeeper&) = delete;
  ClockKeeper& operator=(const ClockKeeper&) = delete;

  // Not from the audio thread. One thread looks at the blocks, asleep until
  // one is heavy; the threads that keep the clock up start with the first need.
  void setOn(bool on);
  bool on() const { return leader_.joinable(); }

  // Audio thread, after every block: how full of its time it was, in
  // thousandths, and the voices that sounded.
  void block(int permille, int voices);

  // Whether the clock is kept up now.
  bool keeping() const { return keeping_.load(std::memory_order_relaxed); }

  // Before setOn(true): where a line for the log goes, and for the tests the
  // clock in place of the system's.
  std::function<void(const std::string&)> log;
  std::function<double()> clockForTests;

private:
  static constexpr uint32_t kRest = 0, kKeep = 1, kQuit = 2;
  void lead();
  void keep();
  double clock() const;
  void startKeepers();
  bool quitting();

  std::mutex switching_;  // one setOn() at a time
  std::thread leader_;
  std::vector<std::thread> keepers_;  // the leader's, and setOn()'s once that has gone
  std::mutex mutex_;
  std::condition_variable quitCv_;
  bool quit_ = false;                  // under mutex_
  std::atomic<bool> listening_{false};
  std::atomic<bool> keeping_{false};
  std::atomic<uint32_t> called_{0};    // a heavy block: the leader wakes
  std::atomic<uint32_t> work_{kRest};  // what the keepers do
  std::atomic<int> worst_{0}, voices_{0}, processor_{-1};
};

}  // namespace mp
