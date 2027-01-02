// The performance check (#1422) against a model computer: the chord grows
// until a block comes late, then everything is let go at once; a computer that
// plays every key gets the chord struck sooner and sooner; each option
// is measured turned the other way, twice, the options that helped together,
// and a chord that comes late held again with its stops drawn one at a time;
// and the player's settings and registration come back at the end, cancelled
// or not.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/PerformanceCheck.h"
#include "../src/mp_audio/SystemConditions.h"
#include <chrono>
#include <thread>

#include <algorithm>
#include <map>
#include <string>

namespace {

using mp::PerformanceCheck;
using mp::PerfSetup;

// A computer that keeps up with `capacity` voices; each key sounds 10.
struct ModelRig final : PerformanceCheck::Rig {
  PerfSetup player{true, false, true, false};
  PerfSetup now = player;
  bool saved = false, full = false, restored = false;
  int held = 0, maxHeld = 0, keys = 60, limit = 0;
  // Stops drawn one at a time (#1534): with `stops` set, each key sounds a
  // voice per stop drawn.
  int stops = 0, drawn = 0;
  int64_t late = 0;
  // A late block this tick, and the ticks after one that still held keys.
  bool lateNow = false;
  int heldAfterLate = 0;
  // The most ticks in a row that held keys through late blocks: the start
  // of a chord is not measured (Timing::graceMs), 10 ticks of 20 ms.
  int lateRun = 0, longestLateHeld = 0;

  // With `tailTicks` set, a key let go sounds on for that many ticks.
  int tailTicks = 0, power = 200, strikes = 0;
  std::vector<std::pair<int, int>> tails;  // the tick each ends at, its voices

  int capacity() const {
    int c = power;
    if (now.realtime) c += 60;            // helps
    if (now.quickSleep) c += 60;          // helps
    if (!now.everyProcessor) c -= fewer;  // hurts
    // What the computer does of its own during the nth run, from 1.
    if (const auto it = swing.find(applies); it != swing.end()) c += it->second;
    return c;
  }
  int fewer = 80, applies = 0;
  std::map<int, int> swing;
  int threadsNow() const override { return 15; }
  PerfSetup save() override {
    saved = true;
    return player;
  }
  void fullOrgan() override { full = true; }
  void apply(const PerfSetup& s) override {
    now = s;
    ++applies;
  }
  int keyCount() const override { return keys; }
  int stopCount() const override { return stops; }
  void drawStops(int n) override { drawn = n; }
  void hold(int k) override {
    if (tailTicks > 0 && k < held) tails.push_back({blocks + tailTicks, (held - k) * (stops > 0 ? drawn : 10)});
    if (k > held) ++strikes;
    held = k;
    if (k > maxHeld) maxHeld = k;
  }
  int64_t lateBlocks() const override { return late; }
  int voices() const override {
    int v = held * (stops > 0 ? drawn : 10);
    for (const auto& t : tails)
      if (t.first > blocks) v += t.second;
    return limit > 0 ? std::min(limit, v) : v;
  }
  int voiceLimit() const override { return limit; }
  void restore() override {
    restored = true;
    now = player;
    held = 0;
  }
  // One block: late past the capacity, or at block `spurious`, a moment of
  // the system's own whatever the chord.
  int blocks = 0, spurious = -1;
  void block() {
    lateNow = ++blocks == spurious || voices() > capacity();
    if (lateNow) ++late;
  }
};

void runToEnd(PerformanceCheck& c, ModelRig& rig, int64_t& t) {
  for (int i = 0; i < 100000 && c.running(); ++i) {
    t += 20;
    rig.block();
    c.tick(t);
    if (rig.lateNow && rig.held > 0) {
      ++rig.heldAfterLate;
      rig.longestLateHeld = std::max(rig.longestLateHeld, ++rig.lateRun);
    } else {
      rig.lateRun = 0;
    }
  }
}

class PerformanceCheckTest final : public mp::test::Test {
public:
  PerformanceCheckTest() : Test("unit.engine.performance-check", mp::test::Category::Functional) {}
  void run() override {
    using O = PerformanceCheck::Option;
    const std::vector<O> all{O::Realtime, O::EveryProcessor};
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
      MP_CHECK(runs.size() == 6, "your settings and two options, twice: " + std::to_string(runs.size()));
      MP_CHECK(runs[0].option == O::None && !runs[0].again && runs[0].late && runs[0].threadsUsed == 15,
               "your settings first, stopped by a late block");
      MP_CHECK(runs[0].voices <= 200 && runs[0].voices >= 150,
               "the voices held in time below the capacity of 200: " + std::to_string(runs[0].voices));
      MP_CHECK(runs[1].option == O::Realtime && runs[1].voices > runs[0].voices,
               "real-time threads hold more: " + std::to_string(runs[1].voices));
      MP_CHECK(runs[2].option == O::EveryProcessor && runs[2].voices < runs[0].voices,
               "a processor fewer holds fewer: " + std::to_string(runs[2].voices));
      for (size_t i = 0; i < 3; ++i)
        MP_CHECK(runs[i + 3].again && runs[i + 3].option == runs[i].option && runs[i + 3].setup == runs[i].setup &&
                     runs[i + 3].voices == runs[i].voices,
                 "the second round, run " + std::to_string(i) + ": as the first");
      MP_CHECK(c.best()->option == O::Realtime && c.best()->setup.realtime, "the best: real-time threads");
      MP_CHECK(rig.late > 0 && rig.longestLateHeld <= 10, "a late block lets every key go by the end of the chord's first 0.2 s");
    }
    {
      // A late block of the system's own in the first 0.2 s of the first,
      // one-key chord (#1505): not measured, and the run goes on to the
      // computer's capacity instead of ending at 0 voices.
      ModelRig rig;
      rig.spurious = 45;
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {});
      runToEnd(c, rig, t);
      MP_CHECK(c.done() && c.runs().size() == 1, "one run");
      if (c.runs().size() == 1)
        MP_CHECK(c.runs()[0].voices >= 150 && c.runs()[0].late,
                 "the late block at the chord's start passed over, the run ends at the capacity: " +
                     std::to_string(c.runs()[0].voices) + " voices");
      MP_CHECK(rig.longestLateHeld <= 10, "every key let go by the end of the chord's first 0.2 s");
    }
    {
      // A late block past the first 0.2 s counts, even one alone.
      ModelRig rig;
      rig.spurious = 75;
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {});
      runToEnd(c, rig, t);
      MP_CHECK(c.done() && c.runs().size() == 1 && c.runs()[0].late && c.runs()[0].voices == 0,
               "one late block in the measured part ends the run");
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
      MP_CHECK(rig.longestLateHeld <= 10, "a late block lets every key go by the end of the chord's first 0.2 s");
    }
    {
      // Nothing helps: the player's settings are the best.
      ModelRig rig;
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {O::EveryProcessor});
      runToEnd(c, rig, t);
      MP_CHECK(c.runs().size() == 4, "two setups, twice, and no combination");
      MP_CHECK(c.best() == &c.runs()[0], "your settings stay the best");
    }
    {
      // Two that helped, together: that setup twice too, and the best.
      ModelRig rig;
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {O::Realtime, O::QuickSleep});
      runToEnd(c, rig, t);
      const auto& runs = c.runs();
      MP_CHECK(runs.size() == 8 && runs[6].option == O::Best && !runs[6].again && runs[7].option == O::Best && runs[7].again,
               "three setups, then both together, each twice: " + std::to_string(runs.size()));
      MP_CHECK(c.best()->option == O::Best && c.best()->setup.realtime && c.best()->setup.quickSleep,
               "the best: both together");
      MP_CHECK(rig.now == rig.player, "the player's settings back");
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
      MP_CHECK(runs.size() == 4 && runs[1].option == O::QuickSleep && runs[1].setup.quickSleep,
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
      // Every key held in time, and the tails of a second make more voices
      // the sooner the chord is struck again: on to the first late block.
      ModelRig rig;
      rig.keys = 12;
      rig.tailTicks = 50;
      rig.power = 900;
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {});
      runToEnd(c, rig, t);
      MP_CHECK(c.runs().size() == 1 && c.runs()[0].late && !c.runs()[0].reachedTop && c.runs()[0].keys == 12,
               "past every key, on to a late block");
      MP_CHECK(c.runs()[0].voices > 600 && c.runs()[0].voices <= 900,
               "more voices than the 480 of its first pace: " + std::to_string(c.runs()[0].voices));
      // Its stops drawn one at a time at that pace come nearer still.
      ModelRig byStops;
      byStops.keys = 12;
      byStops.stops = 40;
      byStops.tailTicks = 50;
      byStops.power = 3600;
      PerformanceCheck d(byStops);
      t = 0;
      d.start(t, {});
      runToEnd(d, byStops, t);
      MP_CHECK(d.runs().size() == 1 && d.runs()[0].late && d.runs()[0].stops > 0 && d.runs()[0].stops < 40,
               "the last pace again, stop by stop: " + std::to_string(d.runs()[0].stops) + " stops");
      MP_CHECK(d.runs()[0].voices > 3400 && d.runs()[0].voices <= 3600,
               "nearly all the computer plays: " + std::to_string(d.runs()[0].voices) + " of 3600");
      // One that plays the soonest pace too: the top.
      ModelRig fast;
      fast.keys = 12;
      fast.tailTicks = 50;
      fast.power = 100000;
      PerformanceCheck e(fast);
      t = 0;
      e.start(t, {});
      runToEnd(e, fast, t);
      MP_CHECK(e.runs().size() == 1 && e.runs()[0].reachedTop && !e.runs()[0].late && e.runs()[0].voices > 1200,
               "every pace in time: the top, " + std::to_string(e.runs()[0].voices) + " voices");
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
      c.start(t, all);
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
      // Later runs start at half the first run's chord; one that cannot hold
      // even that starts over from one key, and still measures what it holds.
      ModelRig rig;
      rig.fewer = 160;  // 40 voices: below the 80 of the starting chord
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {O::EveryProcessor});
      runToEnd(c, rig, t);
      const auto& runs = c.runs();
      MP_CHECK(runs.size() >= 2 && runs[1].option == O::EveryProcessor, "your settings, then a processor fewer");
      if (runs.size() >= 2) {
        MP_CHECK(runs[0].keys >= 16, "the first run grows to the computer's chord: " + std::to_string(runs[0].keys));
        MP_CHECK(runs[1].voices > 0 && runs[1].voices <= 40,
                 "a slow run starts over from one key and measures what it holds: " + std::to_string(runs[1].voices));
      }
    }
    {
      // Two runs of the player's own settings far apart: a gain that only one
      // of them shows is the computer's own variation, and the player's own
      // stays, at the voices it played both times.
      ModelRig rig;
      rig.swing = {{3, 120}};  // the third run: your settings again
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {O::Realtime});
      runToEnd(c, rig, t);
      const auto& runs = c.runs();
      MP_CHECK(runs.size() == 4 && runs[2].option == O::None && runs[2].again, "yours, real-time, and both again");
      MP_CHECK(c.spreadPercent() > 30, "the two runs of yours far apart: " + std::to_string(c.spreadPercent()));
      MP_CHECK(c.own(false) == &runs[0] && c.own(true) == &runs[2], "and both are there for the report");
      MP_CHECK(runs[1].voices > runs[0].voices * 105 / 100, "real-time beats the first run by more than 5%");
      MP_CHECK(c.best() == &runs[0], "your settings stay");
    }
    {
      // An option that did well once and not again: chance, and not applied.
      ModelRig rig;
      rig.fewer = 0;           // a processor fewer changes nothing
      rig.swing = {{2, 120}};  // its first run
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {O::EveryProcessor});
      runToEnd(c, rig, t);
      const auto& runs = c.runs();
      MP_CHECK(runs.size() == 4 && runs[1].voices > runs[0].voices * 130 / 100 && runs[3].voices == runs[0].voices,
               "better by a third once, the same the second time");
      MP_CHECK(c.best()->option == O::None, "your settings stay");
    }
    {
      // A computer that slows down through the check: both rounds of an
      // option stand beside one of the player's, and the gain shows.
      ModelRig rig;
      rig.swing = {{3, -60}, {4, -60}};
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {O::Realtime});
      runToEnd(c, rig, t);
      MP_CHECK(c.runs().size() == 4 && c.best()->option == O::None,
               "a gain no larger than the slowing down is not taken");
      ModelRig less;
      less.stops = 10;
      less.swing = {{3, -20}, {4, -35}};
      PerformanceCheck d(less);
      t = 0;
      d.start(t, {O::Realtime});
      runToEnd(d, less, t);
      MP_CHECK(d.runs().size() == 4 && d.best() == &d.runs()[3] && d.runs()[3].voices < d.runs()[1].voices,
               "a larger one is, at the voices of its slower run: " + std::to_string(d.best()->voices));
    }
    {
      ModelRig rig;
      PerformanceCheck c(rig);
      int64_t t = 0;
      c.start(t, {O::Realtime});
      runToEnd(c, rig, t);
      MP_CHECK(c.spreadPercent() >= 0 && c.spreadPercent() <= 5, "a steady computer: " + std::to_string(c.spreadPercent()));
      MP_CHECK(c.best() != nullptr && c.best()->option == O::Realtime, "a steady computer: real-time the best");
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
