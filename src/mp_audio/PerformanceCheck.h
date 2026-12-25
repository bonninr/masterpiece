// SPDX-License-Identifier: GPL-3.0-only
// The performance check (#1422): the test a player does by hand, run by the
// program on the loaded organ. Every stop and coupler drawn, a chord struck
// again and again so the release tails pile up, the chord growing until a
// block comes late, and with every key down struck sooner and sooner; then
// the same with each option turned the other way:
// the faster engine, real-time render threads, every logical processor,
// bypass of all effects, quick sleep of the render threads, and a series of
// render thread counts (#1684). The most voices each setup sounded with every block
// in time, the best combination of the options that helped, and the
// player's own settings back at the end.
//
// The check drives a Rig, which plays the organ and reads its counters; the
// program's rig is the processor (PerformanceCheckWindow.cpp), the tests'
// one a model. JUCE-free, message thread only, stepped by tick().
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mp {

// The options the check turns over.
struct PerfSetup {
  bool faster = true;          // the faster audio engine (AVX2, NEON)
  bool realtime = false;       // real-time render threads
  bool everyProcessor = true;  // render on every logical processor
  bool bypassEffects = false;  // bypass all effects (wind, tremulant, swell, voicing)
  bool quickSleep = false;     // render threads sleep at once on an atomic wait
  int sharing = 0;             // 0 chunks of 16, 1 fixed shares, 2 chunks of 32
  int prefetch = 0;            // software prefetch, voices ahead; 0 off
  int threads = 0;             // render threads chosen, the audio thread included; 0 automatic
  bool operator==(const PerfSetup& o) const {
    return faster == o.faster && realtime == o.realtime && everyProcessor == o.everyProcessor &&
           bypassEffects == o.bypassEffects && quickSleep == o.quickSleep && sharing == o.sharing &&
           prefetch == o.prefetch && threads == o.threads;
  }
  bool operator!=(const PerfSetup& o) const { return !(*this == o); }
};

// "Faster engine on, real-time threads off, ...": the setup in words, for
// the report.
std::string describeSetup(const PerfSetup& s);

// A fixed piece of arithmetic timed several times, the fastest kept:
// operations a microsecond on the core the caller runs on. Two readings
// compare the processor's speed at two moments (clock, heat, power).
double processorSpeed();

class PerformanceCheck {
public:
  class Rig {
  public:
    virtual ~Rig() = default;
    // Takes in the player's settings and registration, to put back later.
    virtual PerfSetup save() = 0;
    // Every stop and coupler drawn, the voice limit that follows the
    // computer off.
    virtual void fullOrgan() = 0;
    virtual void apply(const PerfSetup& s) = 0;
    // The keys the chord can grow to, over every manual.
    virtual int keyCount() const = 0;
    // The first `keys` keys of the chord down, the rest up.
    virtual void hold(int keys) = 0;
    // The stops the check draws one at a time (#1534), 0 when it draws them
    // all at once: on a large organ one key more is too large a step, and a
    // run late at two keys says little. `drawStops(n)` leaves the first n of
    // them drawn and the rest in; fullOrgan() draws them all.
    virtual int stopCount() const { return 0; }
    virtual void drawStops(int) {}
    virtual int64_t lateBlocks() const = 0;
    virtual int voices() const = 0;
    // The player's limit: past it the engine sounds no more voices.
    virtual int voiceLimit() const = 0;
    // The player's settings and registration back, every key up.
    virtual void restore() = 0;
    // The processor's speed now (processorSpeed()), 0 when unknown: a run on
    // a processor slowed by heat reads lower than the first.
    virtual double speed() { return 0.0; }
    // What the system says of the processor's heat ("71 °C", "serious"),
    // empty when it says nothing.
    virtual std::string heat() { return {}; }
    // The logical processors the program may use, 0 when unknown: the
    // series of render thread counts goes up to it (#1684).
    virtual int logicalProcessors() const { return 0; }
    // The threads that render now, the audio thread included; 0 unknown.
    virtual int threadsNow() const { return 0; }
  };

  // Again: the player's settings measured once more at the end, against
  // the first run: a gap between the two is the computer slowing down.
  // FixedShares and Chunks32 set the sharing, from the player's; Prefetch
  // turns prefetch on (kPrefetchVoices ahead) or off. Threads stands for
  // the series of render thread counts (threadSeries()), a run for each,
  // in place of EveryProcessor when the rig knows its processors.
  enum class Option { None, Faster, Realtime, EveryProcessor, BypassEffects, QuickSleep, FixedShares, Chunks32,
                      Prefetch, Threads, Best, Again };
  static constexpr int kPrefetchVoices = 4;
  static const char* optionName(Option o);
  // The render thread counts to measure on `processors` logical
  // processors, the count in use (`now`) left out: 2, 4, 8, 12, 16, 24
  // and so on below the processors, and the processors themselves.
  static std::vector<int> threadSeries(int processors, int now);

  // One setup measured.
  struct Run {
    Option option = Option::None;  // None for the player's own settings
    PerfSetup setup;
    int voices = 0;       // the most voices sounding with every block in time
    int keys = 0;         // the largest chord held with every block in time
    int stops = 0;        // the stops drawn at the most voices, 0 every stop
    bool late = false;    // stopped by a late block
    bool reachedTop = false;  // every key at every pace, or the voice limit, with no late block
    bool atLimit = false;     // stopped by the player's voice limit
    double speed = 0.0;       // processorSpeed() as the run began, 0 unknown
    std::string heat;         // Rig::heat() as the run began
    int threadsUsed = 0;      // Rig::threadsNow() as the run began, 0 unknown
  };

  struct Timing {
    int settleMs = 800;   // after a change of setup, before the first chord
    int strikeMs = 300;   // the chord held, then struck again
    int levelMs = 1200;   // one chord size, measured after the grace
    // The start of a chord, not measured: cores waking after the pause
    // before it and every voice starting at once came late on their own,
    // and ended runs at 0 voices on a 24-thread computer (#1505).
    int graceMs = 200;
    int maxMs = 600000;   // the whole check, at most
    // Every key held in time: the chord held shorter and shorter, down to
    // this, for as long as more of its tails sound at once.
    int soonestMs = 75;
  };

  PerformanceCheck(Rig& rig, Timing t) : rig_(rig), t_(t) {}
  explicit PerformanceCheck(Rig& rig) : PerformanceCheck(rig, Timing{}) {}
  ~PerformanceCheck();

  // `available` lists the options this computer offers (real-time threads
  // are not on Android, the faster engine needs AVX2 or NEON).
  void start(int64_t nowMs, const std::vector<Option>& available);
  // Moves the check on. Returns true while it runs.
  bool tick(int64_t nowMs);
  // Stops at once: every key up, the player's settings back.
  void cancel();

  enum class Phase { Idle, Settle, Level, Done };
  bool running() const { return phase_ != Phase::Idle && phase_ != Phase::Done; }
  bool done() const { return phase_ == Phase::Done; }
  bool cancelled() const { return cancelled_; }
  const std::vector<Run>& runs() const { return runs_; }
  // The setup measured best, and its run; the player's own when nothing
  // did better. Better means more than kGainPercent more voices, or more
  // than the spread of the player's two runs when that is larger: a gain
  // inside that spread is the computer's own variation.
  const Run* best() const;
  // How far the player's two runs (the first and "Your settings again")
  // lie apart, in percent of the lower; -1 before both ran.
  int spreadPercent() const;
  const PerfSetup& playerSetup() const { return player_; }
  // How far: the run in hand and how many there will be.
  int runIndex() const { return static_cast<int>(runs_.size()); }
  // The time left, in ms: the run under way to its expected length, then
  // `runsAfter` more. The first run grows its chord from one key and takes
  // longest; the later ones start at half its chord. `finishedMs`: how long
  // each finished run took, in order.
  static int64_t estimateLeftMs(const std::vector<int64_t>& finishedMs, int64_t currentMs, int runsAfter);
  int runCount() const { return static_cast<int>(runs_.size() + plan_.size()) + (phase_ == Phase::Settle || phase_ == Phase::Level ? 1 : 0); }
  int chordNow() const { return keys_; }
  int stopsNow() const { return stops_; }

  // The share of voices a setup must add over the player's own to count as
  // better: below it is the noise of one run against another.
  // 5%: a setup that gains less keeps the player's, which holds up better
  // under the load of real playing than a marginal winner.
  static constexpr int kGainPercent = 5;
  // The next chord size after `keys`.
  static int nextChord(int keys, int top);

private:
  void beginRun(int64_t nowMs);
  void endRun(int64_t nowMs);
  void finish();

  Rig& rig_;
  Timing t_;
  Phase phase_ = Phase::Idle;
  bool cancelled_ = false;
  PerfSetup player_;
  // A run to come: its option, and for Option::Threads its thread count.
  struct Step {
    Option option = Option::None;
    int threads = 0;
  };
  std::vector<Step> plan_;  // the runs still to measure
  bool bestPlanned_ = false;
  bool againPlanned_ = false;
  PerfSetup combined_;        // the options that helped, together
  std::vector<Run> runs_;
  Run run_;
  int64_t startedMs_ = 0;
  int64_t phaseMs_ = 0;
  int64_t strikeMs_ = 0;
  int64_t lateAt_ = 0;
  int keys_ = 0;
  // Where a run's chord starts: one key for the first run, then half the
  // first run's chord, which spares each later run the small chords every
  // computer holds. A run late on its first chord starts over from one key.
  int startKeys_ = 1;
  bool fromOne_ = false;
  int levelVoices_ = 0;
  bool struck_ = false;
  // How long the chord is held now before it is struck again, and that of the
  // last level in time with its voices.
  int heldMs_ = 0;
  int timelyMs_ = 0;
  int timelyVoices_ = 0;
  // Stop by stop (#1534): once a chord comes late, the check holds that
  // chord again with fewer stops and draws them one at a time, from about
  // the voices the chord before sounded, until a block comes late again.
  bool byStops_ = false;
  int stops_ = 0;
};

}  // namespace mp
