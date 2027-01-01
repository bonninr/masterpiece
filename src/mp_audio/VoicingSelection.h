// What a voicing change reaches (#848): one rank or several -- a stop's, a
// division's, a windchest's -- and in each of them the whole rank, one pipe,
// or the pipes of one side of the chest.
//
// A voicer works on what sounds together. A stop of three ranks is evened
// out once, not three times; a C-side chest that speaks louder than the C#
// side is brought down as one. The sliders show the first pipe or rank
// reached, and a value set on them is given to every one, as GrandOrgue's
// organ settings do with several chosen; a step from the console moves each
// by the step, so a group keeps its shape.
//
// JUCE-free and header-only, like VoicingSet.h.
#pragma once
#include "../mp_core/OrganModel.h"
#include "../mp_core/Perspectives.h"
#include "VoicingSet.h"

#include <algorithm>
#include <map>
#include <cmath>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace mp {

enum class VoicingScope {
  Rank,       // each rank's own trim
  Pipe,       // the pipe at one note of each rank
  CSide,      // every pipe at C, D, E, F#, G#, A#
  CSharpSide  // every pipe at C#, D#, F, G, A, B
};

struct VoicingTarget {
  std::vector<Id> ranks;
  VoicingScope scope = VoicingScope::Rank;
  int note = 60;  // for VoicingScope::Pipe
  // For the test note, rank by rank: the keys that sound it, and how far from
  // the key its pipe is. None: every key, each on its own pipe.
  struct Keys {
    int first = 0, last = 127, shift = 0;
    // The pipe of a key, by its note; -1 for none.
    int pipeAt(int key) const { return key >= first && key <= last ? key + shift : -1; }
    bool operator==(const Keys&) const = default;
  };
  std::vector<Keys> keys;
  Keys keysOf(size_t rank) const { return rank < keys.size() ? keys[rank] : Keys(); }
  bool operator==(const VoicingTarget& o) const {
    return ranks == o.ranks && keys == o.keys && scope == o.scope && (scope != VoicingScope::Pipe || note == o.note);
  }
};

// The two sides of a chest: a pipe organ's chest is often laid out with the C
// pipes on one side and the C# pipes on the other, a whole tone apart.
inline bool onCSide(int midiNote) { return midiNote % 2 == 0; }

// The pipes a target reaches, each with its rank, ranks in the target's
// order and pipes by note. Empty for VoicingScope::Rank.
inline std::vector<std::pair<Id, Id>> pipesOf(const OrganModel& model, const VoicingTarget& t) {
  std::vector<std::pair<Id, Id>> out;
  if (t.scope == VoicingScope::Rank) return out;
  for (const Id rankId : t.ranks) {
    const auto it = model.ranks.find(rankId);
    if (it == model.ranks.end()) continue;
    std::vector<std::pair<int, Id>> byNote;
    for (const auto& pipe : it->second.pipes) {
      const bool in = t.scope == VoicingScope::Pipe    ? pipe.midiNote == t.note
                      : t.scope == VoicingScope::CSide ? onCSide(pipe.midiNote)
                                                       : !onCSide(pipe.midiNote);
      if (in) byNote.push_back({pipe.midiNote, pipe.pipeId});
    }
    std::sort(byNote.begin(), byNote.end());
    for (const auto& [note, pipeId] : byNote) out.push_back({rankId, pipeId});
  }
  return out;
}

// Every note's value from the few marked (#1821): a smooth curve through the
// marked notes, by semitones, which never goes past the two it runs between;
// outside them, the nearest one's. In tenths. Empty with no note marked.
inline std::map<int, float> fillBetween(const std::map<int, float>& marked, const std::vector<int>& notes) {
  std::map<int, float> out;
  if (marked.empty()) return out;
  const std::vector<std::pair<int, float>> p(marked.begin(), marked.end());
  const auto rise = [&p](size_t i) { return (p[i + 1].second - p[i].second) / static_cast<float>(p[i + 1].first - p[i].first); };
  // The slope at each marked note: the harmonic mean of the two beside it,
  // level where the curve turns and at both ends, which keeps every stretch
  // rising or falling the whole way.
  std::vector<float> slope(p.size(), 0.0f);
  for (size_t i = 1; i + 1 < p.size(); ++i) {
    const float a = rise(i - 1), b = rise(i);
    if (a * b > 0.0f) slope[i] = 2.0f * a * b / (a + b);
  }
  for (const int note : notes) {
    float v;
    if (note <= p.front().first) v = p.front().second;
    else if (note >= p.back().first) v = p.back().second;
    else {
      size_t i = 0;
      while (note >= p[i + 1].first) ++i;
      const float h = static_cast<float>(p[i + 1].first - p[i].first);
      const float t = static_cast<float>(note - p[i].first) / h, t2 = t * t, t3 = t2 * t;
      v = (2.0f * t3 - 3.0f * t2 + 1.0f) * p[i].second + (t3 - 2.0f * t2 + t) * h * slope[i] +
          (3.0f * t2 - 2.0f * t3) * p[i + 1].second + (t3 - t2) * h * slope[i + 1];
    }
    out[note] = std::round(v * 10.0f) / 10.0f;
  }
  return out;
}

// What the sliders show: the first rank's trim, or the first pipe's own.
inline PipeVoicing shownVoicing(const VoicingSet& set, const OrganModel& model, const VoicingTarget& t) {
  if (t.scope == VoicingScope::Rank) return t.ranks.empty() ? PipeVoicing{} : set.rank(t.ranks.front());
  const auto pipes = pipesOf(model, t);
  return pipes.empty() ? PipeVoicing{} : set.pipe(pipes.front().second);
}

// Which of a voicing's values setVoicing gives: the one slider moved, so a
// group's other values keep their differences.
enum VoicingValues : unsigned {
  kVoicingLevel = 1,
  kVoicingTuning = 2,
  kVoicingBrightness = 4,
  kVoicingBass = 8,
  kVoicingPan = 16,
  kVoicingWidth = 32,
  kVoicingRelease = 64,
  kVoicingSpread = 128,
};

// The value of `which` that a field is.
inline unsigned voicingValuesOf(VoicingField f) {
  switch (f) {
    case VoicingField::Tuning: return kVoicingTuning;
    case VoicingField::Brightness: return kVoicingBrightness;
    case VoicingField::Bass: return kVoicingBass;
    case VoicingField::Level: break;
  }
  return kVoicingLevel;
}

// The values named in `which`, taken from `v`, for every rank or pipe
// reached. A pipe of its own takes a level, a tuning and its two shelves
// (#1188); the pan, the width, the spread and the release are a rank's.
inline void setVoicing(VoicingSet& set, const OrganModel& model, const VoicingTarget& t, const PipeVoicing& v,
                       unsigned which) {
  const auto give = [&](PipeVoicing& pv, bool rank) {
    if (which & kVoicingLevel) pv.gainDb = v.gainDb;
    if (which & kVoicingTuning) pv.tuningCents = v.tuningCents;
    if (which & kVoicingBrightness) pv.brightnessDb = v.brightnessDb;
    if (which & kVoicingBass) pv.bassDb = v.bassDb;
    if (!rank) return;
    if (which & kVoicingPan) pv.balance = v.balance;
    if (which & kVoicingWidth) pv.width = v.width;
    if (which & kVoicingRelease) pv.releaseMs = v.releaseMs;
    if (which & kVoicingSpread) pv.spread = v.spread;
  };
  if (t.scope == VoicingScope::Rank) {
    for (const Id rankId : t.ranks) {
      PipeVoicing pv = set.rank(rankId);
      give(pv, true);
      set.setRank(rankId, pv);
    }
    return;
  }
  for (const auto& [rankId, pipeId] : pipesOf(model, t)) {
    PipeVoicing pv = set.pipe(pipeId);
    give(pv, false);
    set.setPipe(pipeId, pv);
  }
}

// A step on every rank or pipe reached, each from where it stands, held
// within +/-limit and kept to tenths. False when the target reaches nothing.
inline bool stepVoicing(VoicingSet& set, const OrganModel& model, const VoicingTarget& t, VoicingField field,
                        float by, float limit) {
  const auto step = [&](PipeVoicing& pv) {
    const float v = std::round((voicingValue(pv, field) + by) * 10.0f) / 10.0f;
    setVoicingValue(pv, field, std::clamp(v, -limit, limit));
  };
  if (t.scope == VoicingScope::Rank) {
    for (const Id rankId : t.ranks) {
      PipeVoicing pv = set.rank(rankId);
      step(pv);
      set.setRank(rankId, pv);
    }
    return !t.ranks.empty();
  }
  const auto pipes = pipesOf(model, t);
  for (const auto& [rankId, pipeId] : pipes) {
    PipeVoicing pv = set.pipe(pipeId);
    step(pv);
    set.setPipe(pipeId, pv);
  }
  return !pipes.empty();
}

// --- the groups a voicer chooses from ---------------------------------------

// A stop's ranks, in the order the stop names them, each once; then those it
// reaches through its pallets (#1055).
inline std::vector<Id> ranksOfStop(const OrganModel& model, Id stopId) {
  std::vector<Id> out;
  const auto it = model.stops.find(stopId);
  if (it == model.stops.end()) return out;
  const auto add = [&](Id rankId) {
    if (model.ranks.count(rankId) != 0 && std::find(out.begin(), out.end(), rankId) == out.end())
      out.push_back(rankId);
  };
  for (const auto& e : it->second.ranks) add(e.rankId);
  for (const Id rankId : it->second.palletRanks) add(rankId);
  return out;
}

// The ranks a stop's switch sounds (#1391): those of every stop it controls,
// each once, as a right-click on the stop voices them. A knob that works its
// stop through the organ's wiring -- a Hauptwerk drawstop whose own switch
// follows into the stop's (St. Davids, #1442) -- reaches it through plain
// follow links, a few steps at most; an inverting link is not followed.
inline std::vector<Id> ranksOfSwitch(const OrganModel& model, Id switchId) {
  std::vector<Id> out;
  if (switchId == 0) return out;
  auto addStopsOf = [&](Id sw) {
    for (const auto& [stopId, stop] : model.stops)
      if (stop.controllingSwitchId == sw)
        for (const Id rankId : ranksOfStop(model, stopId))
          if (std::find(out.begin(), out.end(), rankId) == out.end()) out.push_back(rankId);
  };
  addStopsOf(switchId);
  if (!out.empty()) return out;
  std::unordered_set<Id> seen{switchId};
  std::vector<Id> level{switchId};
  const auto inLevel = [&](Id id) { return std::find(level.begin(), level.end(), id) != level.end(); };
  for (int depth = 0; depth < 4 && out.empty() && !level.empty(); ++depth) {
    std::vector<Id> next;
    for (const auto& l : model.switchLinkages)
      if (l.sourceWhenEngaged && l.engageAction == 1 && l.disengageAction == 2 && inLevel(l.sourceSwitchId) &&
          seen.insert(l.destSwitchId).second)
        next.push_back(l.destSwitchId);
    // A stop worked through a delay (Friesach): the knob conditions a ramp,
    // and the ramp's stages engage the stop's switch (#1503).
    for (const auto& cl : model.controlLinkages)
      if (cl.conditionSwitchId != 0 && inLevel(cl.conditionSwitchId))
        for (const auto& st : model.controlStageSwitches)
          if (st.controlId == cl.destControlId && seen.insert(st.controlledSwitchId).second)
            next.push_back(st.controlledSwitchId);
    for (const Id sw : next) addStopsOf(sw);
    level = std::move(next);
  }
  return out;
}

// A division's ranks: those of every stop it holds, by id.
inline std::vector<Id> ranksOfDivision(const OrganModel& model, Id divisionId) {
  std::vector<Id> out;
  for (const auto& [stopId, stop] : model.stops)
    if (stop.divisionId == divisionId)
      for (const Id rankId : ranksOfStop(model, stopId))
        if (std::find(out.begin(), out.end(), rankId) == out.end()) out.push_back(rankId);
  std::sort(out.begin(), out.end());
  return out;
}

// The windchests and their ranks: a GrandOrgue set's windchest groups, or
// else the wind compartments the ranks' pipes draw from, by name. Empty when
// there are fewer than two, since one chest chooses nothing.
inline std::map<std::string, std::vector<Id>> windchestRanks(const OrganModel& model) {
  auto groups = windchestsOf(model);
  if (!groups.empty()) return groups;
  for (const auto& [rankId, rank] : model.ranks) {
    std::unordered_set<Id> seen;
    for (const auto& pipe : rank.pipes) {
      const Id c = pipe.windSourceCompartmentId;
      if (c == 0 || !seen.insert(c).second) continue;
      const auto w = model.wind.find(c);
      if (w == model.wind.end()) continue;
      groups[w->second.name.empty() ? std::to_string(c) : w->second.name].push_back(rankId);
    }
  }
  if (groups.size() < 2) groups.clear();
  // Two compartments of one name are one chest.
  for (auto& [name, ids] : groups) {
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
  }
  return groups;
}

}  // namespace mp
