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
  if (s.threads > 0) out += ", render threads " + std::to_string(s.threads);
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

namespace {

using O = PerformanceCheck::Option;

// The options a check can try, and the one that joins those that helped.
constexpr O kTried[] = {O::Realtime, O::EveryProcessor, O::QuickSleep};

PerfSetup flipped(PerfSetup s, O o) {
  if (o == O::Realtime) s.realtime = !s.realtime;
  if (o == O::EveryProcessor) s.everyProcessor = !s.everyProcessor;
  if (o == O::QuickSleep) s.quickSleep = !s.quickSleep;
  return s;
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

void PerformanceCheck::start(int64_t nowMs, const std::vector<Option>& available) {
  if (running()) return;
  runs_.clear();
  cancelled_ = false;
  bestPlanned_ = false;
  startKeys_ = 1;
  plan_.clear();
  for (const bool again : {false, true}) {
    if (again && available.empty()) break;
    plan_.push_back({Option::None, again});
    for (const Option o : available) plan_.push_back({o, again});
  }
  player_ = rig_.save();
  combined_ = player_;
  rig_.fullOrgan();
  startedMs_ = nowMs;
  beginRun(nowMs);
}

void PerformanceCheck::beginRun(int64_t nowMs) {
  const Step step = plan_.front();
  plan_.erase(plan_.begin());
  const Option o = step.option;
  run_ = Run{};
  run_.option = o;
  run_.again = step.again;
  run_.setup = o == Option::Best ? combined_ : flipped(player_, o);
  keys_ = 0;
  heldMs_ = timelyMs_ = t_.strikeMs;
  timelyVoices_ = 0;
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
    run_.threadsUsed = rig_.threadsNow();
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
  // A level: the chord held, let go, struck again. Its first moments are
  // not measured (Timing::graceMs).
  if (nowMs - phaseMs_ < t_.graceMs) lateAt_ = rig_.lateBlocks();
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
      // the voices of the level before: run_.keys of keys_ chords' worth, or
      // with every key the tails of its pace.
      byStops_ = true;
      stops_ = std::clamp(all * run_.keys * heldMs_ / std::max(1, keys_ * timelyMs_), 1, all - 1);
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
  if (struck_ && nowMs - strikeMs_ >= heldMs_) {
    rig_.hold(0);
    struck_ = false;
  } else if (!struck_) {
    rig_.hold(keys_);
    struck_ = true;
    strikeMs_ = nowMs;
  }
  if (nowMs - phaseMs_ >= t_.graceMs + t_.levelMs) {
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
    const bool atLimit = limit > 0 && levelVoices_ >= limit, everyKey = keys_ >= rig_.keyCount();
    // Past every key, sooner strikes: a fast computer plays them all, and the
    // tails alone make more voices.
    const bool gained = heldMs_ == t_.strikeMs || levelVoices_ > timelyVoices_ + timelyVoices_ / 20;
    const bool sooner = heldMs_ > t_.soonestMs && gained;
    if (atLimit || (everyKey && !sooner)) {
      rig_.hold(0);
      run_.reachedTop = true;
      run_.atLimit = atLimit;
      endRun(nowMs);
      return running();
    }
    timelyMs_ = heldMs_;
    timelyVoices_ = levelVoices_;
    if (everyKey)
      heldMs_ = std::max(t_.soonestMs, heldMs_ * 3 / 4);
    else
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
    int helped = 0;
    for (const Option o : kTried) {
      if (!helps(o)) continue;
      combined_ = flipped(combined_, o);
      ++helped;
    }
    if (helped >= 2) plan_ = {{Option::Best, false}, {Option::Best, true}};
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

const PerformanceCheck::Run* PerformanceCheck::own(bool again) const {
  for (const auto& r : runs_)
    if (r.option == Option::None && r.again == again) return &r;
  return nullptr;
}

int PerformanceCheck::spreadPercent() const {
  const Run *a = own(false), *b = own(true);
  if (a == nullptr || b == nullptr) return -1;
  const int low = std::min(a->voices, b->voices), high = std::max(a->voices, b->voices);
  if (low <= 0) return high > 0 ? 100 : 0;
  return static_cast<int>((static_cast<int64_t>(high - low) * 100 + low / 2) / low);
}

const PerformanceCheck::Run* PerformanceCheck::lower(Option o) const {
  const Run* low = nullptr;
  for (const auto& r : runs_)
    if (r.option == o && (low == nullptr || r.voices < low->voices)) low = &r;
  return low;
}

bool PerformanceCheck::helps(Option o) const {
  const Run *tried = lower(o), *mine = lower(Option::None);
  if (tried == nullptr || mine == nullptr) return false;
  const Run* mineAgain = own(true);
  const int high = mineAgain != nullptr ? std::max(own(false)->voices, mineAgain->voices) : mine->voices;
  return tried->voices > high &&
         static_cast<int64_t>(tried->voices) * 100 > static_cast<int64_t>(mine->voices) * (100 + kGainPercent);
}

const PerformanceCheck::Run* PerformanceCheck::best() const {
  const Run* top = lower(Option::None);
  for (const Option o : {Option::Realtime, Option::EveryProcessor, Option::QuickSleep, Option::Best})
    if (helps(o) && lower(o)->voices > top->voices) top = lower(o);
  return top;
}

}  // namespace mp
