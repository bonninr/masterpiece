#include "Control.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <set>
#include <tuple>
#include <utility>

namespace mp {

void CouplerMatrix::reset(const OrganModel& m) {
  model_ = &m;
  edges_.clear();
  inputKeyboards_.clear();
  primaryDivision_.clear();
  assignmentCode_.clear();
  inputFor_.clear();
  movedByInput_.clear();
  divisionOfKeyboard_.clear();
  rowGatedDivisions_.clear();
  needsFallback_.clear();
  switchFed_.clear();
  hasExtremeActions_ = false;

  std::unordered_set<Id> sources, destinations;
  for (const KeyAction& a : m.keyActions) {
    if (a.sourceKeyboard == 0) continue;
    // Plain key flow, and the two that pick one key of a chord: a bass
    // coupler (2) carries the lowest key held, a melody coupler (3) the
    // highest. The other types (all notes to one, traps, stop action) are
    // not modelled yet. Carrying them as ordinary key flow would sound the
    // right pipes in the wrong manner, which is worse than the loader's
    // existing report that they were seen and skipped.
    if (a.actionType < 1 || a.actionType > 3) continue;
    if (a.actionType != 1) hasExtremeActions_ = true;
    edges_[static_cast<Id>(a.sourceKeyboard)].push_back(&a);
    sources.insert(static_cast<Id>(a.sourceKeyboard));
    if (a.destIsKeyboard && a.destKeyboard != 0)
      destinations.insert(static_cast<Id>(a.destKeyboard));
  }

  // Which keyboards a player can actually play on.
  //
  // The organ says so directly: AccessibleForInput, plus a default assignment
  // code. Codes at 6 and above are not manuals at all — they are the noise and
  // miscellaneous keyboards an organ uses internally, and the reference
  // conversion skips them for the same reason. A GrandOrgue set has no such
  // keyboards: each of its keyboards is a manual, the ninth as much as the
  // first (#638).
  for (const auto& [id, kb] : m.keyboards) {
    if (!kb.accessibleForInput) continue;
    if (kb.assignmentCode <= 0 || (kb.assignmentCode >= 6 && !m.everyKeyboardPlayable)) continue;
    inputKeyboards_.push_back(id);
  }
  // A model that says nothing (hand-built, or a CODM set) falls back to the
  // shape of the graph: a keyboard that drives key flow but is never driven by
  // it is one a player plays on.
  if (inputKeyboards_.empty())
    for (Id kb : sources)
      if (destinations.count(kb) == 0) inputKeyboards_.push_back(kb);
  std::sort(inputKeyboards_.begin(), inputKeyboards_.end());

  // Which division each keyboard sounds.
  //
  // Usually the organ says so outright. It does not for the internal coupling
  // keyboards a large organ uses as a hub — Nancy's "GrandOrgue Ex" is fed
  // unison from the Grand Orgue and is where every coupler off that manual
  // starts, but it names no division of its own, because Hauptwerk reaches its
  // pipework through the switch graph instead. A keyboard that is fed
  // unconditionally by exactly one keyboard with a division IS that division,
  // and resolving it this way is what makes those couplers sound.
  for (const auto& [id, kb] : m.keyboards)
    if (kb.primaryDivisionHint != 0) divisionOfKeyboard_[id] = kb.primaryDivisionHint;

  for (int pass = 0; pass < 4; ++pass) {
    bool changed = false;
    for (const auto& [src, list] : edges_) {
      const auto srcDiv = divisionOfKeyboard_.find(src);
      if (srcDiv == divisionOfKeyboard_.end()) continue;
      for (const KeyAction* a : list) {
        if (!a->destIsKeyboard || a->destKeyboard == 0) continue;
        // Only an ungated, untransposed feed: a coupler tells you nothing
        // about what the destination keyboard IS.
        if (a->conditionSwitchId != 0 || a->midiIncrement != 0) continue;
        const Id dst = static_cast<Id>(a->destKeyboard);
        if (divisionOfKeyboard_.count(dst)) continue;
        divisionOfKeyboard_[dst] = srcDiv->second;
        changed = true;
      }
    }
    if (!changed) break;
  }

  // The hint stands in for a row the file leaves out. A keyboard whose own
  // division is written at unison behind a switch has that row to go by: St.
  // Davids wires its Swell Unison Off this way, as its only route to the pipes,
  // and the division has to fall silent with the switch. That holds for every
  // keyboard naming the division: St. Davids also feeds a mirror of the Swell
  // that carries the same hint. A coupler onto the same division at another
  // pitch says nothing about the keyboard's own keys.
  for (const auto& [src, list] : edges_) {
    const auto own = divisionOfKeyboard_.find(src);
    if (own == divisionOfKeyboard_.end()) continue;
    for (const KeyAction* a : list)
      if (a->actionType == 1 && a->conditionSwitchId != 0 && !a->destIsKeyboard &&
          a->destDivision == static_cast<int>(own->second) && a->midiIncrement == 0)
        rowGatedDivisions_.insert(own->second);
  }

  // Which keyboards the key flow does not explain. Decided here, once, from
  // the bare walk with nothing engaged — never per note. A key in the middle of
  // the compass is the fair question to ask, since an edge may carry only part
  // of it.
  //
  // And again with every condition switch engaged: a keyboard that reaches
  // pipework only through couplers is explained by them. Oloron's coupling
  // manual sounds the Grand Orgue and the Recit through GO/I and R/I and has
  // no division of its own; taken for one the key flow does not explain, it
  // played every division whatever was drawn (#264).
  const std::unordered_set<Id> nothingEngaged;
  std::unordered_set<Id> everyCondition;
  for (const KeyAction& a : m.keyActions)
    if (a.conditionSwitchId != 0) everyCondition.insert(static_cast<Id>(a.conditionSwitchId));
  {
    KeyFlowScratch probe;
    std::vector<ExpandedNote> reached;
    for (const auto& [id, kbRow] : m.keyboards) {
      (void)kbRow;
      reached.clear();
      walk(static_cast<int>(id), 60, 1.0f, nothingEngaged, probe, reached);
      if (reached.empty() && !everyCondition.empty())
        walk(static_cast<int>(id), 60, 1.0f, everyCondition, probe, reached);
      if (reached.empty()) needsFallback_.insert(id);
    }
  }

  // What each input keyboard reaches with NOTHING engaged is its own division:
  // its own keys are ungated and every coupler is gated. This is how a
  // keyboard gets a name to show the player.
  for (Id kb : inputKeyboards_) {
    const auto reached = expand(static_cast<int>(kb), 60, 1.0f, nothingEngaged);
    if (!reached.empty()) {
      Id best = static_cast<Id>(reached.front().divisionId);
      for (const auto& n : reached)
        best = std::min(best, static_cast<Id>(n.divisionId));
      primaryDivision_[kb] = best;
    }

  }

  // An assignment code for EVERY keyboard, including the drawn console manuals,
  // which never carry one themselves: follow the ungated key flow until a
  // keyboard that does. This is what lets a click on a drawn manual arrive as
  // if it had been played on the keyboard that manual represents.
  for (const auto& [id, unusedRow] : m.keyboards) {
    (void)unusedRow;
    Id at = id;
    for (int hop = 0; hop < 8; ++hop) {
      const auto kbIt = m.keyboards.find(at);
      if (kbIt != m.keyboards.end() && kbIt->second.assignmentCode > 0) {
        assignmentCode_[id] = kbIt->second.assignmentCode;
        break;
      }
      const auto e = edges_.find(at);
      if (e == edges_.end()) break;
      Id nextKb = 0;
      for (const KeyAction* a : e->second)
        if (a->destIsKeyboard && a->destKeyboard != 0 &&
            a->conditionSwitchId == 0) {
          nextKb = static_cast<Id>(a->destKeyboard);
          break;
        }
      if (nextKb == 0 || nextKb == at) break;
      at = nextKb;
    }
  }

  // Which playable keyboard each keyboard stands for, over plain unison key
  // flow in either direction: a drawn manual may feed the playable keyboard
  // or be fed by it, depending on how the console was built.
  auto unisonFrom = [this](Id at) {
    std::vector<Id> next;
    const auto e = edges_.find(at);
    if (e != edges_.end())
      for (const KeyAction* a : e->second)
        if (a->destIsKeyboard && a->destKeyboard != 0 && a->conditionSwitchId == 0 &&
            a->midiIncrement == 0)
          next.push_back(static_cast<Id>(a->destKeyboard));
    return next;
  };
  const std::unordered_set<Id> playable(inputKeyboards_.begin(), inputKeyboards_.end());
  for (Id kb : inputKeyboards_) inputFor_[kb] = kb;
  // Forward from each keyboard until a playable one.
  for (const auto& [id, unusedRow] : m.keyboards) {
    (void)unusedRow;
    if (inputFor_.count(id)) continue;
    std::vector<Id> frontier{id};
    std::unordered_set<Id> seen{id};
    for (int hop = 0; hop < 8 && !frontier.empty() && !inputFor_.count(id); ++hop) {
      std::vector<Id> next;
      for (Id at : frontier)
        for (Id n : unisonFrom(at)) {
          if (playable.count(n)) {
            inputFor_[id] = n;
            break;
          }
          if (seen.insert(n).second) next.push_back(n);
        }
      frontier = std::move(next);
    }
  }
  // And forward from each playable keyboard, for what it feeds.
  for (Id kb : inputKeyboards_) {
    std::vector<Id> frontier{kb};
    std::unordered_set<Id> seen{kb};
    for (int hop = 0; hop < 8 && !frontier.empty(); ++hop) {
      std::vector<Id> next;
      for (Id at : frontier)
        for (Id n : unisonFrom(at))
          if (seen.insert(n).second) {
            if (inputFor_.emplace(n, kb).second) movedByInput_.insert(n);
            next.push_back(n);
          }
      frontier = std::move(next);
    }
  }
}

Id CouplerMatrix::inputKeyboardFor(Id keyboardId) const {
  const auto it = inputFor_.find(keyboardId);
  return it == inputFor_.end() ? 0 : it->second;
}

int CouplerMatrix::assignmentCodeFor(Id keyboardId) const {
  const auto it = assignmentCode_.find(keyboardId);
  return it == assignmentCode_.end() ? 0 : it->second;
}

std::string CouplerMatrix::keyboardName(Id keyboardId) const {
  if (model_ != nullptr) {
    const Id div = primaryDivisionFor(keyboardId);
    const auto d = model_->divisions.find(div);
    if (d != model_->divisions.end() && !d->second.name.empty())
      return d->second.name;
    const auto kb = model_->keyboards.find(keyboardId);
    if (kb != model_->keyboards.end() && !kb->second.name.empty())
      return kb->second.name;
  }
  return "Keyboard " + std::to_string(static_cast<unsigned long long>(keyboardId));
}

Id CouplerMatrix::primaryDivisionFor(Id keyboardId) const {
  const auto it = primaryDivision_.find(keyboardId);
  return it == primaryDivision_.end() ? 0 : it->second;
}

bool hasDrawnManuals(const OrganModel& m) {
  for (const auto& [id, kb] : m.keyboards) {
    (void)id;
    if (kb.keyImageSetId != 0) return true;
    for (int a = 0; a < 3; ++a)
      if (kb.altKeyImageSetId[a] != 0) return true;
  }
  return false;
}

Id defaultKeyboard(const OrganModel& m, const CouplerMatrix& flow) {
  const std::vector<Id>& keys = flow.inputKeyboards();
  if (keys.empty()) return 0;

  // Compass declared: the widest one wins. Strictly greater, over keyboards
  // sorted ascending, so this is exactly the old fallback.
  bool anyCompass = false;
  for (Id kb : keys) {
    const auto it = m.keyboards.find(kb);
    if (it != m.keyboards.end() && it->second.numKeys > 0) {
      anyCompass = true;
      break;
    }
  }
  if (anyCompass) {
    Id best = keys.front();
    int widest = -1;
    for (Id kb : keys) {
      const auto it = m.keyboards.find(kb);
      const int n = it == m.keyboards.end() ? 0 : it->second.numKeys;
      if (n > widest) {
        widest = n;
        best = kb;
      }
    }
    return best;
  }

  // No compass anywhere: rank each keyboard's division by playable pipework.
  auto divisionOf = [&](Id kb) -> Id {
    const auto it = m.keyboards.find(kb);
    if (it != m.keyboards.end() && it->second.primaryDivisionHint != 0)
      return it->second.primaryDivisionHint;
    return flow.primaryDivisionFor(kb);
  };
  std::unordered_map<Id, size_t> pipes;
  std::unordered_set<Id> enclosed;
  for (const auto& [stopId, stop] : m.stops) {
    (void)stopId;
    size_t n = 0;
    for (const auto& e : stop.ranks) {
      const auto rit = m.ranks.find(e.rankId);
      if (rit == m.ranks.end() || rit->second.pipes.empty()) continue;
      n += rit->second.pipes.size();
      for (const auto& p : rit->second.pipes)
        if (m.pipeEnclosure.count(p.pipeId) != 0) enclosed.insert(stop.divisionId);
    }
    if (n > 0) pipes[stop.divisionId] += n;
  }
  auto codeOf = [&](Id kb) {
    const auto it = m.keyboards.find(kb);
    return it == m.keyboards.end() ? 0 : it->second.assignmentCode;
  };
  // A manual over the pedal, an unenclosed division over an enclosed one,
  // then the most pipework, then the lowest assignment code. Tuple compare
  // in that order: audibility first, musical obviousness second.
  Id best = 0;
  std::tuple<int, int, int, long long, int> bestKey{-1, -1, -1, -1, 0};
  for (Id kb : keys) {
    const Id div = divisionOf(kb);
    const auto pit = pipes.find(div);
    const int code = codeOf(kb);
    const auto key = std::make_tuple(
        pit == pipes.end() ? 0 : 1,                              // sounds at all
        (code >= 2 && code <= 5) ? 1 : 0,                        // a manual
        (enclosed.count(div) == 0) ? 1 : 0,                      // unenclosed
        pit == pipes.end() ? 0LL : static_cast<long long>(pit->second),
        -code);
    if (best == 0 || key > bestKey) {
      best = kb;
      bestKey = key;
    }
  }
  return best;
}

bool CouplerMatrix::conditionMet(const KeyAction& a,
                                 const std::unordered_set<Id>& engaged) const {
  if (a.conditionSwitchId == 0) return true; // ungated: the manual's own keys
  const bool on = engaged.count(a.conditionSwitchId) != 0;
  // A unison-off is written as an edge that is live while its switch is NOT
  // engaged, so the sense is per-edge and cannot be assumed.
  return on == a.conditionWhenEngaged;
}

namespace {
template <typename T>
bool insertUnique(std::vector<T>& v, const T& item) {
  // Linear, because these hold a handful of entries at most and a hash set
  // would allocate on the audio thread to hold them.
  for (const T& x : v)
    if (x == item) return false;
  v.push_back(item);
  return true;
}
} // namespace

void CouplerMatrix::expandInto(int sourceKeyboardId, int midiNote,
                               float velocity,
                               const std::unordered_set<Id>& engagedSwitches,
                               KeyFlowScratch& scratch,
                               std::vector<ExpandedNote>& out, int extreme) const {
  const Id source = static_cast<Id>(sourceKeyboardId);
  // A keyboard played through its division inputs reaches its own division
  // by the switches alone; only its couplers walk here, and never the
  // every-division fallback.
  if (switchFed_.count(source) != 0) {
    if (!edges_.empty()) walk(sourceKeyboardId, midiNote, velocity, engagedSwitches, scratch, out, extreme);
    return;
  }
  if (!edges_.empty() && needsFallback_.count(source) == 0) {
    walk(sourceKeyboardId, midiNote, velocity, engagedSwitches, scratch, out, extreme);
    return;
  }

  // This keyboard's key flow does not reach pipework at all, so sound every
  // division at unison rather than nothing. See the header.
  if (model_ != nullptr)
    for (const auto& [divisionId, division] : model_->divisions) {
      (void)division;
      out.push_back({static_cast<int>(divisionId), midiNote, velocity});
    }
  if (out.empty()) out.push_back({0, midiNote, velocity});
}

void CouplerMatrix::walk(int sourceKeyboardId, int midiNote, float velocity,
                         const std::unordered_set<Id>& engagedSwitches,
                         KeyFlowScratch& scratch,
                         std::vector<ExpandedNote>& out, int extreme) const {
  scratch.clear();
  const std::pair<Id, int> origin{static_cast<Id>(sourceKeyboardId), midiNote};
  scratch.frontier.push_back(origin);
  scratch.frontierGate.push_back(0);
  scratch.seen.push_back(origin);

  // Bounded rather than trusted: a file with a coupler cycle must not spin the
  // audio thread. A real organ is three or four hops deep.
  constexpr int kMaxDepth = 16;
  for (int depth = 0; depth < kMaxDepth && !scratch.frontier.empty(); ++depth) {
    scratch.next.clear();
    scratch.nextGate.clear();
    for (size_t f = 0; f < scratch.frontier.size(); ++f) {
      const auto& step = scratch.frontier[f];
      // The coupler that brought the walk to this keyboard: the division it
      // plays was reached through that coupler, and is opened as a coupled
      // division is (#565).
      const Id gate = scratch.frontierGate[f];
      // A keyboard sounds the division it is associated with, whether or not a
      // KeyAction says so. On a full-size organ nothing does: the manuals are
      // wired to their pipework through the switch graph, and
      // Hint_PrimaryAssociatedDivisionID is the only thing that names the link
      // without walking it.
      const auto divIt = divisionOfKeyboard_.find(step.first);
      const bool viaSwitches = depth == 0 && switchFed_.count(step.first) != 0;
      if (divIt != divisionOfKeyboard_.end() && !viaSwitches &&
          rowGatedDivisions_.count(divIt->second) == 0) {
        const int div = static_cast<int>(divIt->second);
        if (insertUnique(scratch.emitted, std::pair<int, int>{div, step.second}))
          out.push_back({div, step.second, velocity, gate});
      }
      // The program couplers into the played keyboard's own division: the key
      // sounds the source's division at the key's note plus the shift. Only
      // from the key itself, so they do not chain, through each other or
      // through the organ's own couplers; and on a keyboard whose division is
      // reached through switches as well, where the walk does not emit it.
      // A keyboard that names no division and reaches its own through a key
      // action has the division that key action reaches: the one its program
      // couplers were made for (Cracow, #1156).
      Id own = divIt != divisionOfKeyboard_.end() ? divIt->second : 0;
      if (own == 0 && depth == 0 && hasProgramCouplers_) own = primaryDivisionFor(step.first);
      if (hasProgramCouplers_ && depth == 0 && own != 0) {
        const auto pc = programByDest_.find(own);
        if (pc != programByDest_.end())
          for (const ProgramCoupler& c : pc->second) {
            if (engagedSwitches.count(c.switchId) == 0) continue;
            if (c.extreme != 0 && (extreme & c.extreme) == 0) continue;
            const int note = step.second + c.shift;
            if (note < 0 || note > 127) continue;
            const int src = static_cast<int>(c.srcDivision);
            if (insertUnique(scratch.emitted, std::pair<int, int>{src, note}))
              out.push_back({src, note, velocity, c.switchId});
          }
      }

      const auto it = edges_.find(step.first);
      if (it == edges_.end()) continue;
      for (const KeyAction* a : it->second) {
        if (!a->carries(step.second)) continue;
        if (!conditionMet(*a, engagedSwitches)) continue;
        // The lowest key of the chord for a bass coupler, the highest for a
        // melody coupler: where the key played stands, carried along the walk.
        if (a->actionType == 2 && (extreme & kLowestHeld) == 0) continue;
        if (a->actionType == 3 && (extreme & kHighestHeld) == 0) continue;
        const int note = step.second + a->midiIncrement;
        // Coupled off the end of the compass: a 16' coupler at the bottom of
        // the manual has nowhere to go, and a real organ simply does not
        // sound there.
        if (note < 0 || note > 127) continue;

        if (a->destIsKeyboard) {
          const Id kb = static_cast<Id>(a->destKeyboard);
          // Keyed on keyboard AND note: the same keyboard reached at two
          // pitches through a 16' and an 8' coupler must sound both.
          if (kb != 0 && insertUnique(scratch.seen, std::pair<Id, int>{kb, note})) {
            scratch.next.push_back({kb, note});
            scratch.nextGate.push_back(a->conditionSwitchId != 0 ? static_cast<Id>(a->conditionSwitchId)
                                                                 : gate);
          }
        } else if (a->destDivision != 0) {
          if (insertUnique(scratch.emitted,
                           std::pair<int, int>{a->destDivision, note}))
            out.push_back({a->destDivision, note, velocity, a->conditionSwitchId});
        }
      }
    }
    scratch.frontier.swap(scratch.next);
    scratch.frontierGate.swap(scratch.nextGate);
  }
}

std::vector<Id> CouplerMatrix::divisionsThrough(Id keyboardId) const {
  std::vector<Id> divisions, keyboards{keyboardId};
  for (size_t i = 0; i < keyboards.size() && i < 64; ++i) {
    const Id kb = keyboards[i];
    if (const auto d = divisionOfKeyboard_.find(kb); d != divisionOfKeyboard_.end())
      if (std::find(divisions.begin(), divisions.end(), d->second) == divisions.end())
        divisions.push_back(d->second);
    const auto it = edges_.find(kb);
    if (it == edges_.end()) continue;
    // A gated edge further on names its own coupler, so only the ungated ones
    // carry this coupler's.
    for (const KeyAction* a : it->second) {
      if (a->conditionSwitchId != 0 || !a->destIsKeyboard || a->destKeyboard == 0) continue;
      const Id dst = static_cast<Id>(a->destKeyboard);
      if (std::find(keyboards.begin(), keyboards.end(), dst) == keyboards.end())
        keyboards.push_back(dst);
    }
  }
  return divisions;
}

std::vector<ExpandedNote> CouplerMatrix::expand(
    int sourceKeyboardId, int midiNote, float velocity,
    const std::unordered_set<Id>& engagedSwitches) const {
  KeyFlowScratch scratch;
  std::vector<ExpandedNote> out;
  expandInto(sourceKeyboardId, midiNote, velocity, engagedSwitches, scratch, out);
  return out;
}

void CouplerMatrix::setProgramCouplers(std::vector<ProgramCoupler> couplers) {
  programByDest_.clear();
  hasProgramExtremes_ = false;
  for (const ProgramCoupler& c : couplers) {
    programByDest_[c.destDivision].push_back(c);
    if (c.extreme != 0) hasProgramExtremes_ = true;
  }
  hasProgramCouplers_ = !programByDest_.empty();
}

std::vector<ResolvedPipe> resolvePipes(const OrganModel& model, int divisionId,
                                       int midiNote,
                                       const std::unordered_set<Id>& engagedStops,
                                       const std::unordered_set<Id>* engagedSwitches) {
  std::vector<ResolvedPipe> out;
  resolvePipesInto(model, divisionId, midiNote, engagedStops, engagedSwitches, out);
  return out;
}

void resolvePipesInto(const OrganModel& model, int divisionId, int midiNote,
                      const std::unordered_set<Id>& engagedStops,
                      const std::unordered_set<Id>* engagedSwitches,
                      std::vector<ResolvedPipe>& out) {
  for (const auto& [stopId, stop] : model.stops) {
    if (stop.divisionId != divisionId) continue;
    if (engagedStops.count(stopId) == 0) continue;
    for (const StopRankEntry& entry : stop.ranks) {
      if (entry.isActionNoise()) continue;
      if (midiNote < entry.firstMappedDivisionNote ||
          midiNote >= entry.firstMappedDivisionNote + entry.numMappedNotes)
        continue;
      const int pipeNote = midiNote + entry.midiIncrement;
      Id rankId = entry.rankId;
      if (entry.alternateRankId != 0 && entry.alternateSwitchId != 0 &&
          engagedSwitches != nullptr && engagedSwitches->count(entry.alternateSwitchId) != 0)
        rankId = entry.alternateRankId;
      auto rankIt = model.ranks.find(rankId);
      if (rankIt == model.ranks.end()) continue;
      for (const Pipe& pipe : rankIt->second.pipes) {
        if (pipe.midiNote != pipeNote) continue;
        ResolvedPipe rp;
        rp.stopId = stopId;
        rp.rankId = rankId;
        rp.pipeId = pipe.pipeId;
        rp.pipeMidiNote = pipeNote;
        rp.pipe = &pipe;
        out.push_back(rp);
      }
    }
  }
}

void resolveKeyNoisesInto(const OrganModel& model, int divisionId, int midiNote, int effect,
                          const std::unordered_set<Id>& engagedStops,
                          std::vector<ResolvedPipe>& out) {
  for (const auto& [stopId, stop] : model.stops) {
    if (stop.divisionId != divisionId) continue;
    if (engagedStops.count(stopId) == 0) continue;
    for (const StopRankEntry& entry : stop.ranks) {
      if (entry.actionType != StopRankEntry::kKeys || entry.actionEffect != effect) continue;
      if (midiNote < entry.firstMappedDivisionNote ||
          midiNote >= entry.firstMappedDivisionNote + entry.numMappedNotes)
        continue;
      const int pipeNote = midiNote + entry.midiIncrement;
      const auto rankIt = model.ranks.find(entry.rankId);
      if (rankIt == model.ranks.end()) continue;
      for (const Pipe& pipe : rankIt->second.pipes) {
        if (pipe.midiNote != pipeNote) continue;
        ResolvedPipe rp;
        rp.stopId = stopId;
        rp.rankId = entry.rankId;
        rp.pipeId = pipe.pipeId;
        rp.pipeMidiNote = pipeNote;
        rp.pipe = &pipe;
        out.push_back(rp);
      }
    }
  }
}

// ---------------------------------------------------- M2.4 continuous controls

void ContinuousControlBank::reset(const OrganModel& model, const std::unordered_set<Id>* waitForTime) {
  model_ = &model;

  // Every control gets a slot in a plain array, and every linkage is compiled
  // against those slots once, here. The propagation runs on the audio thread
  // on every block: looking each control up by id, several times per linkage,
  // cost Ashton's 7,606 linkages half a millisecond per pass.
  index_.clear();
  index_.reserve(model.continuousControls.size());
  vals_.clear();
  lo_.clear();
  hi_.clear();
  for (const auto& [id, c] : model.continuousControls) {
    index_[id] = static_cast<int32_t>(vals_.size());
    lo_.push_back(std::min(c.minValue, c.maxValue));
    hi_.push_back(std::max(c.minValue, c.maxValue));
    vals_.push_back(clampToRange(c, c.defaultValue));
  }
  exact_.assign(vals_.size(), std::nan(""));
  flagged_.assign(vals_.begin(), vals_.end());
  auto slot = [this](Id id) {
    const auto it = index_.find(id);
    return it == index_.end() ? -1 : it->second;
  };

  // A linkage with an unconditional return linkage (A to B and B to A) joins
  // twins: the same shoe drawn on several pages, or a shoe and the hidden
  // pedal it shares with its copies.
  std::set<std::pair<Id, Id>> wires;
  for (const auto& l : model.controlLinkages)
    if (l.conditionSwitchId == 0) wires.insert({l.sourceControlId, l.destControlId});

  // A control fed by two shoes or more that a player moves: Norwood draws its
  // swell shoe on the console and again on the simple jamb, and both feed one
  // hidden "Swell Expression" (#366). Recomputed from both on every pass, the
  // one listed last won, and the console's shoe moved its own picture and
  // nothing else. Each such feed carries a change, so the shoe moved last is
  // the one the control follows.
  auto movedByPlayer = [&model](Id controlId) {
    const auto it = model.continuousControls.find(controlId);
    return it != model.continuousControls.end() &&
           (it->second.imageSetInstanceId != 0 || it->second.clickable);
  };
  std::unordered_map<Id, int> playerFeeds;
  for (const auto& l : model.controlLinkages)
    if (l.conditionSwitchId == 0 && movedByPlayer(l.sourceControlId)) ++playerFeeds[l.destControlId];

  links_.clear();
  links_.reserve(model.controlLinkages.size());
  motions_.clear();
  movingList_.clear();
  timed_ = false;
  anyWaitsForTime_ = false;
  for (const auto& l : model.controlLinkages) {
    if (l.sourceControlId == 0 || l.destControlId == 0) continue;
    Link k;
    k.src = slot(l.sourceControlId);
    k.dst = slot(l.destControlId);
    if (k.src < 0 || k.dst < 0) continue;
    k.dstId = l.destControlId;
    k.condition = l.conditionSwitchId;
    k.whenEngaged = l.conditionWhenEngaged;
    const ContinuousControl& dest = model.continuousControls.at(l.destControlId);
    const bool twin = l.conditionSwitchId == 0 &&
                      wires.count({l.destControlId, l.sourceControlId}) != 0;
    // A conditional linkage carries a change too: it fires when its condition
    // comes on and when its source moves, and otherwise leaves the control to
    // the linkages that moved it last. Azzio feeds its Sesquialtera's level
    // from a delay ramp and, under other conditions, from constants: holding
    // the constant on every pass pinned the first rank at nothing (#285).
    const bool sharedByShoes = l.conditionSwitchId == 0 && movedByPlayer(l.sourceControlId) &&
                               playerFeeds[l.destControlId] >= 2;
    k.carriesChange = dest.imageSetInstanceId != 0 || dest.clickable || twin ||
                      l.conditionSwitchId != 0 || sharedByShoes;
    k.link = &l;
    if (l.timed()) {
      Motion m;
      m.dst = k.dst;
      m.type = l.linkType;
      m.tau = l.willisMsPerStep / 1000.0;
      m.accel = l.inertiaAccel;
      m.damping = std::max(0.0, l.inertiaDamping);
      k.motion = static_cast<int32_t>(motions_.size());
      motions_.push_back(m);
      k.waitsForTime = waitForTime != nullptr && waitForTime->count(l.destControlId) != 0;
      if (k.waitsForTime) anyWaitsForTime_ = true;
    }
    links_.push_back(k);
  }
  doubles_.clear();
  doubles_.reserve(model.controlDoubleLinkages.size());
  for (const auto& d : model.controlDoubleLinkages) {
    DoubleLink k;
    k.a = slot(d.firstControlId);
    k.b = slot(d.secondControlId);
    k.dst = slot(d.destControlId);
    if (k.a < 0 || k.b < 0 || k.dst < 0) continue;
    k.link = &d;
    doubles_.push_back(k);
  }
  linkSeen_.assign(links_.size(), kNotLive);
  // Which linkages each control can change: those reading it and those
  // writing it. A pass from moved controls walks these (see propagateMoved).
  singlesBySlot_.assign(vals_.size(), {});
  for (size_t li = 0; li < links_.size(); ++li) {
    const Link& k = links_[li];
    singlesBySlot_[k.src].push_back(static_cast<int32_t>(li));
    if (k.dst != k.src) singlesBySlot_[k.dst].push_back(static_cast<int32_t>(li));
  }
  doublesBySlot_.assign(vals_.size(), {});
  for (size_t di = 0; di < doubles_.size(); ++di) {
    const DoubleLink& k = doubles_[di];
    doublesBySlot_[k.a].push_back(static_cast<int32_t>(di));
    if (k.b != k.a) doublesBySlot_[k.b].push_back(static_cast<int32_t>(di));
    if (k.dst != k.a && k.dst != k.b) doublesBySlot_[k.dst].push_back(static_cast<int32_t>(di));
  }
  // Sized once, so the audio thread never allocates: the moved list and the
  // frontier trade buffers every pass, and the frontier can hold every
  // control plus one entry per linkage that changed.
  singleQueued_.assign(links_.size(), 0);
  doubleQueued_.assign(doubles_.size(), 0);
  singleHeap_.clear();
  singleHeap_.reserve(links_.size());
  doubleHeap_.clear();
  doubleHeap_.reserve(doubles_.size());
  movedFlag_.assign(vals_.size(), 0);
  moved_.clear();
  frontier_.clear();
  const size_t most = vals_.size() + links_.size() + doubles_.size();
  moved_.reserve(most);
  frontier_.reserve(most);
  settled_ = false;
  lastSwitches_.clear();
  dirty_ = true;
  propagate();
}

int ContinuousControlBank::clampToRange(const ContinuousControl& c, int v) const {
  // The loader has already repaired reversed ranges, but this must be safe on
  // a hand-built model too.
  const int lo = std::min(c.minValue, c.maxValue);
  const int hi = std::max(c.minValue, c.maxValue);
  return v < lo ? lo : (v > hi ? hi : v);
}

void ContinuousControlBank::setValue(Id controlId, int value) {
  const auto it = index_.find(controlId);
  if (it == index_.end()) return;
  const int i = it->second;
  const int v = value < lo_[i] ? lo_[i] : (value > hi_[i] ? hi_[i] : value);
  if (vals_[i] != v) {
    vals_[i] = v;
    dirty_ = true;
  }
  // A whole step replacing a reading between two steps changes what the
  // linkages read, though the step may be the same.
  if (!std::isnan(exact_[i])) dirty_ = true;
  exact_[i] = std::nan("");
  flagged_[i] = v;
}

void ContinuousControlBank::setExact(Id controlId, double value, double wakeStep) {
  const auto it = index_.find(controlId);
  if (it == index_.end()) return;
  const int i = it->second;
  const double clamped = std::clamp(value, static_cast<double>(lo_[i]), static_cast<double>(hi_[i]));
  // The nearest step, an exact half rounding down.
  const int step = static_cast<int>(std::ceil(clamped - 0.5));
  const double kept = clamped == static_cast<double>(step) ? std::nan("") : clamped;
  const bool changed = vals_[i] != step;
  // The linkages always read the latest reading. The graph is woken when the
  // step changes, and for a reading that has crept an eighth of a step since
  // it last woke it: a chest sagging and recovering as it is played must not
  // run every linkage of a large organ on every block.
  vals_[i] = step;
  exact_[i] = kept;
  if (changed || std::fabs(clamped - flagged_[i]) >= 1.0 / 8.0) {
    dirty_ = true;
    flagged_[i] = clamped;
  } else if (clamped != flagged_[i] && std::fabs(clamped - flagged_[i]) >= wakeStep) {
    // A finer wake carries the reading along its own linkages only, as a
    // timed linkage's glide does.
    markMoved(i);
    flagged_[i] = clamped;
  }
}

int ContinuousControlBank::value(Id controlId) const {
  const auto it = index_.find(controlId);
  return it == index_.end() ? 0 : vals_[it->second];
}

double ContinuousControlBank::readingOf(Id controlId) const {
  const auto it = index_.find(controlId);
  return it == index_.end() ? 0.0 : reading(it->second);
}

bool ContinuousControlBank::writeLinked(int i, double scaled, bool keepExact) {
  const int next = clampSlot(i, scaled);
  double kept = std::nan("");
  if (keepExact) {
    const double c = std::clamp(scaled, static_cast<double>(lo_[i]), static_cast<double>(hi_[i]));
    if (c != static_cast<double>(next)) kept = c;
  }
  const bool sameExact = std::isnan(kept) ? std::isnan(exact_[i]) : exact_[i] == kept;
  if (vals_[i] == next && sameExact) return false;
  vals_[i] = next;
  exact_[i] = kept;
  return true;
}

double ContinuousControlBank::normalised(Id controlId) const {
  if (model_ == nullptr) return 0.0;
  const auto cit = model_->continuousControls.find(controlId);
  if (cit == model_->continuousControls.end()) return 0.0;
  const ContinuousControl& c = cit->second;
  const int lo = std::min(c.minValue, c.maxValue);
  const int hi = std::max(c.minValue, c.maxValue);
  if (hi <= lo) return 0.0;
  const double t = static_cast<double>(value(controlId) - lo) /
                   static_cast<double>(hi - lo);
  return c.inverted ? 1.0 - t : t;
}

void ContinuousControlBank::propagate(Id pinned,
                                      const std::unordered_set<Id>* engagedSwitches) {
  if (model_ == nullptr) return;
  // Either kind alone is enough to have work to do. Testing only the single
  // linkages skipped every set that combines controls without chaining them.
  const size_t linkCount = links_.size() + doubles_.size();
  if (linkCount == 0) return;

  // Nothing moved and no switch changed: the graph settled last time and
  // would settle to the same values again. This is every block at rest.
  static const std::unordered_set<Id> kNone;
  const std::unordered_set<Id>& switches = engagedSwitches != nullptr ? *engagedSwitches : kNone;
  const bool sameSwitches = switches == lastSwitches_;
  if (!dirty_ && sameSwitches && moved_.empty()) return;
  // Only timed linkages moved their controls since a pass that settled: carry
  // those controls along and leave the rest of the graph alone. A pipe's
  // detune gliding on Bueckeburg is one control among tens of thousands of
  // linkages, and a whole pass for it on every block cost the audio thread
  // more than every other control put together (#811).
  if (!dirty_ && sameSwitches && pinned == 0 && settled_) {
    ++movedPasses_;
    propagateMoved(switches);
    return;
  }
  clearMoved();
  if (!sameSwitches) lastSwitches_ = switches;
  dirty_ = false;

  int pinnedSlot = -1;
  if (pinned != 0)
    if (const auto it = index_.find(pinned); it != index_.end()) pinnedSlot = it->second;

  // One pass per linkage is enough to carry a value along the longest possible
  // acyclic chain; stop early once a pass changes nothing.
  // Capped: real chains are a handful of links long, and a file whose
  // linkages disagree would otherwise cost linkCount squared on every block.
  const size_t maxPasses = std::min<size_t>(linkCount, 64);
  bool changed = true;
  for (size_t pass = 0; pass < maxPasses && changed; ++pass) {
    changed = false;
    for (size_t li = 0; li < links_.size(); ++li)
      if (runSingle(li, switches, pinnedSlot)) changed = true;
    // Two-source linkages settle in the same loop, because a chain routinely
    // runs through both kinds: a slider feeds a single linkage, that feeds a
    // double one, and its answer is what a pipe layer actually reads.
    for (size_t di = 0; di < doubles_.size(); ++di)
      if (runDouble(di, pinnedSlot)) changed = true;
  }
  // A graph still changing at the cap has no settled state to build on.
  settled_ = !changed;
}

bool ContinuousControlBank::runSingle(size_t li, const std::unordered_set<Id>& switches,
                                      int pinnedSlot) {
  const Link& k = links_[li];
  const int source = vals_[k.src];
  // A conditional linkage is a button, not a wire. Nancy hangs her preset
  // Load buttons and her "reset all settings to defaults" off these, and
  // running them whenever they are looked at pins every control they
  // touch to its stored value.
  //
  // The condition has a sense. Reading every one as "while engaged" made
  // both halves of a tremulant pair live at once, and two linkages then
  // overwrote the same control on every pass without ever settling.
  int& seen = linkSeen_[li];
  if (k.condition != 0) {
    const bool on = switches.count(k.condition) != 0;
    if (on != k.whenEngaged) {
      seen = kNotLive;
      // A timed linkage whose condition lapses lets go of its control
      // where it stands; the linkage that takes over moves it from there.
      if (k.motion >= 0) motions_[k.motion].live = false;
      return false;
    }
  }
  if (k.waitsForTime && !timed_) return false;
  // A linkage into a control the player moves carries a change: it fires
  // once at load, when its condition comes on, and when its source moves,
  // and otherwise leaves the control where the player put it. Hill feeds
  // its swell shoe from three drawn twins and from whichever user pedal the
  // expression matrix selects; reasserting every unmoved feeder on every
  // block let the last one written win, and the swell would not close.
  //
  // So does a linkage between twins. Ashton joins five drawn copies of its
  // swell shoe both ways to one hidden pedal; recomputing that pedal from
  // all five on every pass set it to the moved shoe and back to an
  // unmoved copy in turn, the passes never settled, and each swell step
  // cost 30 ms of the audio thread (#166).
  //
  // Any other control has no position of its own and is recomputed every
  // pass. Azzio feeds its tremulant crossfade from constants and from a
  // delay ramp at once, and relies on the constants holding it at rest.
  if (k.carriesChange) {
    if (seen == source) return false;
    seen = source;
  }
  if (k.dst == pinnedSlot) return false; // the player's own move stands

  // A timed linkage only says where its control is going; advance()
  // takes it there. It starts from wherever the control stands when the
  // linkage comes live: Bueckeburg hands a pipe's detune from the
  // coupling level to the detune target as its key goes down, and the
  // pitch glides between the two.
  if (k.motion >= 0 && timed_) {
    Motion& m = motions_[k.motion];
    const double goal = k.link->apply(reading(k.src));
    if (!m.live) {
      m.live = true;
      m.pos = reading(k.dst);
      m.vel = 0.0;
      m.target = std::nan("");
    }
    if (!(m.target == goal)) {
      m.target = goal;
      if (!m.listed) {
        m.listed = true;
        movingList_.push_back(k.motion);
      }
    }
    return false;
  }

  // A reading between two steps carries on between them (#1121): Rotterdam
  // scales a quarter-step pressure difference by 10000 to open a valve, and
  // rounded at the first linkage it was nothing.
  return writeLinked(k.dst, k.link->apply(reading(k.src)), !std::isnan(exact_[k.src]));
}

bool ContinuousControlBank::runDouble(size_t di, int pinnedSlot) {
  const DoubleLink& k = doubles_[di];
  if (k.dst == pinnedSlot) return false;
  const ContinuousControlDoubleLinkage& d = *k.link;
  const double x = reading(k.a) * d.firstCoefficient + d.firstIncrement;
  const double y = reading(k.b) * d.secondCoefficient + d.secondIncrement;
  double combined = 0.0;
  switch (d.operationCode) {
    case 1: combined = x + y; break;
    case 2: combined = x - y; break;
    case 3: combined = x * y; break;
    // A product kept in the controls' own range. The sets renormalise a
    // plain product (3) by giving it a destination coefficient of 1/127;
    // 7 comes with a coefficient of 1 and two 0..127 sources, so it has
    // to land in range by itself. Azzio's Sesquialtera is the one use
    // known: a perspective level times the knob's position, which is a
    // level that opens one rank as the other closes (#285).
    case 7: combined = x * y / 127.0; break;
    default: return false;  // the loader rejected anything else
  }
  return writeLinked(k.dst, combined * d.destCoefficient + d.destIncrement,
                     !std::isnan(exact_[k.a]) || !std::isnan(exact_[k.b]));
}

void ContinuousControlBank::markMoved(int32_t slot) {
  if (movedFlag_[slot]) return;
  movedFlag_[slot] = 1;
  moved_.push_back(slot);
}

void ContinuousControlBank::clearMoved() {
  for (const int32_t s : moved_) movedFlag_[s] = 0;
  moved_.clear();
}

// The full pass restricted to the linkages that can change anything: from a
// settled graph, a linkage changes its destination only when its source or its
// destination moved. Within a pass the linkages run in the full pass's order,
// a change reaching the later ones in the same pass and the earlier ones in the
// next, so the graph settles exactly where the full pass would take it.
void ContinuousControlBank::propagateMoved(const std::unordered_set<Id>& switches) {
  const size_t maxPasses = std::min<size_t>(links_.size() + doubles_.size(), 64);
  const auto later = std::greater<int32_t>();
  bool changed = true;
  for (size_t pass = 0; pass < maxPasses && changed; ++pass) {
    changed = false;
    // This pass's frontier: the controls moved since the last pass.
    frontier_.swap(moved_);
    for (const int32_t s : frontier_) movedFlag_[s] = 0;
    for (const int32_t s : frontier_)
      for (const int32_t li : singlesBySlot_[s])
        if (!singleQueued_[li]) {
          singleQueued_[li] = 1;
          singleHeap_.push_back(li);
          std::push_heap(singleHeap_.begin(), singleHeap_.end(), later);
        }
    while (!singleHeap_.empty()) {
      std::pop_heap(singleHeap_.begin(), singleHeap_.end(), later);
      const int32_t li = singleHeap_.back();
      singleHeap_.pop_back();
      singleQueued_[li] = 0;
      if (!runSingle(static_cast<size_t>(li), switches, -1)) continue;
      changed = true;
      const int32_t dst = links_[li].dst;
      markMoved(dst);
      frontier_.push_back(dst);
      for (const int32_t lj : singlesBySlot_[dst])
        if (lj > li && !singleQueued_[lj]) {
          singleQueued_[lj] = 1;
          singleHeap_.push_back(lj);
          std::push_heap(singleHeap_.begin(), singleHeap_.end(), later);
        }
    }
    for (const int32_t s : frontier_)
      for (const int32_t di : doublesBySlot_[s])
        if (!doubleQueued_[di]) {
          doubleQueued_[di] = 1;
          doubleHeap_.push_back(di);
          std::push_heap(doubleHeap_.begin(), doubleHeap_.end(), later);
        }
    while (!doubleHeap_.empty()) {
      std::pop_heap(doubleHeap_.begin(), doubleHeap_.end(), later);
      const int32_t di = doubleHeap_.back();
      doubleHeap_.pop_back();
      doubleQueued_[di] = 0;
      if (!runDouble(static_cast<size_t>(di), -1)) continue;
      changed = true;
      const int32_t dst = doubles_[di].dst;
      markMoved(dst);
      for (const int32_t dj : doublesBySlot_[dst])
        if (dj > di && !doubleQueued_[dj]) {
          doubleQueued_[dj] = 1;
          doubleHeap_.push_back(dj);
          std::push_heap(doubleHeap_.begin(), doubleHeap_.end(), later);
        }
    }
    frontier_.clear();
  }
  // What the last pass moved has nothing further to reach, or the cap ended
  // the passes and the next propagate starts over from a full one.
  clearMoved();
  settled_ = !changed;
}

void ContinuousControlBank::setTimed(bool on) {
  if (on == timed_) return;
  timed_ = on;
  // Every timed linkage starts from where the settled graph left its control,
  // the next time it fires.
  for (Motion& m : motions_) {
    m.live = false;
    m.listed = false;
  }
  movingList_.clear();
  // What waited for time starts now.
  if (on && anyWaitsForTime_) dirty_ = true;
}

void ContinuousControlBank::writeMotion(Motion& m, bool settled) {
  const int i = m.dst;
  const double lo = lo_[i], hi = hi_[i];
  if (settled) {
    // The value the linkage would have written at once, step for step.
    const double t = m.target;
    int v = static_cast<int>(t < 0.0 ? t - 0.5 : t + 0.5);
    v = v < lo_[i] ? lo_[i] : (v > hi_[i] ? hi_[i] : v);
    m.pos = v;
    m.vel = 0.0;
    if (vals_[i] != v || !std::isnan(exact_[i])) markMoved(i);
    vals_[i] = v;
    exact_[i] = std::nan("");
    flagged_[i] = v;
    return;
  }
  const double p = std::clamp(m.pos, lo, hi);
  const int step = static_cast<int>(std::ceil(p - 0.5));
  const bool changed = vals_[i] != step;
  vals_[i] = step;
  exact_[i] = p;
  // As setExact(): the graph is woken for a new step, or for a reading that
  // has crept an eighth of a step since it last woke it.
  if (changed || std::fabs(p - flagged_[i]) >= 1.0 / 8.0) {
    markMoved(i);
    flagged_[i] = p;
  }
}

void ContinuousControlBank::advance(double seconds) {
  if (!timed_ || movingList_.empty() || !(seconds > 0.0)) return;
  // Close enough to call it there: a sixty-fourth of a step, still.
  constexpr double kNear = 1.0 / 64.0;
  size_t kept = 0;
  for (const int32_t idx : movingList_) {
    Motion& m = motions_[idx];
    if (!m.live) {
      m.listed = false;
      continue;
    }
    const double lo = lo_[m.dst], hi = hi_[m.dst];
    const double goal = std::clamp(m.target, lo, hi);
    bool settled = false;
    if (m.type == 2) {
      // A Willis lag: an even ramp, the whole range of 127 steps in its time
      // (#1121). Read as a lag proportional to the distance left, a timed
      // valve crept the last steps for nine times its time, and the bellows
      // relay of the Rotterdam Transept organ held its outlets shut long
      // after they had filled.
      const double d = goal - m.pos, run = 127.0 * seconds / m.tau;
      m.pos = std::fabs(d) <= run ? goal : m.pos + (d > 0.0 ? run : -run);
      settled = std::fabs(m.pos - goal) < kNear;
    } else {
      // A damped spring, integrated in steps short beside its own period
      // (the damping implicitly, so a heavy one cannot overshoot the
      // integration). Figures too stiff to follow at all act at once: the
      // combination steppers of several sets ride on an accelerating
      // coefficient of 1000 and more, and are meant to be instant.
      const double omega = std::sqrt(m.accel);
      const double sub = std::ceil(omega * seconds / 0.25);
      if (!(sub <= 512.0)) {
        settled = true;
      } else {
        const int n = std::max(1, static_cast<int>(sub));
        const double h = seconds / n;
        for (int s = 0; s < n; ++s) {
          m.vel = (m.vel + m.accel * (goal - m.pos) * h) / (1.0 + m.damping * h);
          m.pos += m.vel * h;
          // The ends of the control's range are walls: a shutter that
          // reaches fully open stops there.
          if (m.pos <= lo) { m.pos = lo; if (m.vel < 0.0) m.vel = 0.0; }
          if (m.pos >= hi) { m.pos = hi; if (m.vel > 0.0) m.vel = 0.0; }
        }
        settled = std::fabs(m.pos - goal) < kNear && std::fabs(m.vel) < 4.0 * kNear;
      }
    }
    writeMotion(m, settled);
    if (settled) m.listed = false;
    else movingList_[kept++] = idx;
  }
  movingList_.resize(kept);
}

double ContinuousControlBank::shutterFor(const Enclosure& e) const {
  if (e.continuousControlId == 0) return 1.0;
  if (model_ == nullptr ||
      model_->continuousControls.count(e.continuousControlId) == 0)
    return 1.0;
  return normalised(e.continuousControlId);
}

} // namespace mp
