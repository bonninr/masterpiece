// The performance check (#1422) against a model computer: the chord grows
// until a block comes late, then everything is let go at once; each option
// is measured turned the other way, the options that helped together, and
// a chord that comes late held again with its stops drawn one at a time; and
// the player's settings and registration come back at the end, cancelled or
// not.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/PerformanceCheck.h"
#include "../src/mp_audio/SystemConditions.h"
#include <chrono>
#include <thread>

#include <algorithm>
#include <string>

namespace {

using mp::PerformanceCheck;
using mp::PerfSetup;

// A computer that keeps up with `capacity` voices; each key sounds 10.
struct ModelRig final : PerformanceCheck::Rig {
  int prefetchCost = 60;
  PerfSetup player{true, false, true, false};
  PerfSetup now = player;
  bool saved = false, full = false, restored = false;
  int held = 0, maxHeld = 0, keys = 60, limit = 0;
  // Stops drawn one at a time (#1534): with `stops` set, each key sounds a
  // voice per stop drawn.
  int stops = 0, drawn = 0;
  int64_t late = 0;
  // What a strike costs, in voices: charged to the block after every key
  // was up and a chord goes down.
  int strikeCost = 0;
  bool struckNow = false;
  // A late block this tick, and the ticks after one that still held keys.
  bool lateNow = false;
  int heldAfterLate = 0;

  int capacity() const {
    int c = 200;
    if (now.realtime) c += 60;       // helps
    if (now.bypassEffects) c += 40;  // helps
    if (!now.faster) c -= 80;        // hurts
    if (now.quickSleep) c += 60;     // helps
    if (now.sharing == 1) c += 30;   // helps
    if (now.sharing == 2) c += 100;  // helps more
    if (now.prefetch > 0) c -= prefetchCost;  // hurts
    if (now.realism == 1) c += 120;  // helps most, and changes the sound
    return c;
  }
  PerfSetup save() override {
    saved = true;
    return player;
  }
  void fullOrgan() override { full = true; }
  void apply(const PerfSetup& s) override { now = s; }
  int keyCount() const override { return keys; }
  int stopCount() const override { return stops; }
  void drawStops(int n) override { drawn = n; }
  void hold(int k) override {
    if (k > 0 && held == 0) struckNow = true;
    held = k;
    if (k > maxHeld) maxHeld = k;
  }
  int64_t lateBlocks() const override { return late; }
  int voices() const override {
    const int v = held * (stops > 0 ? drawn : 10);
    return limit > 0 ? std::min(limit, v) : v;
  }
  int voiceLimit() const override { return limit; }
  void restore() override {
    restored = true;
    now = player;
    held = 0;
  }
  // One block: late past the capacity.
  void block() {
    lateNow = voices() + (struckNow ? strikeCost : 0) > capacity();
    struckNow = false;
    if (lateNow) ++late;
  }
};

void runToEnd(PerformanceCheck& c, ModelRig& rig, int64_t& t) {
  for (int i = 0; i < 100000 && c.running(); ++i) {
    t += 20;
    rig.block();
    c.tick(t);
    if (rig.lateNow && rig.held > 0) ++rig.heldAfterLate;
  }
}

class PerformanceCheckTest final : public mp::test::Test {
public:
  PerformanceCheckTest() : Test("unit.engine.performance-check", mp::test::Category::Functional) {}
  void run() override {
    using O = PerformanceCheck::Option;
    const std::vector<O> all{O::Faster, O::Realtime, O::EveryProcessor, O::BypassEffects};
    {
      ModelRig rig;
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, all);
      MP_CHECK(rig.saved && rig.full, "the player's settings saved and the full organ drawn first");
      runToEnd(c, rig, t);
      MP_CHECK(c.done() && !c.cancelled(), "the check ends by itself");
      MP_CHECK(rig.restored && rig.now == rig.player && rig.held == 0,
               "the player's settings back and every key up");
      const auto& runs = c.runs();
      MP_CHECK(runs.size() == 6, "your settings, four options, your settings again: " + std::to_string(runs.size()));
      MP_CHECK(runs[0].option == O::None && runs[0].late, "your settings first, stopped by a late block");
      MP_CHECK(runs[0].voices <= 200 && runs[0].voices >= 150,
               "the voices held in time below the capacity of 200: " + std::to_string(runs[0].voices));
      MP_CHECK(runs[1].voices < runs[0].voices, "the faster engine off holds fewer: " + std::to_string(runs[1].voices));
      MP_CHECK(runs[2].voices > runs[0].voices, "real-time threads hold more: " + std::to_string(runs[2].voices));
      MP_CHECK(runs[4].option == O::BypassEffects && runs[4].voices > runs[0].voices,
               "bypassing the effects measured, and it holds more");
      MP_CHECK(c.best() == &runs[2] && !c.best()->setup.bypassEffects,
               "the best: real-time threads; bypassing the effects changes the sound and is never picked");
      MP_CHECK(runs[5].option == O::Again && runs[5].setup == rig.player && runs[5].voices == runs[0].voices,
               "your settings measured again at the end, as at the start");
      MP_CHECK(rig.late > 0 && rig.heldAfterLate == 0, "a late block lets every key go at the next tick");
    }
    {
      // The held chord (#1590), last: no strike after the first, so a
      // computer that pays 100 voices for a strike holds more of them, and
      // the check names the strikes as the limit. Never the best setup.
      ModelRig rig;
      rig.strikeCost = 100;
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {O::Realtime}, 0, true);
      runToEnd(c, rig, t);
      const auto& runs = c.runs();
      MP_CHECK(runs.size() == 4 && runs.back().option == O::Held && runs.back().setup == rig.player,
               "your settings, real-time, again, then the held chord: " + std::to_string(runs.size()));
      MP_CHECK(c.heldRun() == &runs.back() && runs.back().voices >= 150 && runs.back().voices <= 200,
               "the held chord reaches the render's capacity: " + std::to_string(runs.back().voices));
      MP_CHECK(runs[0].voices <= 100, "struck again, the strike takes half of it: " + std::to_string(runs[0].voices));
      MP_CHECK(c.strikesLimit(), "the strikes are named as the limit");
      MP_CHECK(c.best() != &runs.back(), "the held chord is never the best setup");
      MP_CHECK(rig.restored && rig.held == 0, "every key up at the end");
    }
    {
      ModelRig rig;
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {O::Realtime}, 0, true);
      runToEnd(c, rig, t);
      MP_CHECK(c.heldRun() != nullptr && !c.strikesLimit(),
               "a computer with free strikes: the voices are the limit");
    }
    {
      // Sound realism Fastest: measured against the player's step,
      // reported, and never picked, since it changes the sound.
      ModelRig rig;
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {O::Realtime, O::Fastest});
      runToEnd(c, rig, t);
      const auto& runs = c.runs();
      MP_CHECK(runs.size() == 4, "your settings, two options, your settings again: " + std::to_string(runs.size()));
      if (runs.size() == 4) {
        MP_CHECK(runs[2].option == O::Fastest && runs[2].setup.realism == 1 && runs[2].voices > runs[1].voices,
                 "Fastest measured, and it holds the most: " + std::to_string(runs[2].voices));
        MP_CHECK(c.best() == &runs[1] && c.best()->setup.realism == rig.player.realism,
                 "the best keeps the player's sound realism");
      }
      MP_CHECK(rig.now == rig.player, "the player's step back at the end");
    }
    {
      // The whole check at one chosen step: every run plays at it, the best
      // keeps it, Fastest is not measured again, and the player's own step
      // comes back at the end.
      ModelRig rig;
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {O::Realtime, O::Fastest}, 1);
      runToEnd(c, rig, t);
      bool allFastest = !c.runs().empty();
      for (const auto& r : c.runs()) allFastest = allFastest && r.setup.realism == 1 && r.option != O::Fastest;
      MP_CHECK(allFastest, "every run at Fastest, and no Fastest run of its own");
      MP_CHECK(c.best() != nullptr && c.best()->setup.realism == 1, "the best keeps the chosen step");
      MP_CHECK(rig.now == rig.player && rig.player.realism == 2, "the player's own step back at the end");
    }
    {
      // Ten stops, drawn one at a time once a chord comes late (#1534): 17
      // keys hold 170 voices, 22 keys come late, and 22 keys with 9 stops
      // hold 198 of the 200 the computer keeps up with.
      ModelRig rig;
      rig.stops = 10;
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {});
      runToEnd(c, rig, t);
      MP_CHECK(c.done() && c.runs().size() == 1, "one run");
      if (c.runs().size() == 1) {
        const auto& r = c.runs()[0];
        MP_CHECK(r.voices == 198, "the voices found stop by stop: " + std::to_string(r.voices));
        MP_CHECK(r.stops == 9 && r.keys == 17 && r.late,
                 "9 stops of 10, the largest chord with every stop 17 keys, ended by a late block: " +
                     std::to_string(r.stops) + " stops, " + std::to_string(r.keys) + " keys");
      }
      MP_CHECK(rig.drawn == 10, "every stop drawn again after the run");
      MP_CHECK(rig.heldAfterLate == 0, "a late block lets every key go at the next tick");
    }
    {
      // Nothing helps: the player's settings are the best.
      ModelRig rig;
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {O::Faster, O::EveryProcessor});
      runToEnd(c, rig, t);
      MP_CHECK(c.runs().size() == 4 && c.runs()[3].option == O::Again,
               "no combination run when no two options helped; your settings again at the end");
      MP_CHECK(c.best() == &c.runs()[0], "your settings stay the best");
    }
    {
      // Quick sleep of the render threads: measured, picked, applied by the
      // window from best(), the player's own back at the end.
      ModelRig rig;
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {O::QuickSleep});
      runToEnd(c, rig, t);
      const auto& runs = c.runs();
      MP_CHECK(runs.size() == 3 && runs[1].option == O::QuickSleep && runs[1].setup.quickSleep,
               "quick sleep measured on: " + std::to_string(runs.size()));
      MP_CHECK(runs[1].voices > runs[0].voices && c.best() == &runs[1], "quick sleep measured best");
      MP_CHECK(!rig.now.quickSleep, "the player's quick sleep back off");
      MP_CHECK(mp::describeSetup(runs[1].setup).find("quick sleep on") != std::string::npos,
               "the report names quick sleep: " + mp::describeSetup(runs[1].setup));
    }
    {
      // A computer that keeps up with every key: the top, no late block.
      ModelRig rig;
      rig.keys = 12;
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {});
      runToEnd(c, rig, t);
      MP_CHECK(c.runs().size() == 1 && c.runs()[0].reachedTop && !c.runs()[0].late,
               "every key held in time: the top reached");
      MP_CHECK(c.runs()[0].keys == 12 && c.runs()[0].voices == 120 && !c.runs()[0].atLimit, "all 12 keys, 120 voices");
      MP_CHECK(c.runs()[0].speed == 0.0 && c.runs()[0].heat.empty(), "a rig that measures no speed or heat reports none");
    }
    {
      // The voice limit reached first.
      ModelRig rig;
      rig.limit = 100;
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {});
      runToEnd(c, rig, t);
      MP_CHECK(c.runs()[0].reachedTop && c.runs()[0].atLimit && c.runs()[0].voices == 100,
               "stopped at the player's voice limit");
    }
    {
      // Cancelled half-way.
      ModelRig rig;
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, all);
      for (int i = 0; i < 150; ++i) {
        t += 20;
        rig.block();
        c.tick(t);
      }
      MP_CHECK(c.running() && rig.maxHeld > 0, "playing a chord half-way");
      c.cancel();
      MP_CHECK(c.cancelled() && !c.running(), "cancelled");
      MP_CHECK(rig.restored && rig.held == 0 && rig.now == rig.player, "cancelled: keys up, settings back");
    }
    {
      // Stopped after real-time threads were measured: the best so far is
      // there to keep, as the first-start check keeps it.
      ModelRig rig;
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {O::Realtime, O::Faster, O::EveryProcessor});
      for (int i = 0; i < 100000 && c.running() && c.runs().size() < 2; ++i) {
        t += 20;
        rig.block();
        c.tick(t);
      }
      c.cancel();
      MP_CHECK(c.cancelled() && c.runs().size() == 2, "stopped after two runs");
      MP_CHECK(c.best() != nullptr && c.best()->option == O::Realtime && c.best()->setup.realtime,
               "the best so far: real-time threads");
    }
    {
      // Both ways of sharing help: the combination takes the better one.
      ModelRig rig;
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {O::FixedShares, O::Chunks32, O::Prefetch});
      runToEnd(c, rig, t);
      const auto& runs = c.runs();
      MP_CHECK(runs.size() == 5, "your settings, three options, again; no combination of one: " + std::to_string(runs.size()));
      MP_CHECK(runs[1].setup.sharing == 1 && runs[2].setup.sharing == 2 && runs[3].setup.prefetch > 0,
               "fixed shares, chunks of 32, prefetch, each alone");
      MP_CHECK(runs[3].voices < runs[0].voices, "prefetch holds fewer here: " + std::to_string(runs[3].voices));
      MP_CHECK(c.best() == &runs[2], "the best: chunks of 32, " + std::to_string(runs[2].voices) + " voices");
      MP_CHECK(describeSetup(runs[2].setup).find("chunks of 32") != std::string::npos, "described: " + describeSetup(runs[2].setup));
    }
    {
      // Later runs start at half the first run's chord; one that cannot hold
      // even that starts over from one key, and still measures what it holds.
      ModelRig rig;
      rig.prefetchCost = 160;  // 40 voices: below the 80 of the starting chord
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {O::Prefetch});
      runToEnd(c, rig, t);
      const auto& runs = c.runs();
      MP_CHECK(runs.size() >= 2 && runs[1].option == O::Prefetch, "your settings, then prefetch");
      if (runs.size() >= 2) {
        MP_CHECK(runs[0].keys >= 16, "the first run grows to the computer's chord: " + std::to_string(runs[0].keys));
        MP_CHECK(runs[1].voices > 0 && runs[1].voices <= 40,
                 "a slow run starts over from one key and measures what it holds: " + std::to_string(runs[1].voices));
      }
    }
    {
      // Time left: a guess before the first run ends, then measured lengths.
      const auto left = [](std::vector<int64_t> done, int64_t now, int after) {
        return PerformanceCheck::estimateLeftMs(done, now, after);
      };
      MP_CHECK(left({}, 0, 7) == 25000 + 7 * 15000, "a first guess before any run ends");
      MP_CHECK(left({40000}, 5000, 6) == 24000 - 5000 + 6 * 24000, "later runs at 60% of the first");
      MP_CHECK(left({40000, 10000, 20000}, 3000, 2) == 15000 - 3000 + 2 * 15000, "later runs at their measured mean");
      MP_CHECK(left({40000}, 90000, 0) == 1000, "an overdue run still has a second to go");
    }
    {
      // The conditions the numbers hold for: busy and hot warn, idle and cool
      // describe themselves.
      MP_CHECK(mp::conditionsWarning(4, 52.0).empty(), "idle and cool: no warning");
      const auto busy = mp::conditionsWarning(35, -1.0);
      MP_CHECK(busy.find("35%") != std::string::npos && busy.find("web browsers") != std::string::npos,
               "busy: the share, and what to close: " + busy);
      const auto hot = mp::conditionsWarning(3, 86.4);
      MP_CHECK(hot.find("86") != std::string::npos && hot.find("hot processor") != std::string::npos,
               "hot: the temperature, and that the numbers can read low: " + hot);
      MP_CHECK(mp::describeConditions(4, 52.0) == "4% busy, 52 \xC2\xB0" "C", "busy and warm, in short");
      MP_CHECK(mp::describeConditions(-1, -1.0) == "load unknown", "nothing known");
      mp::ProcessorBusy b;
      b.begin();
      std::this_thread::sleep_for(std::chrono::milliseconds(120));
      const int pct = b.percent();
      MP_CHECK(pct >= -1 && pct <= 100, "a share of the processor, or unknown: " + std::to_string(pct));
      const double t = mp::processorTemperatureC();
      MP_CHECK(t == -1.0 || (t > 0.0 && t < 130.0), "a temperature, or none: " + std::to_string(t));
    }
    {
      // Destroyed while running, as when the window closes.
      ModelRig rig;
      {
        PerformanceCheck c(rig);
        c.start(0, all);
        c.tick(20);
      }
      MP_CHECK(rig.restored, "a check that goes away puts the settings back");
    }
    MP_CHECK(PerformanceCheck::nextChord(1, 60) == 2 && PerformanceCheck::nextChord(30, 60) == 40 &&
                 PerformanceCheck::nextChord(50, 60) == 60,
             "the chord grows by a third, to the top");
  }
};
static PerformanceCheckTest g_performanceCheck;

}  // namespace

namespace {

// The processor's speed reads the same order of figure twice in a row.
class ProcessorSpeedTest final : public mp::test::Test {
public:
  ProcessorSpeedTest() : Test("unit.engine.processor-speed", mp::test::Category::Functional) {}
  void run() override {
    const double a = mp::processorSpeed();
    const double b = mp::processorSpeed();
    MP_CHECK(a > 0.0 && b > 0.0, "a speed measured: " + std::to_string(a) + ", " + std::to_string(b));
    MP_CHECK(a < 4.0 * b && b < 4.0 * a, "two readings agree within a factor of four");
  }
};

ProcessorSpeedTest g_processorSpeed;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
