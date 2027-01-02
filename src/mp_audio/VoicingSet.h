// Voicing: the player's adjustments to individual pipes and ranks.
//
// A real organ is voiced by a person with a knife and a tuning cone, one pipe
// at a time, and a sample set arrives already voiced by whoever recorded it.
// What this offers is the same operation in software: make that one shrill
// Mixture rank quieter, pull a single sour pipe back into tune.
//
// **Two levels, and they ADD.** A rank-level adjustment is the coarse one —
// "this whole Mixture is 3 dB too loud" — and a pipe-level one is the
// touch-up for the single note that is wrong. Adding them rather than letting
// the pipe override the rank means retuning one pipe does not silently
// discard the rank trim it sits under.
//
// Deliberately JUCE-free and header-only: voicing is read at note-on, never
// per sample, and the fast loop must be able to test it without audio.
#pragma once
#include <set>
#include "../mp_core/OrganModel.h"
#include "VoicingEq.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <vector>

namespace mp {

struct PipeVoicing {
  float gainDb = 0.0f;
  float tuningCents = 0.0f;
  // A pipe's own treble and bass shelves, heard by its own voice from its
  // next note (#1188). A rank's and a division's stand for the two shelves of
  // their EQ (rankEq(), divisionEq()), which is what is kept (#1771).
  float brightnessDb = 0.0f;
  float bassDb = 0.0f;
  // Where it stands, heard for a rank and a division as the EQ is: the pan,
  // and the stereo width (1 as recorded, 0 mono, 2 twice as wide).
  float balance = 0.0f;  // -1 left, +1 right
  float width = 1.0f;
  // A rank's two sides of the chest apart: the C side this far to the left and
  // the C# side as far to the right, -1 to +1 (#1820).
  float spread = 0.0f;
  // A rank's release: the longest it sounds after the key, in milliseconds;
  // 0 is as the organ plays it (#1784).
  int releaseMs = 0;

  bool isNeutral() const {
    return gainDb == 0.0f && tuningCents == 0.0f && brightnessDb == 0.0f &&
           bassDb == 0.0f && balance == 0.0f && width == 1.0f && releaseMs == 0 && spread == 0.0f;
  }
  void add(const PipeVoicing& o) {
    gainDb += o.gainDb;
    tuningCents += o.tuningCents;
    brightnessDb += o.brightnessDb;
    bassDb += o.bassDb;
    balance += o.balance;
    width *= o.width;
    spread += o.spread;
    if (o.releaseMs > 0 && (releaseMs == 0 || o.releaseMs < releaseMs)) releaseMs = o.releaseMs;
  }
};

class VoicingSet {
 public:
  // A rank's level, tuning, pan and width; its brightness and bass go to the
  // two shelves of its EQ.
  void setRank(Id rankId, const PipeVoicing& v) { storeWithEq(ranks_, rankEqs_, rankId, v); }
  void setPipe(Id pipeId, const PipeVoicing& v) { store(pipes_, pipeId, v); }
  // A division's EQ, pan and width, which its ranks hear before their own.
  // Its brightness and bass go to the two shelves of its EQ.
  void setDivision(Id divisionId, const PipeVoicing& v) { storeWithEq(divisions_, divisionEqs_, divisionId, v); }
  PipeVoicing division(Id divisionId) const { return get(divisions_, divisionId); }
  std::vector<Id> divisionIds() const { return sortedKeys(divisions_); }
  const std::unordered_map<Id, PipeVoicing>& divisions() const { return divisions_; }

  PipeVoicing rank(Id rankId) const { return get(ranks_, rankId); }
  PipeVoicing pipe(Id pipeId) const { return get(pipes_, pipeId); }

  // What actually reaches a voice: the rank trim plus this pipe's own.
  PipeVoicing effective(Id rankId, Id pipeId) const {
    PipeVoicing v = get(ranks_, rankId);
    v.add(get(pipes_, pipeId));
    return v;
  }

  // Cheap enough to ask per note-on, which is the point: an organ nobody has
  // voiced must not pay two hash lookups for every pipe of every chord.
  bool empty() const { return ranks_.empty() && pipes_.empty() && pipeEqs_.empty() && rankEqs_.empty(); }

  // A rank's and a division's parametric EQ (#1771): two shelves as it comes,
  // as many bands as a pipe's. Kept while it does something or has another
  // shape; the brightness and the bass of rank() and division() follow it.
  static VoicingEqSettings toneEqAsComes() { return toneeq::asComes(); }
  void setRankEq(Id rankId, const VoicingEqSettings& eq) { storeEq(ranks_, rankEqs_, rankId, eq); }
  VoicingEqSettings rankEq(Id rankId) const { return getEq(rankEqs_, rankId); }
  const std::unordered_map<Id, VoicingEqSettings>& rankEqs() const { return rankEqs_; }
  std::vector<Id> rankEqIds() const { return sortedKeys(rankEqs_); }
  // Ranks with any adjustment: a value, or an EQ kept.
  size_t ranksAdjusted() const {
    size_t n = ranks_.size();
    for (const auto& [id, eq] : rankEqs_) n += ranks_.count(id) == 0 ? 1 : 0;
    return n;
  }
  void setDivisionEq(Id divisionId, const VoicingEqSettings& eq) { storeEq(divisions_, divisionEqs_, divisionId, eq); }
  VoicingEqSettings divisionEq(Id divisionId) const { return getEq(divisionEqs_, divisionId); }
  std::vector<Id> divisionEqIds() const { return sortedKeys(divisionEqs_); }

  // A pipe's own parametric EQ (#1453): two bands as it comes, more as the
  // organ EQ has (#1439). Kept while it is on or shaped; an EQ off and flat
  // is not kept.
  static VoicingEqSettings pipeEqAsComes() {
    VoicingEqSettings eq;
    eq.count = 2;
    for (size_t i = 0; i < eq.bandsDb.size(); ++i) {
      eq.type[i] = EqBandType::Peak;
      eq.hz[i] = VoicingEqSettings::kNewBandHz;
      eq.q[i] = VoicingEqSettings::kDefaultQ;
      eq.bandsDb[i] = 0.0;
    }
    eq.hz[0] = 500.0;
    eq.hz[1] = 2000.0;
    return eq;
  }
  void setPipeEq(Id pipeId, const VoicingEqSettings& eq) {
    if (pipeId == 0) return;
    if (!eq.on && eq.flat()) pipeEqs_.erase(pipeId);
    else pipeEqs_[pipeId] = eq;
  }
  VoicingEqSettings pipeEq(Id pipeId) const {
    const auto it = pipeEqs_.find(pipeId);
    return it == pipeEqs_.end() ? pipeEqAsComes() : it->second;
  }
  // Heard: on, and some band doing something.
  static bool pipeEqHeard(const VoicingEqSettings& eq) { return eq.on && !eq.flat(); }
  const std::unordered_map<Id, VoicingEqSettings>& pipeEqs() const { return pipeEqs_; }
  std::vector<Id> pipeEqIds() const {
    std::vector<Id> out;
    for (const auto& [id, eq] : pipeEqs_) out.push_back(id);
    std::sort(out.begin(), out.end());
    return out;
  }

  void clear() {
    ranks_.clear();
    pipes_.clear();
    divisions_.clear();
    pipeEqs_.clear();
    rankEqs_.clear();
    divisionEqs_.clear();
  }

  const std::unordered_map<Id, PipeVoicing>& ranks() const { return ranks_; }
  const std::unordered_map<Id, PipeVoicing>& pipes() const { return pipes_; }

  // Ids in a stable order, so a saved file diffs against its predecessor
  // rather than reshuffling on every write.
  std::vector<Id> rankIds() const { return sortedKeys(ranks_); }
  std::vector<Id> pipeIds() const { return sortedKeys(pipes_); }

 private:
  using Map = std::unordered_map<Id, PipeVoicing>;

  // A neutral entry is erased rather than stored. Otherwise "set it, then put
  // it back" leaves a row behind, and a file full of zeroes is indis-
  // tinguishable from a file full of forgotten experiments.
  static void store(Map& m, Id id, const PipeVoicing& v) {
    if (id == 0) return;
    if (v.isNeutral()) m.erase(id);
    else m[id] = v;
  }
  static PipeVoicing get(const Map& m, Id id) {
    const auto it = m.find(id);
    return it == m.end() ? PipeVoicing{} : it->second;
  }

  // A rank's or a division's EQ and the values beside it, kept as one: the
  // entry's brightness and bass are always the EQ's two shelves, so the
  // sliders, the console's buttons and the file read the EQ's own values.
  using EqMap = std::unordered_map<Id, VoicingEqSettings>;
  static VoicingEqSettings getEq(const EqMap& m, Id id) {
    const auto it = m.find(id);
    return it == m.end() ? toneeq::asComes() : it->second;
  }
  // Not kept: an EQ that does nothing, off or in its shape as it comes.
  static bool keptEq(const VoicingEqSettings& eq) {
    return !eq.flat() || (eq.on && !eq.sameShape(toneeq::asComes()));
  }
  static void storeEq(Map& m, EqMap& eqs, Id id, const VoicingEqSettings& eq) {
    if (id == 0) return;
    if (keptEq(eq)) eqs[id] = eq;
    else eqs.erase(id);
    PipeVoicing v = get(m, id);
    v.bassDb = toneeq::shelfDb(eq, false);
    v.brightnessDb = toneeq::shelfDb(eq, true);
    store(m, id, v);
  }
  static void storeWithEq(Map& m, EqMap& eqs, Id id, const PipeVoicing& v) {
    if (id == 0) return;
    VoicingEqSettings eq = getEq(eqs, id);
    toneeq::setShelfDb(eq, false, v.bassDb);
    toneeq::setShelfDb(eq, true, v.brightnessDb);
    store(m, id, v);
    storeEq(m, eqs, id, eq);
  }
  template <class M>
  static std::vector<Id> sortedKeys(const M& m) {
    std::vector<Id> out;
    out.reserve(m.size());
    for (const auto& [id, v] : m) out.push_back(id);
    std::sort(out.begin(), out.end());
    return out;
  }

  Map ranks_;
  Map pipes_;
  Map divisions_;
  std::unordered_map<Id, VoicingEqSettings> pipeEqs_;
  EqMap rankEqs_;
  EqMap divisionEqs_;
};

// The adjustments a pipe of its own has, as the desk of every pipe of a rank
// shows them one at a time (#849): its level and tuning, and its treble and
// bass shelves (#1188).
enum class VoicingField { Level, Tuning, Brightness, Bass };

inline float voicingValue(const PipeVoicing& v, VoicingField f) {
  switch (f) {
    case VoicingField::Tuning: return v.tuningCents;
    case VoicingField::Brightness: return v.brightnessDb;
    case VoicingField::Bass: return v.bassDb;
    case VoicingField::Level: break;
  }
  return v.gainDb;
}

inline void setVoicingValue(PipeVoicing& v, VoicingField f, float value) {
  switch (f) {
    case VoicingField::Tuning: v.tuningCents = value; return;
    case VoicingField::Brightness: v.brightnessDb = value; return;
    case VoicingField::Bass: v.bassDb = value; return;
    case VoicingField::Level: break;
  }
  v.gainDb = value;
}

// How far a field goes either way: 100 cents of tuning, 24 dB of the others
// (12 was not enough for a rank voiced far from the rest, #1259).
inline float voicingRange(VoicingField f) { return f == VoicingField::Tuning ? 100.0f : 24.0f; }

// The ranks of a choice that were loaded (#1259): a partial load's left-out
// ranks have nothing to voice.
inline std::vector<Id> loadedRanks(std::vector<Id> ranks, const std::set<Id>& leftOut) {
  ranks.erase(std::remove_if(ranks.begin(), ranks.end(), [&](Id r) { return leftOut.count(r) != 0; }), ranks.end());
  return ranks;
}

// A stroke across the pipes of a rank, as a drag over the view of every pipe
// draws it: from the pipe at `from` holding `fromValue` to the pipe at `to`
// holding `toValue`, `pipes` in the order of their notes. Every pipe between
// takes its place on the straight line, so a quick drag that passes over
// columns between two mouse events leaves none of them behind. Only the field
// drawn changes; the pipe's other adjustments stay.
inline void drawPipeStroke(VoicingSet& set, const std::vector<Id>& pipes, int from, float fromValue, int to,
                           float toValue, VoicingField field) {
  const int n = static_cast<int>(pipes.size());
  if (n == 0) return;
  from = std::clamp(from, 0, n - 1);
  to = std::clamp(to, 0, n - 1);
  const int step = to >= from ? 1 : -1;
  const int span = std::abs(to - from);
  for (int i = from;; i += step) {
    const float t = span == 0 ? 1.0f : static_cast<float>(std::abs(i - from)) / static_cast<float>(span);
    // Tenths, the steps the sliders and the console buttons land on.
    const float value = std::round((fromValue + (toValue - fromValue) * t) * 10.0f) / 10.0f;
    PipeVoicing pv = set.pipe(pipes[static_cast<size_t>(i)]);
    setVoicingValue(pv, field, value);
    set.setPipe(pipes[static_cast<size_t>(i)], pv);
    if (i == to) break;
  }
}

// One rank's voicing given to another (#1390): its rank values, and each
// pipe's own, its EQ too, to the pipe on the same key of the other rank. A key the other
// rank lacks is skipped; a pipe of the other rank on a key this one lacks
// goes back to neutral, so the copy is the same voicing, not a mix of two.
// Each list is (key, pipe) for one rank.
inline void copyRankVoicing(VoicingSet& set, Id from, const std::vector<std::pair<int, Id>>& fromPipes, Id to,
                            const std::vector<std::pair<int, Id>>& toPipes) {
  if (from == to) return;
  set.setRank(to, set.rank(from));
  set.setRankEq(to, set.rankEq(from));
  for (const auto& [key, pipe] : toPipes) {
    Id source = 0;  // none: neutral
    for (const auto& [k, p] : fromPipes)
      if (k == key) {
        source = p;
        break;
      }
    set.setPipe(pipe, set.pipe(source));
    set.setPipeEq(pipe, set.pipeEq(source));
  }
}

// Cents to a frequency ratio. A pipe pulled 10 cents flat plays at 0.9942 of
// its pitch; this is the whole of what tuningCents does.
inline double centsRatio(double cents) {
  return cents == 0.0 ? 1.0 : std::pow(2.0, cents / 1200.0);
}

// Two complete sets plus which one is live. A/B is how voicing is actually
// done: make a change, listen to it against what was there before, keep the
// one that is right. Without it the comparison is from memory, and memory
// flatters whichever was heard last.
struct VoicingAB {
  VoicingSet a;
  VoicingSet b;
  bool usingB = false;

  VoicingSet& live() { return usingB ? b : a; }
  const VoicingSet& live() const { return usingB ? b : a; }
  void swap() { usingB = !usingB; }
  // Start the other slot from this one, which is what "try something" means:
  // an A/B against an empty B is a comparison with silence, not with an idea.
  void copyToOther() {
    if (usingB) a = b;
    else b = a;
  }
};

}  // namespace mp
