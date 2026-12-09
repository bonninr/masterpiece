// SPDX-License-Identifier: GPL-3.0-only
#include "PerformanceCheck.h"

#include <algorithm>
#include <chrono>

namespace mp {

std::string describeSetup(const PerfSetup& s) {
  std::string out;
  const auto add = [&out](const char* what, bool on) {
    if (!out.empty()) out += ", ";
    out += what;
    out += on ? " on" : " off";
  };
  add("faster engine", s.faster);
  add("real-time threads", s.realtime);
  add("every processor", s.everyProcessor);
  add("bypass all effects", s.bypassEffects);
  add("quick sleep", s.quickSleep);
  out += s.sharing == 1 ? ", fixed shares" : s.sharing == 2 ? ", chunks of 32" : ", chunks of 16";
  add("prefetch", s.prefetch > 0);
  out += s.realism == 1 ? ", sound realism Fastest" : s.realism == 2 ? ", sound realism Fast"
         : s.realism == 3 ? ", sound realism Balanced" : ", sound realism Most realistic";
  return out;
}

double processorSpeed() {
  using Clock = std::chrono::steady_clock;
  constexpr int kOps = 200000;
  double best = 0.0;
  for (int pass = 0; pass < 7; ++pass) {
    volatile double sink = 0.0;
    double x = 1.0001, acc = 0.0;
    const auto t0 = Clock::now();
    for (int i = 0; i < kOps; ++i) {
      acc = acc * x + 1e-9;  // a chain of dependent multiply-adds
      x = x * 0.9999999 + 1e-12;
    }
    sink = acc;
    (void)sink;
    const double us = std::chrono::duration<double, std::micro>(Clock::now() - t0).count();
    if (us > 0.0) best = std::max(best, kOps / us);
  }
  return best;
}

const char* PerformanceCheck::optionName(Option o) {
  switch (o) {
    case Option::None: return "Your settings";
    case Option::Faster: return "Faster engine";
    case Option::Realtime: return "Real-time render threads";
    case Option::EveryProcessor: return "Every logical processor";
    case Option::BypassEffects: return "Bypass all effects";
    case Option::QuickSleep: return "Quick sleep";
    case Option::FixedShares: return "Fixed shares";
    case Option::Chunks32: return "Chunks of 32";
    case Option::Prefetch: return "Prefetch";
    case Option::Fastest: return "Sound realism Fastest";
    case Option::Best: return "Best combination";
    case Option::Again: return "Your settings again";
    case Option::Held: return "Held chord";
  }
  return "";
}

namespace {

PerfSetup flipped(PerfSetup s, PerformanceCheck::Option o) {
  using O = PerformanceCheck::Option;
  if (o == O::Faster) s.faster = !s.faster;
  if (o == O::Realtime) s.realtime = !s.realtime;
  if (o == O::EveryProcessor) s.everyProcessor = !s.everyProcessor;
  if (o == O::BypassEffects) s.bypassEffects = !s.bypassEffects;
  if (o == O::QuickSleep) s.quickSleep = !s.quickSleep;
  if (o == O::FixedShares) s.sharing = s.sharing == 1 ? 0 : 1;
  if (o == O::Chunks32) s.sharing = s.sharing == 2 ? 0 : 2;
  if (o == O::Prefetch) s.prefetch = s.prefetch > 0 ? 0 : PerformanceCheck::kPrefetchVoices;
  // Fastest against the player's step; from Fastest, against Fast.
  if (o == O::Fastest) s.realism = s.realism == 1 ? 2 : 1;
  return s;
}

bool better(int voices, int than) {
  return static_cast<int64_t>(voices) * 100 > static_cast<int64_t>(than) * (100 + PerformanceCheck::kGainPercent);
}

}  // namespace

PerformanceCheck::~PerformanceCheck() { cancel(); }

int PerformanceCheck::nextChord(int keys, int top) { return std::min(top, keys + std::max(1, keys / 3)); }

int64_t PerformanceCheck::estimateLeftMs(const std::vector<int64_t>& finishedMs, int64_t currentMs, int runsAfter) {
  constexpr int64_t kFirstGuess = 25000, kLaterShare = 60;  // percent of the first run
  const int64_t first = finishedMs.empty() ? kFirstGuess : finishedMs.front();
  int64_t later = first * kLaterShare / 100;
  if (finishedMs.size() >= 2) {
    int64_t sum = 0;
    for (size_t i = 1; i < finishedMs.size(); ++i) sum += finishedMs[i];
    later = sum / static_cast<int64_t>(finishedMs.size() - 1);
  }
  const int64_t current = finishedMs.empty() ? first : later;
  // A run past its expected length has a second or so to go, not less.
  const int64_t thisRun = std::max<int64_t>(1000, current - currentMs);
  return thisRun + std::max(0, runsAfter) * later;
}

void PerformanceCheck::start(int64_t nowMs, const std::vector<Option>& available, int realism, bool held) {
  if (running()) return;
  runs_.clear();
  cancelled_ = false;
  bestPlanned_ = false;
  againPlanned_ = false;
  heldPlanned_ = !held;
  startKeys_ = 1;
  plan_.clear();
  plan_.push_back(Option::None);
  // A step chosen for the whole check: Fastest against it says nothing more.
  for (const Option o : available)
    if (o != Option::None && o != Option::Best && o != Option::Held && !(o == Option::Fastest && realism > 0))
      plan_.push_back(o);
  player_ = rig_.save();
  if (realism > 0) player_.realism = std::clamp(realism, 1, 4);
  combined_ = player_;
  rig_.fullOrgan();
  startedMs_ = nowMs;
  beginRun(nowMs);
}

void PerformanceCheck::beginRun(int64_t nowMs) {
  const Option o = plan_.front();
  plan_.erase(plan_.begin());
  run_ = Run{};
  run_.option = o;
  run_.setup = o == Option::Best ? combined_ : o == Option::Again || o == Option::Held ? player_ : flipped(player_, o);
  keys_ = 0;
  fromOne_ = false;
  byStops_ = false;
  stops_ = rig_.stopCount();
  rig_.hold(0);
  if (stops_ > 0) rig_.drawStops(stops_);
  rig_.apply(run_.setup);
  phase_ = Phase::Settle;
  phaseMs_ = nowMs;
}

bool PerformanceCheck::tick(int64_t nowMs) {
  if (!running()) return false;
  if (nowMs - startedMs_ > t_.maxMs) {
    cancelled_ = true;
    finish();
    return false;
  }
  if (phase_ == Phase::Settle) {
    // The tails of the run before die away first: a chord struck over them
    // would be measured with their voices.
    const int64_t waited = nowMs - phaseMs_;
    if (waited < t_.settleMs || (rig_.voices() > 0 && waited < 10 * static_cast<int64_t>(t_.settleMs)))
      return true;
    // Every key up and the tails gone: the processor's speed and heat now.
    run_.speed = rig_.speed();
    run_.heat = rig_.heat();
    phase_ = Phase::Level;
    phaseMs_ = nowMs;
    lateAt_ = rig_.lateBlocks();
    if (!byStops_) keys_ = std::min(fromOne_ ? 1 : startKeys_, rig_.keyCount());
    levelVoices_ = 0;
    if (keys_ == 0) {
      endRun(nowMs);
      return running();
    }
    rig_.hold(keys_);
    struck_ = true;
    strikeMs_ = nowMs;
    return true;
  }
  // A level: the chord held, let go, struck again.
  if (rig_.lateBlocks() > lateAt_) {
    // Late: everything up at once, before the next block is late too.
    rig_.hold(0);
    if (run_.keys == 0 && keys_ > 1 && !fromOne_) {
      // Late on the first chord, a large one: the run again from one key.
      fromOne_ = true;
      phase_ = Phase::Settle;
      phaseMs_ = nowMs;
      return true;
    }
    const int all = rig_.stopCount();
    if (!byStops_ && all > 1) {
      // The same chord again, its stops drawn one at a time from about
      // the voices of the chord before: run_.keys of keys_ chords' worth.
      byStops_ = true;
      stops_ = std::clamp(all * run_.keys / std::max(1, keys_), 1, all - 1);
      rig_.drawStops(stops_);
      phase_ = Phase::Settle;
      phaseMs_ = nowMs;
      return true;
    }
    if (byStops_) rig_.drawStops(all);
    run_.late = true;
    endRun(nowMs);
    return running();
  }
  levelVoices_ = std::max(levelVoices_, rig_.voices());
  if (run_.option == Option::Held) {
    // Held: the chord stays down from one size to the next.
  } else if (struck_ && nowMs - strikeMs_ >= t_.strikeMs) {
    rig_.hold(0);
    struck_ = false;
  } else if (!struck_) {
    rig_.hold(keys_);
    struck_ = true;
    strikeMs_ = nowMs;
  }
  if (nowMs - phaseMs_ >= t_.levelMs) {
    // The whole level in time.
    if (levelVoices_ >= run_.voices) {
      run_.voices = levelVoices_;
      run_.stops = byStops_ && stops_ < rig_.stopCount() ? stops_ : 0;
    }
    const int limit = rig_.voiceLimit();
    if (byStops_) {
      if (stops_ < rig_.stopCount() && (limit <= 0 || levelVoices_ < limit)) {
        rig_.drawStops(++stops_);
        phaseMs_ = nowMs;
        levelVoices_ = 0;
        return true;
      }
      // Every stop drawn and in time: the late block before came by chance,
      // and the chord grows again.
      byStops_ = false;
    }
    run_.keys = keys_;
    if (keys_ >= rig_.keyCount() || (limit > 0 && levelVoices_ >= limit)) {
      rig_.hold(0);
      run_.reachedTop = true;
      run_.atLimit = limit > 0 && levelVoices_ >= limit;
      endRun(nowMs);
      return running();
    }
    keys_ = nextChord(keys_, rig_.keyCount());
    phaseMs_ = nowMs;
    levelVoices_ = 0;
    rig_.hold(keys_);
    struck_ = true;
    strikeMs_ = nowMs;
  }
  return true;
}

void PerformanceCheck::endRun(int64_t nowMs) {
  runs_.push_back(run_);
  if (runs_.size() == 1) startKeys_ = std::max(1, run_.keys / 2);
  if (plan_.empty() && !bestPlanned_) {
    // The options that helped, together.
    bestPlanned_ = true;
    const int base = runs_.front().voices;
    int helped = 0;
    PerfSetup s = player_;
    // The two ways of sharing exclude each other: the one that helped more.
    const Run* sharing = nullptr;
    for (const auto& r : runs_)
      if ((r.option == Option::FixedShares || r.option == Option::Chunks32) && better(r.voices, base) &&
          (sharing == nullptr || r.voices > sharing->voices))
        sharing = &r;
    for (const auto& r : runs_) {
      // Bypassing the effects and the sound realism change the sound:
      // measured and reported, never applied.
      if (r.option == Option::None || r.option == Option::BypassEffects || r.option == Option::Fastest ||
          !better(r.voices, base))
        continue;
      if ((r.option == Option::FixedShares || r.option == Option::Chunks32) && &r != sharing) continue;
      s = flipped(s, r.option);
      ++helped;
    }
    combined_ = s;
    if (helped >= 2) plan_.push_back(Option::Best);
  }
  if (plan_.empty() && !againPlanned_ && runs_.size() > 1) {
    againPlanned_ = true;
    plan_.push_back(Option::Again);
  }
  if (plan_.empty() && !heldPlanned_) {
    heldPlanned_ = true;
    plan_.push_back(Option::Held);
  }
  if (plan_.empty()) {
    finish();
    return;
  }
  beginRun(nowMs);
}

void PerformanceCheck::finish() {
  rig_.hold(0);
  rig_.restore();
  phase_ = Phase::Done;
}

void PerformanceCheck::cancel() {
  if (!running()) return;
  cancelled_ = true;
  finish();
}

const PerformanceCheck::Run* PerformanceCheck::best() const {
  if (runs_.empty()) return nullptr;
  const Run* top = &runs_.front();
  for (const auto& r : runs_)
    if (r.option != Option::Again && r.option != Option::BypassEffects && r.option != Option::Fastest &&
        r.option != Option::Held && r.voices > top->voices)
      top = &r;
  // The player's own unless another did clearly better.
  if (top != &runs_.front() && !better(top->voices, runs_.front().voices)) return &runs_.front();
  return top;
}

const PerformanceCheck::Run* PerformanceCheck::heldRun() const {
  for (const auto& r : runs_)
    if (r.option == Option::Held) return &r;
  return nullptr;
}

bool PerformanceCheck::strikesLimit() const {
  const Run* held = heldRun();
  return held != nullptr && !runs_.empty() && runs_.front().late && held->voices * 5 >= runs_.front().voices * 6;
}

}  // namespace mp
