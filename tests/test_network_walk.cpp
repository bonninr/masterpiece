// A stress walk over an organ's whole control network: switches, stops,
// couplers, tremulants, analog controls, enclosures, crescendos, generals,
// divisionals, cancels and the logic between them. It prints every anomaly
// and never fails on one; it fails only when the set does not load.
//
//   MP_PROBE_ODF=/path/Organ.Organ_Hauptwerk_xml mp_tests --only probe.network
//
// "probe.network" runs this beside probe.network's own pass (both names start
// with it), each line of this one starts with "walk: ". The set loads
// graphics-only, no samples read, unless MP_WALK_AUDIO=1; everything is judged
// on the processor's switch state, the pipes keys ask for and the key and
// pallet switches held, and a loaded set adds the voices sounding and the
// output samples.
//
//   walk: ANOMALY <kind> <detail>   a fault
//   walk: NOTE <kind> <detail>      possibly intended
//   walk: part <X> <s> s, <n> checks, <n> anomalies
//   walk: summary <organ> anomalies <N> kinds <k=n,...>
//
// MP_WALK_PARTS (letters, default ABCDEF), MP_WALK_SEED (1), MP_WALK_EVENTS
// (20000), MP_WALK_SETTLE (50 blocks), MP_WALK_KEYSTEP (3, every n-th key in
// the coupler pass), MP_WALK_MAXLINES (100 lines per kind), MP_WALK_AUDIO.
// Parts: A lint, B every switch alone and the load state, C keys, stuck notes
// and couplers, D analog controls and crescendos, E generals, divisionals and
// combinations, F random stress and determinism. Combinations stay in a
// folder of the walk's own.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/DataFolder.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

using mp::Id;
using mp::test::Category;
using Clock = std::chrono::steady_clock;

constexpr int kBlock = 64;
constexpr double kRate = 48000.0;

int envInt(const char* n, int d) {
  const char* v = std::getenv(n);
  return v != nullptr && *v != 0 ? std::atoi(v) : d;
}

uint64_t mix(uint64_t h, uint64_t v) {
  h ^= v;
  return h * 1099511628211ull;
}

// A generator of the walk's own: the same seed gives the same walk on every
// platform.
struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed * 6364136223846793005ull + 1442695040888963407ull) {
    if (s == 0) s = 88172645463325252ull;
  }
  uint64_t next() {
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return s;
  }
  int below(int n) { return n <= 0 ? 0 : static_cast<int>(next() % static_cast<uint64_t>(n)); }
  bool coin() { return (next() & 1) != 0; }
};

// What the console shows: the engaged switches and stops, every control.
struct Snap {
  std::vector<Id> sw, st;
  std::vector<std::pair<Id, int>> ct;
  bool sameLogic(const Snap& o) const { return sw == o.sw && st == o.st; }
  bool operator==(const Snap& o) const { return sw == o.sw && st == o.st && ct == o.ct; }
  bool operator!=(const Snap& o) const { return !(*this == o); }
};

struct Held {
  int switches = 0;
  int voices = 0;
};

class Walk {
public:
  Walk(const std::string& definition, bool audio) : definition_(definition), audio_(audio) {
    maxLines_ = envInt("MP_WALK_MAXLINES", 100);
    settleMax_ = envInt("MP_WALK_SETTLE", 50);
    timedMax_ = envInt("MP_WALK_TIMED_SETTLE", 2000);
    timedQuiet_ = envInt("MP_WALK_TIMED_QUIET", 100);
    keyStep_ = std::max(1, envInt("MP_WALK_KEYSTEP", 3));
  }

  mp::MasterpieceProcessor proc;
  juce::AudioBuffer<float> buf{2, kBlock};

  // ---- load
  bool load() {
    proc.setRateAndBufferSizeDetails(kRate, kBlock);
    proc.prepareToPlay(kRate, kBlock);
    proc.licenceAsker = [](const std::string&, const std::string&) { return true; };
    const char* extras = std::getenv("MP_WALK_EXTRAS");
    const bool withExtras = extras == nullptr || std::string(extras) != "0";
    proc.setProgramCouplers(withExtras);
    proc.setBassCouplers(withExtras);
    proc.pipeAsked = [this](Id rankId, const mp::Pipe&, int) {
      const std::lock_guard<std::mutex> lock(askedMutex_);
      asked_.insert(rankId);
    };
    const auto res = proc.loadOrgan(juce::File(juce::String::fromUTF8(definition_.c_str())), 0, !audio_);
    if (!res.ok) {
      std::printf("walk: load failed %s: %s\n", definition_.c_str(), res.error.c_str());
      return false;
    }
    blocks(audio_ ? 1200 : 200);
    organ_ = m().organName.empty() ? juce::File(juce::String::fromUTF8(definition_.c_str())).getFileName().toStdString()
                                   : m().organName;
    prepare();
    return true;
  }

  const mp::OrganModel& m() const { return proc.organModel(); }
  const std::string& organ() const { return organ_; }

  // ---- reporting
  void anomaly(const std::string& kind, const std::string& detail) {
    if (raised_.insert(kind).second && firstKind_.empty()) {
      firstKind_ = kind;
      firstIndex_ = curEvent_;
    }
    if (quiet_) return;
    ++partAnomalies_;
    ++kinds_[kind];
    if (++printed_[kind] <= maxLines_) std::printf("walk: ANOMALY %s %s\n", kind.c_str(), detail.c_str());
    else if (printed_[kind] == maxLines_ + 1) std::printf("walk: ANOMALY %s (further lines left out)\n", kind.c_str());
  }
  void note(const std::string& kind, const std::string& detail) {
    if (quiet_) return;
    if (++notes_[kind] <= maxLines_) std::printf("walk: NOTE %s %s\n", kind.c_str(), detail.c_str());
  }
  void partStart(char part) {
    part_ = part;
    partBegan_ = Clock::now();
    partChecks_ = 0;
    partAnomalies_ = 0;
    overloadSeen_ = false;
    std::fflush(stdout);
  }
  void partEnd() {
    const double s = std::chrono::duration<double>(Clock::now() - partBegan_).count();
    std::printf("walk: part %c %.1f s, %d checks, %d anomalies\n", part_, s, partChecks_, partAnomalies_);
    std::fflush(stdout);
  }
  void summary() const {
    int total = 0;
    std::string list;
    for (const auto& [k, n] : kinds_) {
      total += n;
      list += (list.empty() ? "" : ",") + k + "=" + std::to_string(n);
    }
    std::printf("walk: summary %s anomalies %d kinds %s\n", organ_.c_str(), total, list.empty() ? "none" : list.c_str());
    if (worstEventMs_ > 0.0)
      std::printf("walk: worst event %.2f ms (%s), worst block %.2f ms, %llu events\n", worstEventMs_,
                  worstEvent_.c_str(), worstBlockMs_, static_cast<unsigned long long>(events_));
  }
  void check() { ++partChecks_; }

  // ---- names
  std::string swName(Id id) const {
    const auto it = m().switches.find(id);
    return std::to_string(id) + " '" + (it != m().switches.end() ? it->second.name : std::string("?")) + "'";
  }
  // Debug (MP_WALK_TIMEDDBG): timed controls away from 0 and relay or node switches on.
  std::string timedDbg() const {
    if (std::getenv("MP_WALK_TIMEDDBG") == nullptr) return "";
    std::string out = " [timed";
    for (Id id : timedCt_)
      if (proc.continuousControlValue(id) != 0) out += " " + ctName(id) + "=" + std::to_string(proc.continuousControlValue(id));
    out += "; on";
    for (const auto& [id, sw] : m().switches)
      if ((sw.name.find("Relay") != std::string::npos || sw.name.find("StopNode") != std::string::npos) && proc.switchEngaged(id))
        out += " " + swName(id);
    return out + "]";
  }
  std::string stName(Id id) const {
    const auto it = m().stops.find(id);
    return std::to_string(id) + " '" + (it != m().stops.end() ? it->second.name : std::string("?")) + "'";
  }
  std::string ctName(Id id) const {
    const auto it = m().continuousControls.find(id);
    return std::to_string(id) + " '" + (it != m().continuousControls.end() ? it->second.name : std::string("?")) + "'";
  }
  std::string divName(Id id) const {
    const auto it = m().divisions.find(id);
    return std::to_string(id) + " '" + (it != m().divisions.end() ? it->second.name : std::string("?")) + "'";
  }
  std::string elName(const mp::PlayerCombinations::Element& e) const {
    return (e.kind == mp::PlayerCombinations::ElementKind::Stop ? "stop " : "switch ") + std::to_string(e.id) + " '" +
           e.name + "'";
  }

  // ---- blocks
  void block(const juce::MidiBuffer& midi = {}) {
    buf.clear();
    juce::MidiBuffer copy(midi);
    const auto t0 = Clock::now();
    proc.processBlock(buf, copy);
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    worstBlockMs_ = std::max(worstBlockMs_, ms);
    ++blockCount_;
    bool bad = false, over = false;
    for (int ch = 0; ch < buf.getNumChannels(); ++ch) {
      const float* p = buf.getReadPointer(ch);
      for (int i = 0; i < buf.getNumSamples(); ++i) {
        const float x = p[i];
        if (!std::isfinite(x)) {
          bad = true;
          continue;
        }
        if (std::fabs(x) >= 16.0f) over = true;
        uint32_t bits;
        std::memcpy(&bits, &x, sizeof bits);
        checksum_ = mix(checksum_, bits);
      }
    }
    if (bad) {
      ++nanBlocks_;
      anomaly("nan", "block " + std::to_string(blockCount_) + " carries samples that are not finite");
    }
    if (over && !overloadSeen_) {
      overloadSeen_ = true;
      anomaly("overload", "block " + std::to_string(blockCount_) + " carries a sample of 16 or more");
    }
  }
  void blocks(int n) {
    for (int i = 0; i < n; ++i) block();
  }
  template <class F>
  void timed(const std::string& what, F&& f) {
    const auto t0 = Clock::now();
    f();
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    ++events_;
    if (ms > worstEventMs_) {
      worstEventMs_ = ms;
      worstEvent_ = what;
    }
    if (ms > 2.0) note("slow-event", what + " took " + std::to_string(ms) + " ms");
  }

  // ---- state
  Snap snapshot() const {
    Snap s;
    for (Id id : swIds_)
      if (proc.switchEngaged(id)) s.sw.push_back(id);
    for (Id id : stIds_)
      if (proc.stopEngaged(id)) s.st.push_back(id);
    s.ct.reserve(ctIds_.size());
    for (Id id : ctIds_) s.ct.emplace_back(id, proc.continuousControlValue(id));
    return s;
  }
  std::string diff(const Snap& a, const Snap& b) const {
    std::string out;
    int n = 0;
    const auto add = [&](const char* sign, const char* what, const std::string& name) {
      if (++n <= 12) out += std::string(out.empty() ? "" : "; ") + sign + what + " " + name;
    };
    const auto both = [&](const std::vector<Id>& x, const std::vector<Id>& y, const char* what, bool stop) {
      std::vector<Id> gone, came;
      std::set_difference(x.begin(), x.end(), y.begin(), y.end(), std::back_inserter(gone));
      std::set_difference(y.begin(), y.end(), x.begin(), x.end(), std::back_inserter(came));
      for (Id id : gone) add("-", what, stop ? stName(id) : swName(id));
      for (Id id : came) add("+", what, stop ? stName(id) : swName(id));
    };
    both(a.sw, b.sw, "switch", false);
    both(a.st, b.st, "stop", true);
    for (size_t i = 0; i < a.ct.size() && i < b.ct.size(); ++i)
      if (a.ct[i].second != b.ct[i].second)
        add("", "control", ctName(a.ct[i].first) + " " + std::to_string(a.ct[i].second) + "->" + std::to_string(b.ct[i].second));
    if (n > 12) out += "; ... " + std::to_string(n - 12) + " more";
    return out.empty() ? "no difference" : out;
  }

  // Blocks until the switches and stops stop changing and every timed control
  // has come to rest: Sherborne's stops engage once a delay control, ramping
  // for some hundred blocks, passes its stage. An oscillation names the ids
  // still moving.
  std::vector<double> timedValues() const {
    std::vector<double> v;
    v.reserve(timedCt_.size());
    for (Id id : timedCt_) v.push_back(static_cast<double>(proc.continuousControlValue(id)));
    return v;
  }
  int settle(const std::string& what) {
    check();
    Snap prev = snapshot(), lastChange = prev, beforeChange = prev;
    auto prevTimed = timedValues();
    int streak = 0, timedQuiet = 0;
    for (int i = 0; i < settleMax_ + timedMax_; ++i) {
      block();
      Snap cur = snapshot();
      auto curTimed = timedValues();
      // A timed control reads in whole steps: an inertia ramp leaving 127
      // reads 127 for its first blocks, so it counts as still only after a
      // quiet stretch (MP_WALK_TIMED_QUIET blocks, 100 by default, about 0.5 s).
      timedQuiet = curTimed == prevTimed ? timedQuiet + 1 : 0;
      const bool timedStill = timedCt_.empty() || timedQuiet >= timedQuiet_;
      prevTimed = std::move(curTimed);
      if (cur.sameLogic(prev)) {
        if (++streak >= 2 && (timedStill || streak >= timedMax_)) {
          checkLocked();
          return i + 1;
        }
      } else {
        streak = 0;
        beforeChange = prev;
        lastChange = cur;
      }
      prev = std::move(cur);
    }
    anomaly("oscillation", what + ": not settled in " + std::to_string(settleMax_ + timedMax_) + " blocks, still changing: " +
                               diff(beforeChange, lastChange));
    return settleMax_ + timedMax_;
  }
  // Controls with inertia (a shutter takes about 2 s) drift for longer.
  void settleControls() {
    const int limit = envInt("MP_WALK_CTLSETTLE", 3000);
    auto prev = snapshot();
    int streak = 0;
    for (int i = 0; i < limit && streak < 20; ++i) {
      block();
      auto cur = snapshot();
      streak = cur == prev ? streak + 1 : 0;
      prev = std::move(cur);
    }
    checkLocked();
  }
  // A demo's locked stop is never drawn by a crescendo, a piston or a wire
  // (#390).
  void checkLocked() {
    for (Id id : lockedStops_)
      if (proc.stopEngaged(id) && lockedReported_.insert(id).second)
        anomaly("demo-stop-drawn", "locked stop " + stName(id) + " is drawn");
  }
  void checkGroups(const std::string& what) {
    for (const auto& g : m().exclusiveGroups) {
      int on = 0;
      for (Id id : g) on += proc.switchEngaged(id) ? 1 : 0;
      check();
      if (on > 1) {
        std::string list;
        for (Id id : g)
          if (proc.switchEngaged(id)) list += (list.empty() ? "" : ", ") + swName(id);
        anomaly("exclusive-group", what + ": " + std::to_string(on) + " members on together: " + list);
      }
    }
  }
  void checkProtected(const std::string& what) {
    for (Id id : protectedSw_) {
      check();
      if (!proc.switchEngaged(id) && reportedProtected_.insert(id).second)
        anomaly("non-registration-off", what + " turned off " + swName(id));
    }
  }

  // ---- drawing
  void drawStop(Id id, bool on) {
    const Id knob = proc.stopKnobFor(id);
    if (knob != 0) proc.setSwitchEngaged(knob, on);
    else proc.setStopEngaged(id, on);
  }
  void setElement(const mp::PlayerCombinations::Element& e, bool on) {
    if (e.kind == mp::PlayerCombinations::ElementKind::Stop) drawStop(e.id, on);
    else proc.setSwitchEngaged(e.id, on);
  }
  bool elementOn(const mp::PlayerCombinations::Element& e) const {
    return e.kind == mp::PlayerCombinations::ElementKind::Stop ? proc.stopEngaged(e.id) : proc.switchEngaged(e.id);
  }
  bool eligible(const mp::PlayerCombinations::Element& e) const {
    return !(e.kind == mp::PlayerCombinations::ElementKind::Stop && proc.stopLocked(e.id));
  }
  void setCoupler(Id sw, bool on) {
    proc.setSwitchEngaged(proc.playerSwitchFor(sw), on);
    proc.setSwitchEngaged(sw, on);
  }
  // Every stop in, every coupler off, and the generals' cancel pressed.
  void retireAll() {
    proc.pressGeneralCancel();
    for (const auto& s : proc.stopList())
      if (proc.stopEngaged(s.stopId)) drawStop(s.stopId, false);
    for (Id sw : couplerSwitches_) setCoupler(sw, false);
    settle("retire all");
  }
  void drawTutti() {
    for (const auto& s : proc.stopList())
      if (!proc.stopLocked(s.stopId)) drawStop(s.stopId, true);
    for (Id sw : couplerSwitches_) setCoupler(sw, true);
    for (const auto& [id, t] : m().tremulants) {
      (void)id;
      if (t.controllingSwitchId != 0) setCoupler(t.controllingSwitchId, true);
    }
    settle("tutti");
  }

  // ---- keys
  std::pair<int, int> keyRange(Id kid) const {
    const auto it = m().keyboards.find(kid);
    if (it != m().keyboards.end() && it->second.numKeys > 0) return {it->second.firstMidiNote, it->second.numKeys};
    int lo = 128, hi = -1;
    for (const auto& ka : m().keyActions)
      if (static_cast<Id>(ka.sourceKeyboard) == kid && ka.numKeys > 0) {
        lo = std::min(lo, ka.firstSourceNote);
        hi = std::max(hi, ka.firstSourceNote + ka.numKeys - 1);
      }
    if (hi < lo) return {36, 61};
    return {lo, hi - lo + 1};
  }
  void mapKeyboards() {
    proc.clearChannelAssignments();
    for (size_t i = 0; i < kbs_.size(); ++i) proc.setKeyboardForChannel(static_cast<int>(i) + 1, kbs_[i]);
  }
  int channelOf(size_t k) const { return static_cast<int>(k) + 1; }
  Held held() const {
    Held h;
    for (Id id : keyPalletSw_)
      if (proc.switchEngaged(id)) ++h.switches;
    h.voices = proc.soundingTonePipes();
    return h;
  }
  std::set<Id> takeAsked() {
    const std::lock_guard<std::mutex> lock(askedMutex_);
    std::set<Id> out;
    out.swap(asked_);
    return out;
  }
  bool asksDivision(const std::set<Id>& ranks, Id division) const {
    for (Id r : ranks) {
      const auto it = divisionOfRank_.find(r);
      if (it != divisionOfRank_.end() && it->second == division) return true;
    }
    return false;
  }
  // Waits for every key and pallet to come back to the resting count.
  bool releaseWait(int limit = 400) {
    for (int i = 0; i < limit; ++i) {
      const Held h = held();
      if (h.switches <= base_.switches && h.voices <= base_.voices) return true;
      block();
    }
    const Held h = held();
    return h.switches <= base_.switches && h.voices <= base_.voices;
  }
  void reportStuck(const std::string& what) {
    std::string list;
    int n = 0;
    for (const auto& [sw, key] : m().keyboardKeys)
      if (proc.switchEngaged(sw) && ++n <= 10) {
        const auto kb = m().keyboards.find(key.keyboardId);
        list += (list.empty() ? "" : ", ") + (kb != m().keyboards.end() ? kb->second.name : std::string("?")) + " key " +
                std::to_string(key.midiNote) + " (switch " + std::to_string(sw) + ")";
      }
    const Held h = held();
    anomaly("stuck-notes", what + ": " + std::to_string(h.switches) + " key/pallet switches on (rest " +
                               std::to_string(base_.switches) + "), " + std::to_string(h.voices) + " tone pipes sounding" +
                               (list.empty() ? "" : "; keys: " + list));
  }
  void noteOnMsg(juce::MidiBuffer& mb, size_t kb, int note, int pos) {
    mb.addEvent(juce::MidiMessage::noteOn(channelOf(kb), note, 0.8f), pos % kBlock);
  }
  void noteOffMsg(juce::MidiBuffer& mb, size_t kb, int note, int pos) {
    mb.addEvent(juce::MidiMessage::noteOff(channelOf(kb), note), pos % kBlock);
  }
  // Presses the keys together, holds, reports the ranks asked, releases.
  std::set<Id> pressKeys(size_t kb, const std::vector<int>& notes, int hold, bool& released) {
    takeAsked();
    juce::MidiBuffer on;
    int i = 0;
    for (int n : notes) noteOnMsg(on, kb, n, i++);
    block(on);
    blocks(hold);
    std::set<Id> got = takeAsked();
    juce::MidiBuffer off;
    i = 0;
    for (int n : notes) noteOffMsg(off, kb, n, i++);
    block(off);
    released = releaseWait();
    check();
    return got;
  }

  // ---- parts
  void partA();
  void partB();
  void partC();
  void partD();
  void partE();
  // One event of the random walk, as data so a failing walk replays and
  // shrinks. Text form, one token each: K<kb>:<note> key on, k<kb>:<note> key
  // off, T<switch>, S<stop>, C<coupler>, P<piston>, G<n>, D<division>:<n>, X
  // (general cancel), Y<division>, V<control>:<value>, R<step>, B (one block).
  struct Ev {
    char t = 'B';
    int a = 0, b = 0;
    Id id = 0;
  };
  struct Outcome {
    Snap snap;
    uint64_t checksum = 0;
    double worstBlockMs = 0.0;
    uint64_t events = 0;
    std::set<std::string> kinds;
    std::string firstKind;
    int firstIndex = -1;
  };
  std::vector<Ev> generate(uint64_t seed, int count);
  Outcome run(uint64_t seed, const std::vector<Ev>& evs);
  static std::string toText(const std::vector<Ev>& evs);
  static std::vector<Ev> fromText(const std::string& text);
  void setQuiet(bool q) { quiet_ = q; }
  void absorb(const Walk& o) {
    for (const auto& [k, n] : o.kinds_) kinds_[k] += n;
    partAnomalies_ += o.partAnomalies_;
    partChecks_ += o.partChecks_;
  }

  // Same values for the second run of the determinism check.
  uint64_t checksum() const { return checksum_; }
  double worstBlockMs() const { return worstBlockMs_; }
  uint64_t eventCount() const { return events_; }
  void resetChecksum() { checksum_ = 14695981039346656037ull; }

private:
  void prepare() {
    for (const auto& [id, sw] : m().switches) {
      (void)sw;
      swIds_.push_back(id);
    }
    for (const auto& [id, st] : m().stops) {
      (void)st;
      stIds_.push_back(id);
    }
    for (const auto& [id, cc] : m().continuousControls) {
      (void)cc;
      ctIds_.push_back(id);
    }
    for (const auto& l : m().controlLinkages)
      if (l.timed() && std::find(timedCt_.begin(), timedCt_.end(), l.destControlId) == timedCt_.end())
        timedCt_.push_back(l.destControlId);
    for (const auto& [wid, wc] : m().wind) {
      (void)wid;
      if (wc.pressureOutputControlId != 0) windDriven_.insert(wc.pressureOutputControlId);
      if (wc.bellowsExtensionOutputControlId != 0) windDriven_.insert(wc.bellowsExtensionOutputControlId);
    }
    std::sort(swIds_.begin(), swIds_.end());
    std::sort(stIds_.begin(), stIds_.end());
    std::sort(ctIds_.begin(), ctIds_.end());
    for (const auto& [sid, st] : m().stops) {
      for (const auto& sr : st.ranks) divisionOfRank_.emplace(sr.rankId, st.divisionId);
      for (Id r : st.palletRanks) divisionOfRank_.emplace(r, st.divisionId);
      if (st.controllingSwitchId != 0) stopOfSwitch_.emplace(st.controllingSwitchId, sid);
      if (proc.stopLocked(sid)) lockedStops_.push_back(sid);
    }
    std::sort(lockedStops_.begin(), lockedStops_.end());
    for (const auto& ka : m().keyActions)
      if (ka.conditionSwitchId != 0 && ka.conditionWhenEngaged) couplerSwitches_.insert(ka.conditionSwitchId);
    for (const auto& [id, sw] : m().switches)
      if (sw.isCoupler) couplerSwitches_.insert(id);
    for (const auto& [sw, key] : m().keyboardKeys) {
      (void)key;
      keyPalletSw_.insert(sw);
    }
    for (const auto& [rid, rank] : m().ranks) {
      (void)rid;
      if (rank.isNoise || rank.noiseEffect) continue;
      for (const auto& p : rank.pipes)
        if (p.palletSwitchId != 0) keyPalletSw_.insert(p.palletSwitchId);
    }
    for (Id kid : proc.playableKeyboards())
      if (kbs_.size() < 16) kbs_.push_back(kid);
    if (proc.playableKeyboards().size() > 16)
      note("keyboards-over-16", std::to_string(proc.playableKeyboards().size()) + " playable keyboards, 16 channels: the rest are left out of the walk");
    // The blower and the like: on at load, nobody's to draw, not registration.
    std::set<Id> registrationIds;
    for (const auto& e : proc.playerCombinations().elements()) registrationIds.insert(e.id);
    for (const auto& [id, sw] : m().switches)
      if (proc.switchEngaged(id) && !sw.clickable && !sw.accessibleForInput && sw.dispInstanceId == 0 &&
          registrationIds.count(id) == 0 && stopOfSwitch_.count(id) == 0 && !sw.isCoupler && !sw.isTremulant) {
        protectedSw_.push_back(id);
        const std::string& n = sw.name;
        if (n.find("lower") != std::string::npos || n.find("otore") != std::string::npos ||
            n.find("Wind") != std::string::npos || n.find("wind") != std::string::npos || n.find("lo\xC3\xA4" "ser") != std::string::npos)
          blowers_.push_back(id);
      }
    std::sort(protectedSw_.begin(), protectedSw_.end());
    resetChecksum();
    base_ = held();
  }

  std::string definition_;
  bool audio_ = false;
  std::string organ_;
  int maxLines_ = 100, settleMax_ = 50, timedMax_ = 2000, timedQuiet_ = 100, keyStep_ = 3;
  // Controls a timed linkage drives: a stop action's delay, a shutter's inertia.
  std::vector<Id> timedCt_;
  std::set<Id> windDriven_;
  std::vector<Id> swIds_, stIds_, ctIds_, lockedStops_, protectedSw_, blowers_, kbs_;
  std::set<Id> keyPalletSw_, couplerSwitches_, lockedReported_, reportedProtected_;
  std::map<Id, Id> divisionOfRank_, stopOfSwitch_;
  std::mutex askedMutex_;
  std::set<Id> asked_;
  Held base_;
  char part_ = '?';
  Clock::time_point partBegan_;
  int partChecks_ = 0, partAnomalies_ = 0;
  bool overloadSeen_ = false;
  int nanBlocks_ = 0;
  uint64_t blockCount_ = 0, events_ = 0, checksum_ = 14695981039346656037ull;
  double worstBlockMs_ = 0.0, worstEventMs_ = 0.0;
  std::string worstEvent_;
  std::map<std::string, int> kinds_, printed_, notes_;
  bool quiet_ = false;
  std::set<std::string> raised_;
  std::string firstKind_;
  int firstIndex_ = -1, curEvent_ = -1;
  std::vector<Id> toggles_, pistons_, stops_, controls_, couplers_;
  bool listsBuilt_ = false;
  void buildLists();
  void checkLeak(const std::set<size_t>& kbsHeld);

  friend struct StressDriver;
};

// ======================================================================
// A: inventory and lint
// ======================================================================
void Walk::partA() {
  partStart('A');
  const auto& md = m();
  std::printf("walk: inventory %zu keyboards, %zu divisions, %zu stops, %zu ranks, %zu couplers, %zu tremulants, "
              "%zu switches, %zu controls, %zu enclosures, %zu ODF combinations, %d generals, %d divisionals, "
              "%zu crescendo rows\n",
              md.keyboards.size(), md.divisions.size(), md.stops.size(), md.ranks.size(), couplerSwitches_.size(),
              md.tremulants.size(), md.switches.size(), md.continuousControls.size(), md.enclosures.size(),
              md.combinations.size(), proc.playerCombinations().generalCount(), proc.playerCombinations().divisionalCount(),
              md.controlStageSwitches.size());
  const auto sw = [&](Id id, const std::string& by) {
    check();
    if (id != 0 && md.switches.count(id) == 0) anomaly("missing-switch", by + " names switch " + std::to_string(id));
  };
  const auto ctl = [&](Id id, const std::string& by) {
    check();
    if (id != 0 && md.continuousControls.count(id) == 0) anomaly("missing-control", by + " names control " + std::to_string(id));
  };
  const auto div = [&](Id id, const std::string& by) {
    check();
    if (id != 0 && md.divisions.count(id) == 0) anomaly("missing-division", by + " names division " + std::to_string(id));
  };
  const auto kb = [&](Id id, const std::string& by) {
    check();
    if (id != 0 && md.keyboards.count(id) == 0) anomaly("missing-keyboard", by + " names keyboard " + std::to_string(id));
  };
  const auto rank = [&](Id id, const std::string& by) {
    check();
    if (id != 0 && md.ranks.count(id) == 0) anomaly("missing-rank", by + " names rank " + std::to_string(id));
  };

  std::set<Id> switchEffect;  // a switch that something reads
  for (const auto& l : md.switchLinkages) {
    const std::string by = "wire " + std::to_string(l.sourceSwitchId) + "->" + std::to_string(l.destSwitchId);
    sw(l.sourceSwitchId, by);
    sw(l.destSwitchId, by);
    sw(l.conditionSwitchId, by);
    switchEffect.insert(l.sourceSwitchId);
    switchEffect.insert(l.destSwitchId);
    switchEffect.insert(l.conditionSwitchId);
  }
  // A coupler of an imported set is a stop whose switch gates key actions.
  for (const auto& ka : md.keyActions)
    if (ka.conditionSwitchId != 0) switchEffect.insert(ka.conditionSwitchId);
  for (const auto& [id, d] : md.divisions)
    for (const auto& ka : d.keyActions)
      if (ka.conditionSwitchId != 0) switchEffect.insert(ka.conditionSwitchId);
  // And a tremulant's stop, whose switch runs the tremulant.
  for (const auto& [id, tr] : md.tremulants)
    if (tr.controllingSwitchId != 0) switchEffect.insert(tr.controllingSwitchId);
  for (const auto& [id, st] : md.stops) {
    const std::string by = "stop " + stName(id);
    div(st.divisionId, by);
    sw(st.controllingSwitchId, by);
    for (const auto& r : st.ranks) {
      rank(r.rankId, by);
      rank(r.alternateRankId, by);
      sw(r.alternateSwitchId, by);
      if (r.alternateSwitchId != 0) switchEffect.insert(r.alternateSwitchId);
    }
    for (Id r : st.palletRanks) rank(r, by);
    check();
    if (st.ranks.empty() && st.palletRanks.empty() && !proc.stopLocked(id) &&
        (st.controllingSwitchId == 0 || switchEffect.count(st.controllingSwitchId) == 0))
      anomaly("stop-without-effect", by + " has no ranks and its switch drives nothing");
  }
  for (const auto& [id, d] : md.divisions) {
    for (Id k : d.keyboardIds) kb(k, "division " + divName(id));
    for (const auto& ka : d.keyActions) {
      (void)ka;
    }
  }
  std::set<Id> reached;
  for (const auto& [id, d] : md.divisions)
    for (Id k : d.keyboardIds) reached.insert(k);
  const auto action = [&](const mp::KeyAction& ka, const std::string& where) {
    const std::string by = "key action " + std::to_string(ka.id) + " " + where;
    kb(static_cast<Id>(ka.sourceKeyboard), by);
    div(static_cast<Id>(ka.sourceDivision), by);
    div(static_cast<Id>(ka.destDivision), by);
    sw(ka.conditionSwitchId, by);
    if (ka.destIsKeyboard) kb(static_cast<Id>(ka.destKeyboard), by);
    if (ka.conditionSwitchId != 0) switchEffect.insert(ka.conditionSwitchId);
    check();
    if (ka.destIsKeyboard && ka.sourceKeyboard != 0 && ka.sourceKeyboard == ka.destKeyboard)
      anomaly("self-coupler", by + " couples keyboard " + std::to_string(ka.sourceKeyboard) + " to itself");
    if (!ka.destIsKeyboard && ka.sourceDivision != 0 && ka.sourceDivision == ka.destDivision)
      anomaly("self-coupler", by + " couples division " + divName(static_cast<Id>(ka.sourceDivision)) + " to itself");
    if (ka.sourceKeyboard != 0 && (ka.destDivision != 0 || ka.destKeyboard != 0)) reached.insert(static_cast<Id>(ka.sourceKeyboard));
  };
  for (const auto& ka : md.keyActions) action(ka, "(organ)");
  for (const auto& [id, d] : md.divisions)
    for (const auto& ka : d.keyActions) action(ka, "(division " + std::to_string(id) + ")");
  for (const auto& [id, k] : md.keyboards) {
    check();
    if (k.primaryDivisionHint != 0) {
      div(k.primaryDivisionHint, "keyboard " + std::to_string(id));
      reached.insert(id);
    }
    if (reached.count(id) == 0 && k.accessibleForInput)
      anomaly("keyboard-unreached", "keyboard " + std::to_string(id) + " '" + k.name + "' reaches no division");
  }
  for (const auto& [id, c] : md.combinations) {
    const std::string by = "combination " + std::to_string(id) + " '" + c.name + "'";
    sw(c.activatingSwitchId, by);
    for (const auto& e : c.elements) {
      sw(e.controlledSwitchId, by);
      sw(e.capturedSwitchId, by);
      sw(e.memorySwitchId, by);
      check();
      if (e.controlledSwitchId == 0 && e.capturedSwitchId == 0)
        anomaly("combination-element-empty", by + " has an element pointing at nothing");
    }
  }
  std::set<Id> read;  // a control that something reads
  for (const auto& [id, box] : md.enclosures) {
    ctl(box.continuousControlId, "enclosure " + std::to_string(id));
    read.insert(box.continuousControlId);
  }
  for (const auto& l : md.controlLinkages) {
    const std::string by = "control linkage " + std::to_string(l.linkageId);
    ctl(l.sourceControlId, by);
    ctl(l.destControlId, by);
    sw(l.conditionSwitchId, by);
    read.insert(l.sourceControlId);
  }
  for (const auto& l : md.controlDoubleLinkages) {
    ctl(l.destControlId, "double linkage");
    ctl(l.firstControlId, "double linkage");
    ctl(l.secondControlId, "double linkage");
    read.insert(l.firstControlId);
    read.insert(l.secondControlId);
  }
  for (const auto& r : md.controlStageSwitches) {
    ctl(r.controlId, "stage row");
    sw(r.controlledSwitchId, "stage row of control " + std::to_string(r.controlId));
    read.insert(r.controlId);
  }
  for (const auto& [id, t] : md.tremulants) {
    sw(t.controllingSwitchId, "tremulant " + std::to_string(id));
    check();
    bool reachesRanks = t.controllingSwitchId != 0 && switchEffect.count(t.controllingSwitchId) != 0;
    for (const auto& [pid, mod] : md.tremulantPipes) {
      (void)pid;
      if (mod.tremulantId == id) {
        reachesRanks = true;
        break;
      }
    }
    if (!reachesRanks) note("tremulant-unreached", "tremulant " + std::to_string(id) + " '" + t.name + "' reaches no pipe or wire");
  }
  for (const auto& [id, cc] : md.continuousControls) {
    check();
    if (read.count(id) == 0 && cc.imageSetInstanceId == 0 && id != proc.playerCrescendoControl())
      anomaly("control-unread", "control " + ctName(id) + " is read by nothing");
  }
  for (const auto& [pid, enc] : md.pipeEnclosure) {
    (void)pid;
    check();
    if (md.enclosures.count(enc) == 0) {
      anomaly("missing-enclosure", "a pipe names enclosure " + std::to_string(enc));
      break;
    }
  }
  partEnd();
}

// ======================================================================
// B: the load state, every switch alone, tremulant selectors
// ======================================================================
void Walk::partB() {
  partStart('B');
  // What is on at load can be turned off (#1573) and stays off.
  {
    std::vector<Id> onSw, onSt;
    for (Id id : swIds_) {
      const auto& sw = m().switches.at(id);
      if (proc.switchEngaged(id) && (sw.clickable || sw.accessibleForInput) && sw.latching && proc.playerSwitchFor(id) == id)
        onSw.push_back(id);
    }
    for (Id id : stIds_)
      if (proc.stopEngaged(id) && !proc.stopLocked(id)) onSt.push_back(id);
    for (Id id : onSw) {
      proc.setSwitchEngaged(id, false);
      settle("turning off " + swName(id));
      check();
      if (proc.switchEngaged(id)) anomaly("cannot-turn-off", "switch " + swName(id) + " engaged at load stays on when turned off");
      blocks(20);
      if (proc.switchEngaged(id)) anomaly("jump-back", "switch " + swName(id) + " comes back on 20 blocks after being turned off");
      proc.setSwitchEngaged(id, true);
      settle("turning on " + swName(id));
    }
    for (Id id : onSt) {
      drawStop(id, false);
      settle("retiring " + stName(id));
      check();
      if (proc.stopEngaged(id)) anomaly("cannot-turn-off", "stop " + stName(id) + " engaged at load stays on when retired");
      else {
        blocks(20);
        if (proc.stopEngaged(id)) anomaly("jump-back", "stop " + stName(id) + " comes back after being retired");
      }
      drawStop(id, true);
      settle("drawing " + stName(id));
    }
  }
  proc.pressGeneralCancel();
  settle("B base");
  checkGroups("after the cancel");
  std::vector<Id> latching, momentary;
  for (Id id : swIds_) {
    const auto& sw = m().switches.at(id);
    if (!(sw.clickable || sw.accessibleForInput) || proc.playerSwitchFor(id) != id) continue;
    (sw.latching ? latching : momentary).push_back(id);
  }
  for (Id id : latching) {
    const Snap base = snapshot();
    const bool was = proc.switchEngaged(id);
    const bool target = !was;
    timed("switch " + swName(id), [&] { proc.setSwitchEngaged(id, target); });
    check();
    if (proc.switchEngaged(id) != target) {
      anomaly("jump-back", "switch " + swName(id) + " set " + (target ? "on" : "off") + " reads " + (was ? "on" : "off") +
                               " at once");
    }
    settle("switch " + swName(id) + " moved");
    const Snap moved = snapshot();
    if (proc.switchEngaged(id) != target)
      anomaly("jump-back", "switch " + swName(id) + " set " + (target ? "on" : "off") + " reads " + (target ? "off" : "on") +
                               " after settling");
    blocks(30);
    if (snapshot().sameLogic(moved) == false)
      anomaly("jump-back", "switch " + swName(id) + " changes the registration again 30 blocks after being set");
    checkGroups("switch " + swName(id) + " moved");
    Snap withoutSelf = moved;
    withoutSelf.sw.erase(std::remove(withoutSelf.sw.begin(), withoutSelf.sw.end(), id), withoutSelf.sw.end());
    Snap baseWithout = base;
    baseWithout.sw.erase(std::remove(baseWithout.sw.begin(), baseWithout.sw.end(), id), baseWithout.sw.end());
    if (!withoutSelf.sameLogic(baseWithout))
      note("closure", "switch " + swName(id) + " " + (target ? "on" : "off") + " changes " + diff(baseWithout, withoutSelf));
    timed("switch back " + swName(id), [&] { proc.setSwitchEngaged(id, was); });
    settle("switch " + swName(id) + " moved back");
    settleControls();
    const Snap after = snapshot();
    check();
    if (after != base) anomaly("not-restored", "switch " + swName(id) + " moved and moved back: " + diff(base, after));
  }
  for (Id id : momentary) {
    timed("piston " + swName(id), [&] {
      proc.setSwitchEngaged(id, true);
      proc.setSwitchEngaged(id, false);
    });
    settle("piston " + swName(id));
    checkGroups("piston " + swName(id));
    proc.pressGeneralCancel();
    settle("after piston " + swName(id));
  }
  // A tremulant's switch on means the tremulant on (#831).
  for (const auto& [tid, t] : m().tremulants) {
    if (t.controllingSwitchId == 0) continue;
    const Id knob = proc.playerSwitchFor(t.controllingSwitchId);
    proc.setSwitchEngaged(knob, true);
    settle("tremulant " + std::to_string(tid) + " on");
    check();
    if (!proc.switchEngaged(t.controllingSwitchId))
      anomaly("tremulant-inverted", "tremulant " + std::to_string(tid) + " '" + t.name + "': its knob " + swName(knob) +
                                        " on leaves its switch " + swName(t.controllingSwitchId) + " off");
    proc.setSwitchEngaged(knob, false);
    settle("tremulant " + std::to_string(tid) + " off");
    if (proc.switchEngaged(t.controllingSwitchId))
      anomaly("tremulant-inverted", "tremulant " + std::to_string(tid) + " '" + t.name + "': its knob " + swName(knob) +
                                        " off leaves its switch " + swName(t.controllingSwitchId) + " on");
  }
  partEnd();
}

// ======================================================================
// C: keys, stuck notes, couplers
// ======================================================================
void Walk::partC() {
  partStart('C');
  if (kbs_.empty()) {
    note("no-keyboards", "no playable keyboard: part C skipped");
    partEnd();
    return;
  }
  mapKeyboards();
  retireAll();
  base_ = held();
  // 1) Tutti: every key of every keyboard, held 20 blocks, released.
  drawTutti();
  {
    juce::MidiBuffer on, off;
    int pos = 0;
    int keys = 0;
    for (size_t k = 0; k < kbs_.size(); ++k) {
      const auto [first, count] = keyRange(kbs_[k]);
      for (int n = first; n < first + count && n < 128; ++n) {
        noteOnMsg(on, k, n, pos);
        noteOffMsg(off, k, n, pos++);
        ++keys;
      }
    }
    block(on);
    blocks(20);
    const Held h = held();
    block(off);
    check();
    if (!releaseWait()) reportStuck("tutti, " + std::to_string(keys) + " keys of " + std::to_string(kbs_.size()) +
                                    " keyboards, " + std::to_string(h.switches) + " switches on while held");
  }
  // 2) Each coupler alone with a stop drawn at its far end.
  std::set<Id> done;
  std::map<Id, std::pair<int, int>> perKeyboard;  // source keyboard -> couplers tried, silent
  std::vector<mp::KeyAction> working;
  for (const auto& ka : m().keyActions) {
    if (ka.conditionSwitchId == 0 || ka.destIsKeyboard || ka.destDivision == 0 || !ka.conditionWhenEngaged) continue;
    if (ka.sourceDivision == ka.destDivision) continue;
    const auto src = std::find(kbs_.begin(), kbs_.end(), static_cast<Id>(ka.sourceKeyboard));
    if (src == kbs_.end() || !done.insert(ka.conditionSwitchId).second) continue;
    const size_t k = static_cast<size_t>(src - kbs_.begin());
    Id destStop = 0, srcStop = 0;
    for (const auto& s : proc.stopList()) {
      if (!s.playable || s.control || proc.stopLocked(s.stopId)) continue;
      if (destStop == 0 && s.divisionId == static_cast<Id>(ka.destDivision)) destStop = s.stopId;
      if (srcStop == 0 && s.divisionId == static_cast<Id>(ka.sourceDivision)) srcStop = s.stopId;
    }
    if (destStop == 0) continue;
    retireAll();
    drawStop(destStop, true);
    if (srcStop != 0) drawStop(srcStop, true);
    settle("coupler setup " + swName(ka.conditionSwitchId));
    const auto swit = m().switches.find(ka.conditionSwitchId);
    const bool chordOnly = swit != m().switches.end() && swit->second.bassOrMelody;
    const auto [first, count] = keyRange(kbs_[k]);
    std::vector<int> notes;
    for (int n = first; n < first + count && n < 128; n += keyStep_)
      if (ka.carries(n)) notes.push_back(n);
    if (notes.empty()) continue;
    const std::string what = "coupler " + swName(ka.conditionSwitchId) + " keyboard " + std::to_string(ka.sourceKeyboard) +
                             " to division " + divName(static_cast<Id>(ka.destDivision));
    bool released = true;
    // Off: the destination stays quiet (#1386).
    for (int n : {notes.front(), notes[notes.size() / 2], notes.back()}) {
      const auto got = pressKeys(k, chordOnly ? std::vector<int>{notes.front(), notes[notes.size() / 2], notes.back()}
                                              : std::vector<int>{n}, 8, released);
      if (!released) reportStuck(what + " off, key " + std::to_string(n));
      if (asksDivision(got, static_cast<Id>(ka.destDivision))) {
        anomaly("coupler-always-on", what + " is off and key " + std::to_string(n) + " sounds the destination");
        break;
      }
    }
    setCoupler(ka.conditionSwitchId, true);
    settle(what + " on");
    int silent = 0, keysTried = 0;
    int firstSilent = -1;
    if (chordOnly) {
      const std::vector<int> chord{notes.front(), notes[notes.size() / 2], notes.back()};
      const auto got = pressKeys(k, chord, 12, released);
      ++keysTried;
      if (!released) reportStuck(what + " on, chord");
      if (!asksDivision(got, static_cast<Id>(ka.destDivision))) {
        ++silent;
        firstSilent = chord.front();
      }
    } else {
      for (int n : notes) {
        const auto got = pressKeys(k, {n}, 6, released);
        ++keysTried;
        if (!released) reportStuck(what + " on, key " + std::to_string(n));
        if (!asksDivision(got, static_cast<Id>(ka.destDivision))) {
          ++silent;
          if (firstSilent < 0) firstSilent = n;
        }
      }
    }
    auto& pk = perKeyboard[static_cast<Id>(ka.sourceKeyboard)];
    ++pk.first;
    if (silent == keysTried) ++pk.second;
    if (silent > 0) anomaly("coupler-silent", what + ": " + std::to_string(silent) + " of " + std::to_string(keysTried) +
                                                  " keys sound nothing of the destination, first key " +
                                                  std::to_string(firstSilent));
    else working.push_back(ka);
    setCoupler(ka.conditionSwitchId, false);
    settle(what + " off again");
  }
  for (const auto& [kid, pk] : perKeyboard)
    if (pk.first > 0 && pk.second == pk.first)
      anomaly("coupler-none-working", "keyboard " + std::to_string(kid) + ": none of its " + std::to_string(pk.first) +
                                          " couplers sounds its destination (#1272)");
  // A coupler a general turned off stops coupling, held keys or not (#589).
  for (size_t i = 0; i < working.size() && i < 3; ++i) {
    const auto& ka = working[i];
    const auto src = std::find(kbs_.begin(), kbs_.end(), static_cast<Id>(ka.sourceKeyboard));
    const size_t k = static_cast<size_t>(src - kbs_.begin());
    Id destStop = 0;
    for (const auto& s : proc.stopList())
      if (s.playable && !s.control && !proc.stopLocked(s.stopId) && s.divisionId == static_cast<Id>(ka.destDivision)) {
        destStop = s.stopId;
        break;
      }
    if (destStop == 0) continue;
    retireAll();
    drawStop(destStop, true);
    setCoupler(ka.conditionSwitchId, true);
    settle("cancel test setup");
    const int note = ka.numKeys > 0 ? ka.firstSourceNote + ka.numKeys / 2 : keyRange(kbs_[k]).first;
    takeAsked();
    juce::MidiBuffer on;
    noteOnMsg(on, k, note, 0);
    block(on);
    blocks(8);
    proc.pressGeneralCancel();
    settle("general cancel with keys held");
    juce::MidiBuffer off;
    noteOffMsg(off, k, note, 0);
    block(off);
    if (!releaseWait()) reportStuck("coupler " + swName(ka.conditionSwitchId) + ", general cancel while held");
    // The cancel leaves the stop drawn only where its element says so; the
    // coupler it turns off must stop coupling.
    bool released = true;
    bool couplerOff = !proc.switchEngaged(ka.conditionSwitchId);
    if (couplerOff && proc.stopEngaged(destStop)) {
      const auto got = pressKeys(k, {note}, 8, released);
      if (asksDivision(got, static_cast<Id>(ka.destDivision)))
        anomaly("coupler-after-cancel", "coupler " + swName(ka.conditionSwitchId) + " is off after a general cancel and key " +
                                            std::to_string(note) + " still sounds division " + divName(static_cast<Id>(ka.destDivision)));
    }
  }
  // A unison off silences its division's own keys (#801, #345).
  for (const auto& e : proc.playerCombinations().elements()) {
    if (!e.unisonOff || e.kind != mp::PlayerCombinations::ElementKind::Switch || e.divisionId == 0) continue;
    size_t k = kbs_.size();
    const auto d = m().divisions.find(e.divisionId);
    if (d != m().divisions.end())
      for (Id kid : d->second.keyboardIds) {
        const auto f = std::find(kbs_.begin(), kbs_.end(), kid);
        if (f != kbs_.end()) {
          k = static_cast<size_t>(f - kbs_.begin());
          break;
        }
      }
    if (k == kbs_.size()) continue;
    Id stop = 0;
    for (const auto& s : proc.stopList())
      if (s.playable && !s.control && !proc.stopLocked(s.stopId) && s.divisionId == e.divisionId) {
        stop = s.stopId;
        break;
      }
    if (stop == 0) continue;
    retireAll();
    drawStop(stop, true);
    proc.setSwitchEngaged(e.id, true);
    settle("unison off " + elName(e));
    const auto [first, count] = keyRange(kbs_[k]);
    bool released = true;
    const auto got = pressKeys(k, {first + count / 2}, 8, released);
    if (!released) reportStuck("unison off " + elName(e));
    if (asksDivision(got, e.divisionId))
      anomaly("unison-off-sounding", elName(e) + " drawn and the keys of division " + divName(e.divisionId) + " still sound it");
  }
  // 3) Stops and couplers toggled while keys are held.
  {
    retireAll();
    drawTutti();
    juce::MidiBuffer on, off;
    int pos = 0;
    for (size_t k = 0; k < kbs_.size(); ++k) {
      const auto [first, count] = keyRange(kbs_[k]);
      for (int n = first; n < first + count && n < 128; n += 7) {
        noteOnMsg(on, k, n, pos);
        noteOffMsg(off, k, n, pos++);
      }
    }
    block(on);
    blocks(10);
    for (int round = 0; round < 2; ++round) {
      for (const auto& s : proc.stopList()) {
        drawStop(s.stopId, !proc.stopEngaged(s.stopId));
        if ((s.stopId & 7) == 0) block();
      }
      for (Id sw : couplerSwitches_) {
        setCoupler(sw, !proc.switchEngaged(proc.playerSwitchFor(sw)));
        block();
      }
      proc.pressGeneralCancel();
      block();
      proc.pressGeneral(1);
      blocks(3);
    }
    block(off);
    check();
    if (!releaseWait(600)) reportStuck("stops and couplers toggled while keys were held");
    settle("after toggling");
  }
  // 4) A held chord keeps sounding (#1461, #189): 10 s.
  {
    retireAll();
    drawTutti();
    // The blower's ramp and the stop actions' delays come to rest first:
    // Pinerolo's chord was struck with its blower still starting, sounded
    // nothing, and lost switches as the relays settled.
    settle("held chord setup");
    const auto [first, count] = keyRange(kbs_[0]);
    juce::MidiBuffer on, off;
    const int notes[5] = {first + count / 2, first + count / 2 + 4, first + count / 2 + 7, first + count / 2 + 12,
                          first + count / 2 - 12};
    int chord = 0;
    for (int n : notes)
      if (n >= 0 && n < 128) {
        noteOnMsg(on, 0, n, chord);
        noteOffMsg(off, 0, n, chord);
        ++chord;
      }
    block(on);
    blocks(20);
    const Held start = held();
    const int blocksTenSeconds = static_cast<int>(10.0 * kRate / kBlock);
    bool reported = false;
    for (int i = 0; i < blocksTenSeconds && !reported; i += 250) {
      blocks(250);
      const Held h = held();
      check();
      if (h.switches < start.switches || (start.voices > 0 && h.voices == 0)) {
        anomaly("held-note-dropped", "chord of " + std::to_string(chord) + " keys held: " + std::to_string(start.switches) + " switches, " +
                                         std::to_string(start.voices) + " pipes at 20 blocks, " + std::to_string(h.switches) + ", " +
                                         std::to_string(h.voices) + " after " + std::to_string(i + 250) + " blocks");
        reported = true;
      }
    }
    block(off);
    if (!releaseWait()) reportStuck("chord held 10 s");
  }
  // Blower off: no pipe speaks (#1028).
  if (blowers_.empty()) note("no-blower", "no blower switch found: blower check skipped");
  else {
    retireAll();
    drawTutti();
    for (Id b : blowers_) proc.setSwitchEngaged(b, false);
    blocks(1200);
    bool released = true;
    const auto [first, count] = keyRange(kbs_[0]);
    takeAsked();
    juce::MidiBuffer on, off;
    noteOnMsg(on, 0, first + count / 2, 0);
    noteOffMsg(off, 0, first + count / 2, 0);
    block(on);
    blocks(30);
    const Held h = held();
    const auto got = takeAsked();
    block(off);
    released = releaseWait(600);
    if (h.voices > 0) anomaly("blower-off-speaks", std::to_string(h.voices) + " tone pipes sound with every blower off");
    else if (!got.empty()) note("blower-off-asked", std::to_string(got.size()) + " ranks asked with every blower off (no voices sounding)");
    if (!released) reportStuck("key pressed with the blower off");
    for (Id b : blowers_) proc.setSwitchEngaged(b, true);
    blocks(1200);
  }
  retireAll();
  partEnd();
}

// ======================================================================
// D: analog controls and crescendos
// ======================================================================
void Walk::partD() {
  partStart('D');
  mapKeyboards();
  retireAll();
  base_ = held();
  {
    juce::MidiBuffer on;
    int pos = 0;
    for (size_t k = 0; k < kbs_.size(); ++k) {
      const auto [first, count] = keyRange(kbs_[k]);
      for (int d : {0, 4, 7}) noteOnMsg(on, k, std::min(127, first + count / 2 + d), pos++);
    }
    block(on);
  }
  std::vector<Id> handCouplers;
  for (Id sw : couplerSwitches_)
    if (handCouplers.size() < 3) handCouplers.push_back(sw);
  std::map<Id, Id> stopOfCtl;
  const auto drawHand = [&](std::vector<Id>& stops) {
    stops.clear();
    int i = 0;
    for (const auto& s : proc.stopList())
      if (s.playable && !s.control && !proc.stopLocked(s.stopId) && i++ % 3 == 0) {
        drawStop(s.stopId, true);
        stops.push_back(s.stopId);
      }
    for (Id sw : handCouplers) setCoupler(sw, true);
    settle("hand registration");
    // What stayed drawn is what the player has.
    std::vector<Id> kept;
    for (Id s : stops)
      if (proc.stopEngaged(s)) kept.push_back(s);
    stops = kept;
  };
  const auto engagedStops = [&] {
    std::set<Id> s;
    for (Id id : stIds_)
      if (proc.stopEngaged(id)) s.insert(id);
    return s;
  };
  const auto monotone = [&](const std::vector<std::set<Id>>& sets, const std::string& what, int from) {
    int printed = 0;
    for (size_t v = static_cast<size_t>(from) + 1; v < sets.size(); ++v) {
      std::string gone;
      for (Id id : sets[v - 1])
        if (sets[v].count(id) == 0) gone += (gone.empty() ? "" : ", ") + stName(id);
      if (!gone.empty() && ++printed <= 5) note("crescendo-not-monotone", what + " at " + std::to_string(v) + ": " + gone + " drops out going up");
    }
  };
  const auto sweepCheck = [&](const std::string& what, const std::vector<Id>& handStops, const Snap& before,
                              const std::set<Id>& handSet, bool staged) {
    settleControls();
    settle(what + " back at start");
    check();
    if (staged) {
      std::string lostStops, lostCouplers;
      for (Id s : handStops)
        if (!proc.stopEngaged(s)) lostStops += (lostStops.empty() ? "" : ", ") + stName(s);
      for (Id c : handCouplers)
        if (!proc.switchEngaged(proc.playerSwitchFor(c))) lostCouplers += (lostCouplers.empty() ? "" : ", ") + swName(c);
      if (!lostStops.empty()) anomaly("crescendo-lost-hand-stop", what + ": hand-drawn stops gone after returning to the start (#1294): " + lostStops);
      if (!lostCouplers.empty()) anomaly("crescendo-lost-hand-coupler", what + ": hand-drawn couplers gone after returning to the start (#1356): " + lostCouplers);
      const Snap after = snapshot();
      if (after != before) anomaly("crescendo-not-restored", what + ": " + diff(before, after));
    } else {
      const Snap after = snapshot();
      if (after != before) anomaly("not-restored", what + ": " + diff(before, after));
    }
    (void)handSet;
  };
  // Each control, 0..127 and back in steps of 1, one block per step.
  for (Id cid : ctIds_) {
    const auto& cc = m().continuousControls.at(cid);
    if (proc.playerControlFor(cid) != cid) {
      note("control-driven", "control " + ctName(cid) + " follows another: swept through its shoe");
      continue;
    }
    if (windDriven_.count(cid) != 0 || proc.wind().relayOwnsControl(cid)) {
      note("control-wind", "control " + ctName(cid) + " is written by the wind model: not swept");
      continue;
    }
    // A stop action's delay or a blower's ramp: the organ moves it, a player
    // never does. Swept by hand, Friesach's '__DelayStop I/P' took its
    // DelayedStop switch with it and read as a crescendo dropping a coupler.
    if (std::find(timedCt_.begin(), timedCt_.end(), cid) != timedCt_.end()) {
      note("control-timed", "control " + ctName(cid) + " is moved by a timed linkage: not swept");
      continue;
    }
    const bool staged = proc.stageSwitches().drives(cid);
    std::vector<Id> handStops;
    if (staged) {
      proc.setControlValue(cid, cc.minValue);
      settleControls();
      drawHand(handStops);
    }
    const Snap before = snapshot();
    const int start = proc.continuousControlValue(cid);
    std::vector<std::set<Id>> sets(128);
    const auto step = [&](int v, bool up) {
      proc.setControlValue(cid, v);
      block();
      check();
      const int want = std::max(cc.minValue, std::min(cc.maxValue, v));
      const int got = proc.continuousControlValue(cid);
      if (got != want)
        anomaly("control-readback", "control " + ctName(cid) + " set " + std::to_string(v) + " reads " + std::to_string(got) +
                                        (want != v ? " (range " + std::to_string(cc.minValue) + ".." + std::to_string(cc.maxValue) + ")" : ""));
      for (const auto& [eid, box] : m().enclosures) {
        if (box.continuousControlId == 0) continue;
        const auto bc = m().continuousControls.find(box.continuousControlId);
        const int lv = proc.continuousControlValue(box.continuousControlId);
        const int lo = bc != m().continuousControls.end() ? bc->second.minValue : 0;
        const int hi = bc != m().continuousControls.end() ? bc->second.maxValue : 127;
        if (lv < std::min(lo, 0) || lv > std::max(hi, 127))
          anomaly("enclosure-range", "enclosure " + std::to_string(eid) + " '" + box.name + "' reads " + std::to_string(lv) + " with " +
                                         ctName(cid) + " at " + std::to_string(v));
      }
      if (staged && up) sets[static_cast<size_t>(v)] = engagedStops();
      checkLocked();
    };
    for (int v = 0; v <= 127; ++v) step(v, true);
    for (int v = 127; v >= 0; --v) step(v, false);
    if (staged) {
      monotone(sets, "control " + ctName(cid), 0);
      // The definition's own table: a step whose switch fires a combination
      // draws that combination's stops (#1274).
      for (const auto& row : m().controlStageSwitches) {
        if (row.controlId != cid || !row.engageWhenIncreasing || row.value < 0 || row.value > 127) continue;
        for (const auto& [comboId, combo] : m().combinations) {
          if (combo.activatingSwitchId != row.controlledSwitchId || !combo.canEngage) continue;
          std::string missing;
          for (const auto& el : combo.elements) {
            if (!el.storedEngaged || el.invertWhenActivating) continue;
            const auto st = stopOfSwitch_.find(el.controlledSwitchId);
            if (st != stopOfSwitch_.end() && !proc.stopLocked(st->second) && sets[static_cast<size_t>(row.value)].count(st->second) == 0)
              missing += (missing.empty() ? "" : ", ") + stName(st->second);
          }
          check();
          if (!missing.empty())
            anomaly("crescendo-table", "control " + ctName(cid) + " at " + std::to_string(row.value) + ": combination " +
                                           std::to_string(comboId) + " '" + combo.name + "' stops not drawn: " + missing);
        }
      }
    }
    proc.setControlValue(cid, start);
    sweepCheck("control " + ctName(cid) + " swept 0..127 and back", handStops, before, {}, staged);
    if (staged) retireAll();
  }
  // The player's crescendo: every step.
  if (proc.playerCrescendoControl() != 0) {
    proc.fillCrescendoSteps();
    retireAll();
    proc.gotoCrescendoStep(0);
    settle("player crescendo at 0");
    std::vector<Id> handStops;
    drawHand(handStops);
    const Snap before = snapshot();
    std::vector<std::set<Id>> sets(33);
    for (int s = 0; s <= 32; ++s) {
      proc.gotoCrescendoStep(s);
      block();
      settle("player crescendo step " + std::to_string(s));
      sets[static_cast<size_t>(s)] = engagedStops();
      check();
    }
    for (int s = 32; s >= 0; --s) {
      proc.gotoCrescendoStep(s);
      settle("player crescendo step " + std::to_string(s));
    }
    monotone(sets, "player crescendo", 0);
    sweepCheck("player crescendo up to 32 and back to 0", handStops, before, {}, true);
    retireAll();
  }
  {
    juce::MidiBuffer off;
    int pos = 0;
    for (size_t k = 0; k < kbs_.size(); ++k) {
      const auto [first, count] = keyRange(kbs_[k]);
      for (int d : {0, 4, 7}) noteOffMsg(off, k, std::min(127, first + count / 2 + d), pos++);
    }
    block(off);
    if (!releaseWait()) reportStuck("chords held during the control sweeps");
  }
  partEnd();
}

// ======================================================================
// E: generals, divisionals, combinations
// ======================================================================
void Walk::partE() {
  partStart('E');
  const auto& pc = proc.playerCombinations();
  const std::vector<mp::PlayerCombinations::Element> els = pc.elements();
  if (els.empty()) {
    note("no-elements", "the organ offers nothing to register: part E skipped");
    partEnd();
    return;
  }
  Rng rng(static_cast<uint64_t>(envInt("MP_WALK_SEED", 1)) + 7);
  const auto randomize = [&](bool all, Id division) {
    for (const auto& e : els)
      if (eligible(e) && (all || e.divisionId == division)) setElement(e, rng.coin());
  };
  const auto read = [&](bool all, Id division, bool inside) {
    std::vector<char> r;
    for (const auto& e : els)
      if (eligible(e) && (all || ((e.divisionId == division) == inside))) r.push_back(elementOn(e) ? 1 : 0);
    return r;
  };
  const auto readDiff = [&](const std::vector<char>& a, const std::vector<char>& b, bool all, Id division, bool inside) {
    std::string out;
    size_t i = 0;
    int n = 0;
    for (const auto& e : els) {
      if (!(eligible(e) && (all || ((e.divisionId == division) == inside)))) continue;
      if (i < a.size() && i < b.size() && a[i] != b[i] && ++n <= 12)
        out += std::string(out.empty() ? "" : "; ") + (b[i] ? "+" : "-") + elName(e);
      ++i;
    }
    if (n > 12) out += "; ... " + std::to_string(n - 12) + " more";
    return out.empty() ? std::string("no difference") : out;
  };
  const auto leftAfterCancel = [&](bool all, Id division) {
    std::string left;
    bool mixture = false;
    for (const auto& e : els)
      if (eligible(e) && (all || e.divisionId == division) && e.cancelState == 0 && elementOn(e)) {
        left += (left.empty() ? "" : "; ") + elName(e);
        if (e.name.find("ixtur") != std::string::npos || e.name.find("Cymbel") != std::string::npos ||
            e.name.find("Plein") != std::string::npos)
          mixture = true;
      }
    // What the player still holds on: a Tutti or a crescendo stage keeps its
    // stops sounding through a cancel.
    if (!left.empty()) {
      std::string on;
      int n = 0;
      for (Id id : swIds_) {
        const auto& sw = m().switches.at(id);
        if (proc.switchEngaged(id) && sw.latching && (sw.clickable || sw.accessibleForInput) && ++n <= 8)
          on += (on.empty() ? "" : ", ") + swName(id);
      }
      left += " [switches on: " + (on.empty() ? std::string("none") : on) + (n > 8 ? ", ..." : "") + "]";
    }
    return std::make_pair(left, mixture);
  };
  const auto capture = [&](bool general, Id division, int n) {
    proc.setCaptureMode(true);
    if (general) proc.pressGeneral(n);
    else proc.pressDivisional(division, n);
    proc.setCaptureMode(false);
    settle("capture");
  };
  const auto flipFirst = [&](Id division, bool inDivision) -> const mp::PlayerCombinations::Element* {
    for (const auto& e : els)
      if (eligible(e) && e.kind == mp::PlayerCombinations::ElementKind::Stop && e.divisionId != 0 &&
          ((e.divisionId == division) == inDivision))
        return &e;
    return nullptr;
  };
  retireAll();
  const int generals = std::min(pc.generalCount(), envInt("MP_WALK_GENERALS", 100));
  for (int n = 1; n <= generals; ++n) {
    randomize(true, 0);
    settle("general " + std::to_string(n) + " random registration");
    const auto regBefore = read(true, 0, true);
    capture(true, 0, n);
    const std::string what = "general " + std::to_string(n);
    check();
    if (pc.litGeneral() != n) anomaly("lamp-not-lit", what + " stored: litGeneral is " + std::to_string(pc.litGeneral()));
    proc.pressGeneralCancel();
    settle(what + " cancel");
    {
      const auto [left, mixture] = leftAfterCancel(true, 0);
      if (!left.empty()) anomaly("cancel-left", "general cancel leaves: " + left + timedDbg());
      if (mixture) anomaly("mixture-after-cancel", "general cancel leaves a mixture drawn (#832)");
      checkProtected("general cancel");
      if (pc.litGeneral() != 0 && !proc.pistonsStayLit()) anomaly("lamp-stays", "general " + std::to_string(pc.litGeneral()) + " lit after a cancel");
    }
    proc.pressGeneral(n);
    settle(what + " recall");
    const auto regAfter = read(true, 0, true);
    if (regAfter != regBefore) anomaly("recall-mismatch", what + ": " + readDiff(regBefore, regAfter, true, 0, true));
    if (pc.litGeneral() != n) anomaly("lamp-not-lit", what + " recalled: litGeneral is " + std::to_string(pc.litGeneral()));
    checkProtected(what + " recall");
    if (const auto* e = flipFirst(0, false); e != nullptr && !proc.pistonsStayLit()) {
      const bool was = elementOn(*e);
      setElement(*e, !was);
      settle("hand change after " + what);
      if (pc.litGeneral() == n) anomaly("lamp-stays", what + " still lit after " + elName(*e) + " was moved by hand");
      setElement(*e, was);
      settle("hand change undone");
    }
  }
  // A general stored with nothing drawn cancels everything in its scope
  // (#1536); one never stored is left as it is.
  {
    const int n = std::min(generals, std::max(1, pc.generalCount()));
    retireAll();
    capture(true, 0, n);
    randomize(true, 0);
    settle("empty general setup");
    proc.pressGeneral(n);
    settle("empty general");
    const auto [left, mixture] = leftAfterCancel(true, 0);
    (void)mixture;
    if (!left.empty()) anomaly("empty-general-not-cancel", "general " + std::to_string(n) + " stored with nothing drawn leaves: " + left);
    for (int u = 1; u <= pc.generalCount(); ++u)
      if (!pc.generalSet(u)) {
        randomize(true, 0);
        settle("unset general setup");
        const auto before = read(true, 0, true);
        proc.pressGeneral(u);
        settle("unset general");
        const auto after = read(true, 0, true);
        if (before != after) note("unset-general-changes", "general " + std::to_string(u) + " never stored changes the registration: " + readDiff(before, after, true, 0, true));
        break;
      }
  }
  // Divisionals.
  for (const auto& d : pc.divisions()) {
    const int count = std::min(pc.divisionalCount(), envInt("MP_WALK_DIVISIONALS", 100));
    for (int n = 1; n <= count; ++n) {
      const std::string what = "divisional " + std::to_string(n) + " of division " + divName(d.divisionId);
      randomize(true, 0);
      settle(what + " random registration");
      const auto inside = read(false, d.divisionId, true);
      capture(false, d.divisionId, n);
      if (pc.litDivisional(d.divisionId) != n) anomaly("lamp-not-lit", what + " stored: lit is " + std::to_string(pc.litDivisional(d.divisionId)));
      // Others change, this division changes, then the recall.
      randomize(false, d.divisionId);
      for (const auto& e : els)
        if (eligible(e) && e.divisionId != d.divisionId) setElement(e, rng.coin());
      settle(what + " scrambled");
      const auto outsideBefore = read(false, d.divisionId, false);
      proc.pressDivisional(d.divisionId, n);
      settle(what + " recall");
      const auto insideAfter = read(false, d.divisionId, true);
      const auto outsideAfter = read(false, d.divisionId, false);
      if (insideAfter != inside) anomaly("recall-mismatch", what + ": " + readDiff(inside, insideAfter, false, d.divisionId, true));
      if (outsideAfter != outsideBefore) anomaly("scope-leak", what + " changes others: " + readDiff(outsideBefore, outsideAfter, false, d.divisionId, false));
      if (pc.litDivisional(d.divisionId) != n) anomaly("lamp-not-lit", what + " recalled: lit is " + std::to_string(pc.litDivisional(d.divisionId)));
      checkProtected(what);
      // A hand change elsewhere leaves this lamp lit (#979); one here puts it out.
      if (!proc.pistonsStayLit()) {
        if (const auto* e = flipFirst(d.divisionId, false); e != nullptr) {
          const bool was = elementOn(*e);
          setElement(*e, !was);
          settle("hand change elsewhere");
          if (pc.litDivisional(d.divisionId) != n) anomaly("lamp-lost-other-division", what + " goes out when " + elName(*e) + " of another division moves");
          setElement(*e, was);
          settle("hand change undone");
        }
        if (const auto* e = flipFirst(d.divisionId, true); e != nullptr) {
          const bool was = elementOn(*e);
          setElement(*e, !was);
          settle("hand change here");
          if (pc.litDivisional(d.divisionId) == n) anomaly("lamp-stays", what + " stays lit when " + elName(*e) + " of its division moves");
          setElement(*e, was);
          settle("hand change undone");
        }
      }
      if (n > 3) break;
    }
    // The cancel of one division.
    randomize(true, 0);
    settle("divisional cancel setup");
    const auto outsideBefore = read(false, d.divisionId, false);
    proc.pressDivisionalCancel(d.divisionId);
    settle("divisional cancel of " + divName(d.divisionId));
    const auto [left, mixture] = leftAfterCancel(false, d.divisionId);
    (void)mixture;
    if (!left.empty()) anomaly("cancel-left", "divisional cancel of " + divName(d.divisionId) + " leaves: " + left + timedDbg());
    const auto outsideAfter = read(false, d.divisionId, false);
    if (outsideAfter != outsideBefore)
      anomaly("scope-leak", "divisional cancel of " + divName(d.divisionId) + " changes others: " + readDiff(outsideBefore, outsideAfter, false, d.divisionId, false));
    checkProtected("divisional cancel of " + divName(d.divisionId));
    // A divisional stored with nothing drawn cancels its own division only (#1536).
    {
      for (const auto& e : els)
        if (eligible(e) && e.divisionId == d.divisionId) setElement(e, false);
      settle("empty divisional setup");
      capture(false, d.divisionId, 1);
      randomize(true, 0);
      settle("empty divisional scrambled");
      const auto outside = read(false, d.divisionId, false);
      proc.pressDivisional(d.divisionId, 1);
      settle("empty divisional");
      const auto [l2, m2] = leftAfterCancel(false, d.divisionId);
      (void)m2;
      if (!l2.empty()) anomaly("empty-divisional-not-cancel", "divisional 1 of " + divName(d.divisionId) + " stored with nothing drawn leaves: " + l2);
      if (read(false, d.divisionId, false) != outside) anomaly("scope-leak", "empty divisional of " + divName(d.divisionId) + " changes other divisions");
    }
  }
  // Every combination the definition ships: fired twice, the same.
  retireAll();
  std::vector<Id> comboIds;
  for (const auto& [id, c] : m().combinations)
    if (c.activatingSwitchId != 0) comboIds.push_back(id);
  std::sort(comboIds.begin(), comboIds.end());
  const int comboLimit = envInt("MP_WALK_COMBOS", 100000);
  int firedCombos = 0;
  for (Id id : comboIds) {
    if (firedCombos++ >= comboLimit) break;
    const auto& c = m().combinations.at(id);
    const auto fire = [&] {
      timed("combination " + std::to_string(id), [&] {
        proc.setSwitchEngaged(c.activatingSwitchId, true);
        if (proc.switchEngaged(c.activatingSwitchId)) proc.setSwitchEngaged(c.activatingSwitchId, false);
      });
      settle("combination " + std::to_string(id) + " '" + c.name + "'");
    };
    proc.pressGeneralCancel();
    settle("before combination");
    fire();
    const Snap first = snapshot();
    fire();
    const Snap second = snapshot();
    check();
    if (!first.sameLogic(second))
      anomaly("combination-unstable", "combination " + std::to_string(id) + " '" + c.name + "' fired twice: " + diff(first, second));
    checkGroups("combination " + std::to_string(id));
  }
  retireAll();
  partEnd();
}

// ======================================================================
// F: random stress, invariants after every group, shrinking, replay
// ======================================================================
void Walk::buildLists() {
  if (listsBuilt_) return;
  listsBuilt_ = true;
  for (Id id : swIds_) {
    const auto& sw = m().switches.at(id);
    if (!sw.clickable && !sw.accessibleForInput) continue;
    // A key's own switch is played by the key events: toggled as a button,
    // it stays down, as any key held would (every imported set's keys).
    if (m().keyboardKeys.count(id) != 0) continue;
    (sw.latching ? toggles_ : pistons_).push_back(id);
  }
  for (const auto& s : proc.stopList()) stops_.push_back(s.stopId);
  for (Id cid : ctIds_)
    if (proc.playerControlFor(cid) == cid) controls_.push_back(cid);
  couplers_.assign(couplerSwitches_.begin(), couplerSwitches_.end());
}

std::vector<Walk::Ev> Walk::generate(uint64_t seed, int count) {
  buildLists();
  Rng rng(seed);
  const auto& pc = proc.playerCombinations();
  std::vector<Ev> out;
  std::vector<std::pair<int, int>> heldGen;
  const bool hasPlayerCrescendo = proc.playerCrescendoControl() != 0;
  const Id cres = proc.stageSwitches().crescendoControl();
  const auto pick = [&](const std::vector<Id>& v) { return v[static_cast<size_t>(rng.below(static_cast<int>(v.size())))]; };
  int inGroup = 0, groupSize = 1 + rng.below(8);
  for (int i = 0; i < count;) {
    Ev e;
    bool made = true;
    switch (rng.below(14)) {
      case 0:
      case 1:
      case 2:
        if (kbs_.empty()) { made = false; break; }
        e.t = 'K';
        e.a = rng.below(static_cast<int>(kbs_.size()));
        {
          const auto [first, n] = keyRange(kbs_[static_cast<size_t>(e.a)]);
          e.b = std::min(127, first + rng.below(std::max(1, n)));
        }
        heldGen.emplace_back(e.a, e.b);
        break;
      case 3:
      case 4:
        if (heldGen.empty()) { made = false; break; }
        {
          const size_t at = static_cast<size_t>(rng.below(static_cast<int>(heldGen.size())));
          e.t = 'k';
          e.a = heldGen[at].first;
          e.b = heldGen[at].second;
          heldGen.erase(heldGen.begin() + static_cast<std::ptrdiff_t>(at));
        }
        break;
      case 5:
        if (toggles_.empty()) { made = false; break; }
        e.t = 'T';
        e.id = pick(toggles_);
        break;
      case 6:
        if (stops_.empty()) { made = false; break; }
        e.t = 'S';
        e.id = pick(stops_);
        break;
      case 7:
        if (couplers_.empty()) { made = false; break; }
        e.t = 'C';
        e.id = pick(couplers_);
        break;
      case 8:
        if (pistons_.empty()) { made = false; break; }
        e.t = 'P';
        e.id = pick(pistons_);
        break;
      case 9:
        e.t = 'G';
        e.a = 1 + rng.below(std::max(1, pc.generalCount()));
        break;
      case 10:
        if (pc.divisions().empty()) { made = false; break; }
        e.t = 'D';
        e.id = pc.divisions()[static_cast<size_t>(rng.below(static_cast<int>(pc.divisions().size())))].divisionId;
        e.a = 1 + rng.below(std::max(1, pc.divisionalCount()));
        break;
      case 11:
        if (rng.coin() || pc.divisions().empty()) e.t = 'X';
        else {
          e.t = 'Y';
          e.id = pc.divisions()[static_cast<size_t>(rng.below(static_cast<int>(pc.divisions().size())))].divisionId;
        }
        break;
      case 12:
        if (controls_.empty()) { made = false; break; }
        e.t = 'V';
        e.id = pick(controls_);
        e.a = rng.below(128);
        break;
      default:
        if (hasPlayerCrescendo) {
          e.t = 'R';
          e.a = rng.below(33);
        } else if (cres != 0) {
          e.t = 'V';
          e.id = cres;
          e.a = rng.below(128);
        } else made = false;
        break;
    }
    if (!made) {
      ++i;  // a draw that offers nothing still counts, so a seed ends
      continue;
    }
    out.push_back(e);
    ++i;
    if (++inGroup >= groupSize) {
      out.push_back(Ev{});
      inGroup = 0;
      groupSize = 1 + rng.below(8);
    }
  }
  out.push_back(Ev{});
  return out;
}

std::string Walk::toText(const std::vector<Ev>& evs) {
  std::string out;
  for (const auto& e : evs) {
    if (!out.empty()) out += ' ';
    out += e.t;
    switch (e.t) {
      case 'K':
      case 'k': out += std::to_string(e.a) + ":" + std::to_string(e.b); break;
      case 'T':
      case 'S':
      case 'C':
      case 'P':
      case 'Y': out += std::to_string(e.id); break;
      case 'G':
      case 'R': out += std::to_string(e.a); break;
      case 'D':
      case 'V': out += std::to_string(e.id) + ":" + std::to_string(e.a); break;
      default: break;
    }
  }
  return out;
}

std::vector<Walk::Ev> Walk::fromText(const std::string& text) {
  std::vector<Ev> out;
  size_t i = 0;
  while (i < text.size()) {
    while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
    size_t j = i;
    while (j < text.size() && !std::isspace(static_cast<unsigned char>(text[j]))) ++j;
    if (j > i) {
      const std::string tok = text.substr(i, j - i);
      const char t = tok[0];
      if (std::strchr("KkTSCPGDXYVRB", t) != nullptr && tok.find('=') == std::string::npos) {
        long long n0 = 0, n1 = 0;
        const auto colon = tok.find(':');
        if (tok.size() > 1) n0 = std::atoll(tok.c_str() + 1);
        if (colon != std::string::npos) n1 = std::atoll(tok.c_str() + colon + 1);
        Ev e;
        e.t = t;
        switch (t) {
          case 'K':
          case 'k': e.a = static_cast<int>(n0); e.b = static_cast<int>(n1); break;
          case 'T':
          case 'S':
          case 'C':
          case 'P':
          case 'Y': e.id = static_cast<Id>(n0); break;
          case 'G':
          case 'R': e.a = static_cast<int>(n0); break;
          case 'D':
          case 'V': e.id = static_cast<Id>(n0); e.a = static_cast<int>(n1); break;
          default: break;
        }
        out.push_back(e);
      }
    }
    i = j;
  }
  return out;
}

// The coupler walk of the keys held: the ranks asked in a block belong to the
// divisions the held keyboards reach through couplers that are on.
void Walk::checkLeak(const std::set<size_t>& kbsHeld) {
  std::set<Id> kbSet, divSet;
  const auto divisionsOfKeyboard = [&](Id kid) {
    for (const auto& [id, d] : m().divisions)
      if (std::find(d.keyboardIds.begin(), d.keyboardIds.end(), kid) != d.keyboardIds.end()) divSet.insert(id);
    const auto it = m().keyboards.find(kid);
    if (it != m().keyboards.end() && it->second.primaryDivisionHint != 0) divSet.insert(it->second.primaryDivisionHint);
  };
  for (size_t k : kbsHeld)
    if (k < kbs_.size()) {
      kbSet.insert(kbs_[k]);
      divisionsOfKeyboard(kbs_[k]);
    }
  std::vector<const mp::KeyAction*> actions;
  for (const auto& ka : m().keyActions) actions.push_back(&ka);
  for (const auto& [id, d] : m().divisions) {
    (void)id;
    for (const auto& ka : d.keyActions) actions.push_back(&ka);
  }
  for (bool grew = true; grew;) {
    grew = false;
    for (const auto* ka : actions) {
      if (ka->conditionSwitchId != 0 && proc.switchEngaged(ka->conditionSwitchId) != ka->conditionWhenEngaged) continue;
      const bool from = (ka->sourceKeyboard != 0 && kbSet.count(static_cast<Id>(ka->sourceKeyboard)) != 0) ||
                        (ka->sourceDivision != 0 && divSet.count(static_cast<Id>(ka->sourceDivision)) != 0);
      if (!from) continue;
      if (ka->destIsKeyboard) {
        if (ka->destKeyboard != 0 && kbSet.insert(static_cast<Id>(ka->destKeyboard)).second) {
          divisionsOfKeyboard(static_cast<Id>(ka->destKeyboard));
          grew = true;
        }
      } else if (ka->destDivision != 0 && divSet.insert(static_cast<Id>(ka->destDivision)).second) grew = true;
    }
  }
  const std::set<Id> got = takeAsked();
  check();
  for (Id r : got) {
    const auto it = divisionOfRank_.find(r);
    if (it == divisionOfRank_.end() || it->second == 0 || divSet.count(it->second) != 0) continue;
    anomaly("coupler-leak", "rank " + std::to_string(r) + " of division " + divName(it->second) +
                                " is asked with no coupler on from the held keyboards");
    break;
  }
}

Walk::Outcome Walk::run(uint64_t seed, const std::vector<Ev>& evs) {
  buildLists();
  mapKeyboards();
  retireAll();
  base_ = held();
  resetChecksum();
  worstBlockMs_ = 0.0;
  raised_.clear();
  firstKind_.clear();
  firstIndex_ = -1;
  curEvent_ = -1;
  const auto& pc = proc.playerCombinations();
  const std::vector<mp::PlayerCombinations::Element> els = pc.elements();
  std::set<Id> elStops, elSwitches;
  for (const auto& e : els) (e.kind == mp::PlayerCombinations::ElementKind::Stop ? elStops : elSwitches).insert(e.id);
  // Pistons that do something: a register in every general and divisional.
  {
    Rng rng(seed * 31 + 5);
    for (int n = 1; n <= std::min(pc.generalCount(), 4); ++n) {
      for (const auto& e : els)
        if (eligible(e)) setElement(e, rng.coin());
      settle("stress seeding");
      proc.setCaptureMode(true);
      proc.pressGeneral(n);
      proc.setCaptureMode(false);
    }
    for (const auto& d : pc.divisions()) {
      for (const auto& e : els)
        if (eligible(e) && e.divisionId == d.divisionId) setElement(e, rng.coin());
      proc.setCaptureMode(true);
      proc.pressDivisional(d.divisionId, 1);
      proc.setCaptureMode(false);
    }
    settle("stress seeded");
  }
  std::set<std::pair<int, int>> heldKeys;
  juce::MidiBuffer midi;
  int pos = 0;
  std::set<size_t> touched;
  bool handAfterGeneral = false;
  // Console changes and key releases in the group: the ranks asked then follow
  // the state before the change, so the leak check waits for a quiet group.
  bool consoleMoved = false;
  uint64_t applied = 0;
  takeAsked();
  const auto changeCheck = [&](bool isElement, bool before, bool after) {
    if (isElement && before != after) handAfterGeneral = true;
  };
  for (size_t i = 0; i < evs.size(); ++i) {
    const Ev& e = evs[i];
    curEvent_ = static_cast<int>(i);
    if (e.t != 'K' && e.t != 'B') consoleMoved = true;
    switch (e.t) {
      case 'K':
        if (e.a >= 0 && static_cast<size_t>(e.a) < kbs_.size() && e.b >= 0 && e.b < 128 && heldKeys.insert({e.a, e.b}).second) {
          noteOnMsg(midi, static_cast<size_t>(e.a), e.b, pos++);
          touched.insert(static_cast<size_t>(e.a));
        }
        break;
      case 'k':
        if (heldKeys.erase({e.a, e.b}) != 0) noteOffMsg(midi, static_cast<size_t>(e.a), e.b, pos++);
        break;
      case 'T':
        if (m().switches.count(e.id) != 0) {
          const bool before = proc.switchEngaged(e.id);
          timed("toggle " + swName(e.id), [&] { proc.setSwitchEngaged(e.id, !before); });
          changeCheck(elSwitches.count(e.id) != 0, before, proc.switchEngaged(e.id));
        }
        break;
      case 'S':
        if (m().stops.count(e.id) != 0 && !proc.stopLocked(e.id)) {
          const bool before = proc.stopEngaged(e.id);
          timed("stop " + stName(e.id), [&] { drawStop(e.id, !before); });
          changeCheck(elStops.count(e.id) != 0, before, proc.stopEngaged(e.id));
        }
        break;
      case 'C':
        if (m().switches.count(e.id) != 0) {
          const Id knob = proc.playerSwitchFor(e.id);
          const bool before = proc.switchEngaged(knob);
          timed("coupler " + swName(e.id), [&] { setCoupler(e.id, !before); });
          changeCheck(elSwitches.count(knob) != 0 || elSwitches.count(e.id) != 0, before, proc.switchEngaged(knob));
        }
        break;
      case 'P':
        if (m().switches.count(e.id) != 0)
          timed("piston " + swName(e.id), [&] {
            proc.setSwitchEngaged(e.id, true);
            if (proc.switchEngaged(e.id)) proc.setSwitchEngaged(e.id, false);
          });
        break;
      case 'G':
        timed("general", [&] { proc.pressGeneral(e.a); });
        handAfterGeneral = false;
        break;
      case 'D':
        timed("divisional", [&] { proc.pressDivisional(e.id, e.a); });
        handAfterGeneral = false;
        break;
      case 'X':
        timed("cancel", [&] { proc.pressGeneralCancel(); });
        handAfterGeneral = false;
        break;
      case 'Y':
        timed("divisional cancel", [&] { proc.pressDivisionalCancel(e.id); });
        break;
      case 'V':
        if (m().continuousControls.count(e.id) != 0) timed("control " + ctName(e.id), [&] { proc.setControlValue(e.id, e.a); });
        break;
      case 'R':
        if (proc.playerCrescendoControl() != 0) timed("crescendo step", [&] { proc.gotoCrescendoStep(e.a); });
        break;
      default: {  // 'B': the group's block, then every invariant
        std::set<size_t> kbsHeld = touched;
        for (const auto& [k, n] : heldKeys) {
          (void)n;
          kbsHeld.insert(static_cast<size_t>(k));
        }
        block(midi);
        midi.clear();
        pos = 0;
        if (consoleMoved) takeAsked();
        else checkLeak(kbsHeld);
        consoleMoved = false;
        touched.clear();
        settle("stress group " + std::to_string(i));
        checkGroups("stress group");
        checkProtected("stress group");
        check();
        if (handAfterGeneral && !proc.pistonsStayLit() && pc.litGeneral() != 0)
          anomaly("lamp-stays", "general " + std::to_string(pc.litGeneral()) + " lit after a hand change");
        break;
      }
    }
    ++applied;
  }
  curEvent_ = static_cast<int>(evs.size());
  // The end: keys up, cancel, controls at their defaults.
  midi.clear();
  pos = 0;
  for (const auto& [k, note] : heldKeys) noteOffMsg(midi, static_cast<size_t>(k), note, pos++);
  heldKeys.clear();
  block(midi);
  proc.pressGeneralCancel();
  for (Id cid : controls_) proc.setControlValue(cid, m().continuousControls.at(cid).defaultValue);
  settle("stress end");
  settleControls();
  settle("stress end, second look");
  checkGroups("stress end");
  check();
  takeAsked();
  if (!releaseWait()) reportStuck("after " + std::to_string(applied) + " random events");
  Outcome r;
  r.snap = snapshot();
  r.checksum = checksum_;
  r.worstBlockMs = worstBlockMs_;
  r.events = applied;
  r.kinds = raised_;
  r.firstKind = firstKind_;
  r.firstIndex = firstIndex_;
  return r;
}

// ======================================================================
class NetworkWalk final : public mp::test::Test {
public:
  NetworkWalk() : Test("probe.network.walk", Category::Functional) {}
  void run() override {
    std::vector<std::string> definitions;
    if (const char* odf = std::getenv("MP_PROBE_ODF"); odf != nullptr && *odf != 0) definitions.push_back(odf);
    if (const char* rar = std::getenv("MP_PROBE_ARCHIVE"); rar != nullptr && *rar != 0) {
      mp::MasterpieceProcessor opener;
      juce::String error;
      for (const auto& f : opener.openPackagedOrgan(juce::File(juce::String::fromUTF8(rar)), error))
        definitions.push_back(f.getFullPathName().toStdString());
    }
    if (definitions.empty()) return;
    juce::MessageManager::getInstance();
    // Combinations the walk captures stay in a folder of its own.
    const juce::File before = mp::dataFolder();
    const auto data = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-walk-data");
    data.deleteRecursively();
    data.createDirectory();
    mp::setDataFolder(data);
    for (const auto& d : definitions) {
      if (const char* rp = std::getenv("MP_WALK_REPLAY"); rp != nullptr && *rp != 0) replay(d, rp);
      else walk(d);
    }
    mp::setDataFolder(before);
  }

private:
  static std::string withSpaces(std::string s) {
    for (char& c : s)
      if (c == ' ') c = '_';
    return s;
  }
  static uint64_t seedOf(const std::string& text, uint64_t fallback) {
    const auto at = text.find("seed=");
    return at == std::string::npos ? fallback : static_cast<uint64_t>(std::atoll(text.c_str() + at + 5));
  }

  // A recorded sequence, played again: pass when no anomaly is raised.
  void replay(const std::string& definition, const std::string& source) {
    std::string text = source;
    const juce::File f(juce::String::fromUTF8(source.c_str()));
    if (f.existsAsFile()) text = f.loadFileAsString().toStdString();
    const uint64_t seed = seedOf(text, static_cast<uint64_t>(envInt("MP_WALK_SEED", 1)));
    const auto evs = Walk::fromText(text);
    std::printf("walk: replay %s, %zu events, seed %llu\n", definition.c_str(), evs.size(), static_cast<unsigned long long>(seed));
    Walk w(definition, envInt("MP_WALK_AUDIO", 0) != 0);
    const bool ok = w.load();
    MP_CHECK(ok, std::string("the set loads: ") + definition);
    if (!ok) return;
    const auto o = w.run(seed, evs);
    std::string kinds;
    for (const auto& k : o.kinds) kinds += (kinds.empty() ? "" : ",") + k;
    std::printf("walk: replay %s%s%s\n", o.kinds.empty() ? "pass" : "fail ", o.kinds.empty() ? "" : kinds.c_str(),
                o.kinds.empty() ? "" : (" first at event " + std::to_string(o.firstIndex)).c_str());
    w.summary();
    w.proc.releaseResources();
  }

  // The shortest part of the sequence that still raises the same kind, found
  // by dropping chunks and replaying each candidate on a fresh processor.
  std::vector<Walk::Ev> shrink(const std::string& definition, bool audio, uint64_t seed, std::vector<Walk::Ev> cur,
                               const std::string& kind) {
    const int cap = envInt("MP_WALK_SHRINK_REPLAYS", 200);
    const double budget = static_cast<double>(envInt("MP_WALK_SHRINK_SECONDS", 900));
    const auto began = Clock::now();
    int replays = 0;
    const auto fails = [&](const std::vector<Walk::Ev>& c) {
      ++replays;
      Walk w(definition, audio);
      w.setQuiet(true);
      if (!w.load()) return false;
      const auto o = w.run(seed, c);
      w.proc.releaseResources();
      return o.kinds.count(kind) != 0;
    };
    const auto spent = [&] { return std::chrono::duration<double>(Clock::now() - began).count() > budget; };
    size_t chunk = std::max<size_t>(1, cur.size() / 2);
    while (replays < cap && !spent()) {
      bool removed = false;
      for (size_t start = 0; start < cur.size() && replays < cap && !spent();) {
        std::vector<Walk::Ev> c;
        for (size_t i = 0; i < cur.size(); ++i)
          if (i < start || i >= start + chunk) c.push_back(cur[i]);
        if (c.size() != cur.size() && fails(c)) {
          cur = std::move(c);
          removed = true;
        } else start += chunk;
      }
      if (!removed) {
        if (chunk == 1) break;
        chunk = std::max<size_t>(1, chunk / 2);
      } else if (chunk > std::max<size_t>(1, cur.size() / 2)) chunk = std::max<size_t>(1, cur.size() / 2);
    }
    std::printf("walk: shrunk to %zu events in %d replays\n", cur.size(), replays);
    return cur;
  }

  void walk(const std::string& definition) {
    std::string parts = "ABCDEF";
    if (const char* p = std::getenv("MP_WALK_PARTS"); p != nullptr && *p != 0) parts = p;
    for (char& c : parts) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    const auto wanted = [&](char c) { return parts.find(c) != std::string::npos; };
    const bool audio = envInt("MP_WALK_AUDIO", 0) != 0;
    const uint64_t seed0 = static_cast<uint64_t>(envInt("MP_WALK_SEED", 1));
    const int events = envInt("MP_WALK_EVENTS", 20000);
    const int seeds = std::max(1, envInt("MP_WALK_SEEDS", 4));
    std::printf("walk: definition %s%s\n", definition.c_str(), audio ? " (with samples)" : " (graphics only)");
    auto first = std::make_unique<Walk>(definition, audio);
    const bool ok = first->load();
    MP_CHECK(ok, std::string("the set loads: ") + definition);
    if (!ok) return;
    if (wanted('A')) first->partA();
    if (wanted('B')) first->partB();
    if (wanted('C')) first->partC();
    if (wanted('D')) first->partD();
    if (wanted('E')) first->partE();
    if (wanted('F')) {
      first->proc.releaseResources();
      // Each seed on a fresh processor; the first twice, to compare.
      first->partStart('F');
      const std::string organ = withSpaces(first->organ());
      for (int si = 0; si < seeds; ++si) {
        const uint64_t seed = seed0 + static_cast<uint64_t>(si);
        auto w = std::make_unique<Walk>(definition, audio);
        if (!w->load()) continue;
        const auto evs = w->generate(seed, events);
        const auto a = w->run(seed, evs);
        std::printf("walk: stress seed %llu: %llu events, worst block %.2f ms, %zu kinds raised\n", static_cast<unsigned long long>(seed),
                    static_cast<unsigned long long>(a.events), a.worstBlockMs, a.kinds.size());
        if (si == 0) {
          auto again = std::make_unique<Walk>(definition, audio);
          again->setQuiet(true);
          if (again->load()) {
            const auto b = again->run(seed, evs);
            if (a.snap != b.snap) w->anomaly("nondeterminism", "seed " + std::to_string(seed) + ": the end states differ: " + w->diff(a.snap, b.snap));
            if (a.checksum != b.checksum)
              w->anomaly("nondeterminism", "seed " + std::to_string(seed) + ": the output checksums differ (" + std::to_string(a.checksum) +
                                               ", " + std::to_string(b.checksum) + ")");
            if (a.kinds != b.kinds) w->anomaly("nondeterminism", "seed " + std::to_string(seed) + ": the anomalies of the two runs differ");
            again->proc.releaseResources();
          }
        }
        if (!a.firstKind.empty() && a.firstIndex >= 0) {
          std::vector<Walk::Ev> cut(evs.begin(), evs.begin() + std::min<size_t>(evs.size(), static_cast<size_t>(a.firstIndex) + 1));
          w->proc.releaseResources();
          const auto minimal = shrink(definition, audio, seed, cut, a.firstKind);
          std::printf("walk: REPRO %s %s seed=%llu %s\n", organ.c_str(), a.firstKind.c_str(), static_cast<unsigned long long>(seed),
                      Walk::toText(minimal).c_str());
        } else w->proc.releaseResources();
        first->absorb(*w);
      }
    }
    if (wanted('F')) first->partEnd();
    first->summary();
    first->proc.releaseResources();
  }
};
static NetworkWalk g_networkWalk;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
