#include <iterator>
#include "EventNetwork.h"
#include "../mp_core/Prefetch.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>

namespace mp {

namespace {
constexpr int kNotes = 128;
// Generous, and only a guard: a console cannot reach it in one instant.
constexpr int kMaxSteps = 200000;
// The inertia model: one event per 5 ms, integrated in 1 ms sub-steps.
constexpr double kInertiaTick = 0.005;
constexpr double kInertiaSubStep = 0.001;
constexpr int kInertiaSubSteps = 5;
// Keyboards chain through key actions; a file can loop them.
constexpr int kMaxKeyDepth = 8;
// Willis: the delay to the next one-step move. An even ramp, the whole range
// of 127 steps in msPerStep (as ContinuousControlBank has it since #1121).
double willisDelay(double msPerStep) {
  return msPerStep / 127.0 / 1000.0;
}
// No condition, and a condition naming a switch the organ does not declare
// (read as disengaged, as SwitchNetwork reads it).
constexpr int32_t kNoCondition = -1, kUnknownSwitch = -2;

template <typename Map>
std::vector<Id> sortedIds(const Map& m) {
  std::vector<Id> ids;
  ids.reserve(m.size());
  for (const auto& kv : m) ids.push_back(kv.first);
  std::sort(ids.begin(), ids.end());
  return ids;
}
}  // namespace

void EventNetwork::Csr::build(size_t owners, const std::vector<std::pair<int32_t, int32_t>>& pairs) {
  start.assign(owners + 1, 0);
  for (const auto& p : pairs) ++start[static_cast<size_t>(p.first) + 1];
  for (size_t i = 0; i < owners; ++i) start[i + 1] += start[i];
  items.assign(pairs.size(), 0);
  std::vector<int32_t> fill(start.begin(), start.end() - 1);
  for (const auto& p : pairs) items[static_cast<size_t>(fill[static_cast<size_t>(p.first)]++)] = p.second;
}

EventNetwork::EventNetwork() {
  linksByCondition_.build(0, {});
  inputsBySwitch_.build(0, {});
  inputSwitchesByNote_.build(0, {});
  wiresBySource_.build(0, {});
  wiresByDest_.build(0, {});
  wiresByCondition_.build(0, {});
  linksBySource_.build(0, {});
  doublesByControl_.build(0, {});
  stageRowsByControl_.build(0, {});
  actionsByKeyboard_.build(0, {});
  programByKeyboard_.build(0, {});
  stopRanksByDivision_.build(0, {});
  pipesByPallet_.build(0, {});
}

// ---------------------------------------------------------------- the queue

void EventNetwork::push(double time, Ev kind, int32_t target, int32_t value, double order) {
  if (queue_.size() >= queueCap_) {
    ++dropped_;
    return;
  }
  queue_.push_back({time, seq_++, kind, target, value, order});
  std::push_heap(queue_.begin(), queue_.end(), Later{});
}

void EventNetwork::run(double until) {
  int steps = 0;
  for (;;) {
    // The keys and pipes settle when an instant is over: everything due at
    // this time has run, so a pallet opened and shut in one instant never
    // sounds.
    if (soundDirty_ && (queue_.empty() || queue_.front().time > now_)) {
      if (++steps > kMaxSteps) break;
      settleSounding();
      continue;
    }
    if (queue_.empty() || queue_.front().time > until) break;
    if (++steps > kMaxSteps) {
      ranAway_ = true;
      queue_.clear();
      break;
    }
    std::pop_heap(queue_.begin(), queue_.end(), Later{});
    const Event e = queue_.back();
    queue_.pop_back();
    if (e.time > now_) now_ = e.time;
    handle(e);
  }
  if (until > now_) now_ = until;
}

void EventNetwork::handle(const Event& e) {
  switch (e.kind) {
    case Ev::SetSwitch: {
      const bool want = e.value != 0;
      if ((on_[static_cast<size_t>(e.target)] != 0) == want) return;
      if (want && heldOff_[static_cast<size_t>(e.target)] != 0) return;
      applySwitch(e.target, want);
      return;
    }
    case Ev::ToggleSwitch: {
      const bool want = on_[static_cast<size_t>(e.target)] == 0;
      if (want && heldOff_[static_cast<size_t>(e.target)] != 0) return;
      applySwitch(e.target, want);
      return;
    }
    case Ev::EvalLink: evalLink(e.target); return;
    case Ev::EvalDouble: evalDouble(e.target); return;
    case Ev::WillisStep: willisStep(e.target); return;
    case Ev::InertiaTick: inertiaTick(e.target); return;
    case Ev::Extremes: settleExtremes(e.target, e.value); return;
    case Ev::LandLink: {
      const Link& k = links_[static_cast<size_t>(e.target)];
      if (linkLive(e.target)) writeControl(k.dst, k.target);
      return;
    }
  }
}

// ---------------------------------------------------------------- switches

int32_t EventNetwork::switchSlot(Id id) const {
  const auto it = switchSlot_.find(id);
  return it == switchSlot_.end() ? -1 : it->second;
}

bool EventNetwork::engaged(Id switchId) const {
  const int32_t s = switchSlot(switchId);
  return s >= 0 && on_[static_cast<size_t>(s)] != 0;
}

void EventNetwork::resetSwitches(const OrganModel& model) {
  model_ = &model;
  now_ = 0.0;
  seq_ = 0;
  queue_.clear();
  dropped_ = 0;
  ranAway_ = false;
  soundDirty_ = false;
  recording_ = false;
  changes_.clear();
  engagedSet_.clear();

  // Switches, by id so that everything built from them has a stable order:
  // the declared ones, and those an organ only names (a key, a division's
  // input, a link's ends, a pallet), which SwitchNetwork moves as any other.
  std::vector<Id> ids = sortedIds(model.switches);
  {
    std::vector<Id> named;
    for (const auto& kv : model.keyboardKeys) named.push_back(kv.first);
    for (const DivisionInput& in : model.divisionInputs) named.push_back(in.switchId);
    for (const SwitchLinkage& l : model.switchLinkages) {
      named.push_back(l.sourceSwitchId);
      named.push_back(l.destSwitchId);
    }
    for (const auto& kv : model.ranks)
      for (const auto& pipe : kv.second.pipes) named.push_back(pipe.palletSwitchId);
    for (const auto& kv : model.stops) named.push_back(kv.second.controllingSwitchId);
    std::sort(named.begin(), named.end());
    named.erase(std::unique(named.begin(), named.end()), named.end());
    std::vector<Id> all;
    all.reserve(ids.size() + named.size());
    std::set_union(ids.begin(), ids.end(), named.begin(), named.end(), std::back_inserter(all));
    all.erase(std::remove(all.begin(), all.end(), Id{0}), all.end());
    ids = std::move(all);
  }
  const size_t n = ids.size();
  switchSlot_.clear();
  switchSlot_.reserve(n);
  switchId_ = ids;
  for (size_t i = 0; i < n; ++i) switchSlot_.emplace(ids[i], static_cast<int32_t>(i));
  on_.assign(n, 0);
  heldOff_.assign(n, 0);
  soundSwitch_.assign(n, 0);
  groupOf_.assign(n, -1);
  groups_.clear();
  for (const auto& g : model.exclusiveGroups) {
    std::vector<int32_t> members;
    for (Id id : g)
      if (const int32_t s = switchSlot(id); s >= 0) members.push_back(s);
    for (int32_t s : members) groupOf_[static_cast<size_t>(s)] = static_cast<int32_t>(groups_.size());
    groups_.push_back(std::move(members));
  }
  auto condSlot = [this](Id id) {
    if (id == 0) return kNoCondition;
    const int32_t s = switchSlot(id);
    return s >= 0 ? s : kUnknownSwitch;
  };

  // Wires.
  wires_.clear();
  std::vector<std::pair<int32_t, int32_t>> bySrc, byCond, byDst;
  for (const SwitchLinkage& l : model.switchLinkages) {
    Wire w;
    w.src = switchSlot(l.sourceSwitchId);
    w.dst = switchSlot(l.destSwitchId);
    if (w.src < 0 || w.dst < 0) continue;
    w.cond = condSlot(l.conditionSwitchId);
    w.srcWhen = l.sourceWhenEngaged;
    w.condWhen = l.conditionWhenEngaged;
    w.engage = static_cast<uint8_t>(l.engageAction);
    w.disengage = static_cast<uint8_t>(l.disengageAction);
    if (const auto d = model.switches.find(l.destSwitchId); d != model.switches.end()) w.dstLatching = d->second.latching;
    const auto wi = static_cast<int32_t>(wires_.size());
    bySrc.emplace_back(w.src, wi);
    byDst.emplace_back(w.dst, wi);
    // ReevaluateIfCondSwitchChangesState: with N the condition is read only
    // when the source moves, so the condition switch does not re-judge it.
    if (w.cond >= 0 && l.reevaluateOnCondition) byCond.emplace_back(w.cond, wi);
    wires_.push_back(w);
  }
  wiresBySource_.build(n, bySrc);
  wiresByDest_.build(n, byDst);
  wiresByCondition_.build(n, byCond);
  fired_.assign(wires_.size(), 0);
  linksByCondition_.build(n, {});

  // Keyboards and their key switches.
  const std::vector<Id> kbs = sortedIds(model.keyboards);
  keyboardSlot_.clear();
  for (size_t i = 0; i < kbs.size(); ++i) keyboardSlot_.emplace(kbs[i], static_cast<int32_t>(i));
  keySwitch_.assign(kbs.size() * kNotes, -1);
  for (const Id sw : sortedIds(model.keyboardKeys)) {
    const KeyboardKeyRef& k = model.keyboardKeys.at(sw);
    const auto kb = keyboardSlot_.find(k.keyboardId);
    const int32_t s = switchSlot(sw);
    if (kb == keyboardSlot_.end() || s < 0 || k.midiNote < 0 || k.midiNote >= kNotes) continue;
    keySwitch_[static_cast<size_t>(kb->second) * kNotes + static_cast<size_t>(k.midiNote)] = s;
  }
  keyHeld_.assign(kbs.size() * kNotes, 0);
  keyTouched_.assign(kbs.size() * kNotes, 0);
  touchedKeys_.clear();
  keyExtreme_.assign(kbs.size() * kNotes, 0);
  extremeGen_.assign(kbs.size(), 0);
  hasExtremes_ = false;
  keyDown_.assign(kbs.size() * kNotes, 0);
  keyDownNext_.assign(kbs.size() * kNotes, 0);

  // Divisions.
  const std::vector<Id> divs = sortedIds(model.divisions);
  divisionSlot_.clear();
  divisionId_ = divs;
  for (size_t i = 0; i < divs.size(); ++i) divisionSlot_.emplace(divs[i], static_cast<int32_t>(i));
  divInput_.assign(divs.size() * kNotes, 0);
  divNote_.assign(divs.size() * kNotes, 0);
  divNoteNext_.assign(divs.size() * kNotes, 0);

  // Key actions: keys only (ActionTypeCode 1), from a keyboard.
  actions_.clear();
  std::vector<std::pair<int32_t, int32_t>> byKb;
  for (const KeyAction& a : model.keyActions) {
    // Keys (1), and the bass (2) and melody (3) actions, which carry only the
    // lowest or the highest key held. Pizzicato, reiteration and the rest:
    // not modelled.
    if (a.actionType < 1 || a.actionType > 3) continue;
    const auto src = keyboardSlot_.find(static_cast<Id>(a.sourceKeyboard));
    if (src == keyboardSlot_.end()) continue;
    Action x;
    if (a.destIsKeyboard) {
      const auto d = keyboardSlot_.find(static_cast<Id>(a.destKeyboard));
      if (d == keyboardSlot_.end()) continue;
      x.destKb = d->second;
    } else {
      const auto d = divisionSlot_.find(static_cast<Id>(a.destDivision));
      if (d == divisionSlot_.end()) continue;
      x.destDiv = d->second;
    }
    x.cond = condSlot(a.conditionSwitchId);
    x.condWhen = a.conditionWhenEngaged;
    x.first = a.firstSourceNote;
    x.num = a.numKeys;
    x.inc = a.midiIncrement;
    x.type = a.actionType;
    hasExtremes_ = hasExtremes_ || x.type == 2 || x.type == 3;
    if (x.cond >= 0) soundSwitch_[static_cast<size_t>(x.cond)] = 1;
    byKb.emplace_back(src->second, static_cast<int32_t>(actions_.size()));
    actions_.push_back(x);
  }
  // A keyboard no key action leaves and no key switch of its own plays the
  // division the organ names as its own, as Classic plays it.
  {
    std::vector<uint8_t> hasAction(kbs.size(), 0);
    for (const auto& [kb, a] : byKb) hasAction[static_cast<size_t>(kb)] = 1;
    for (const auto& kv : model.keyboardKeys)
      if (const auto k = keyboardSlot_.find(kv.second.keyboardId); k != keyboardSlot_.end())
        hasAction[static_cast<size_t>(k->second)] = 1;
    for (size_t i = 0; i < kbs.size(); ++i) {
      if (hasAction[i] != 0) continue;
      const auto kb = model.keyboards.find(kbs[i]);
      if (kb == model.keyboards.end() || kb->second.primaryDivisionHint == 0) continue;
      const auto d = divisionSlot_.find(kb->second.primaryDivisionHint);
      if (d == divisionSlot_.end()) continue;
      Action x;
      x.destDiv = d->second;
      x.cond = kNoCondition;
      x.first = 0;
      x.num = 0;
      x.inc = 0;
      x.type = 1;
      byKb.emplace_back(static_cast<int32_t>(i), static_cast<int32_t>(actions_.size()));
      actions_.push_back(x);
    }
  }
  actionsByKeyboard_.build(kbs.size(), byKb);
  programCouplers_.clear();
  programByKeyboard_.build(kbs.size(), {});

  // Division inputs.
  inputs_.clear();
  std::vector<std::pair<int32_t, int32_t>> bySwitch;
  for (const DivisionInput& in : model.divisionInputs) {
    const auto d = divisionSlot_.find(in.divisionId);
    const int32_t s = switchSlot(in.switchId);
    if (d == divisionSlot_.end() || s < 0 || in.midiNote < 0 || in.midiNote >= kNotes) continue;
    bySwitch.emplace_back(s, static_cast<int32_t>(inputs_.size()));
    inputs_.emplace_back(d->second, in.midiNote);
  }
  inputsBySwitch_.build(n, bySwitch);
  // And by the division note they play, for the other direction: a note the
  // keys reach closes its input switch (Sherborne, #1228).
  std::vector<std::pair<int32_t, int32_t>> byNote;
  for (const auto& [s, i] : bySwitch)
    byNote.emplace_back(inputs_[static_cast<size_t>(i)].first * kNotes + inputs_[static_cast<size_t>(i)].second, s);
  inputSwitchesByNote_.build(divs.size() * kNotes, byNote);
  divKeyed_.assign(divs.size() * kNotes, 0);
  divKeyedNext_.assign(divs.size() * kNotes, 0);

  // Ranks and pipes.
  const std::vector<Id> ranks = sortedIds(model.ranks);
  rankSlot_.clear();
  for (size_t i = 0; i < ranks.size(); ++i) rankSlot_.emplace(ranks[i], static_cast<int32_t>(i));
  rankPipeAt_.assign(ranks.size() * kNotes, -1);
  pipes_.clear();
  pipeHasPallet_.clear();
  std::vector<std::pair<int32_t, int32_t>> byPallet;
  for (size_t r = 0; r < ranks.size(); ++r) {
    for (const Pipe& p : model.ranks.at(ranks[r]).pipes) {
      const auto pi = static_cast<int32_t>(pipes_.size());
      const int32_t pallet = p.palletSwitchId != 0 ? switchSlot(p.palletSwitchId) : -1;
      pipes_.push_back(PipeName{&p, ranks[r], p.pipeId});
      pipeHasPallet_.push_back(p.palletSwitchId != 0 ? 1 : 0);
      if (pallet >= 0) {
        byPallet.emplace_back(pallet, pi);
        soundSwitch_[static_cast<size_t>(pallet)] = 1;
      }
      if (p.midiNote >= 0 && p.midiNote < kNotes) {
        int32_t& at = rankPipeAt_[r * kNotes + static_cast<size_t>(p.midiNote)];
        if (at < 0) at = pi;
      }
    }
  }
  pipesByPallet_.build(n, byPallet);
  palletSwitches_.clear();
  for (int32_t s = 0; s < static_cast<int32_t>(n); ++s)
    if (pipesByPallet_.begin(s) != pipesByPallet_.end(s)) palletSwitches_.push_back(s);
  pipeOn_.assign(pipes_.size(), 0);
  pipeNext_.assign(pipes_.size(), 0);
  onList_.clear();
  onList_.reserve(pipes_.size());
  nextList_.clear();
  nextList_.reserve(pipes_.size());

  // Stops: each StopRank row the keys hold, under the stop's switch.
  stopRanks_.clear();
  std::vector<std::pair<int32_t, int32_t>> byDiv;
  for (const Id stopId : sortedIds(model.stops)) {
    const Stop& stop = model.stops.at(stopId);
    const auto d = divisionSlot_.find(stop.divisionId);
    if (d == divisionSlot_.end()) continue;
    const int32_t sw = stop.controllingSwitchId != 0 ? switchSlot(stop.controllingSwitchId) : -1;
    if (sw < 0) continue;  // a stop with no switch is never drawn
    soundSwitch_[static_cast<size_t>(sw)] = 1;
    for (const StopRankEntry& e : stop.ranks) {
      if (e.isActionNoise() || e.actionType != StopRankEntry::kKeys) continue;
      const auto r = rankSlot_.find(e.rankId);
      if (r == rankSlot_.end()) continue;
      StopRankRef ref;
      ref.stopSwitch = sw;
      ref.rank = r->second;
      if (e.alternateRankId != 0 && e.alternateSwitchId != 0) {
        const auto alt = rankSlot_.find(e.alternateRankId);
        ref.altRank = alt == rankSlot_.end() ? -1 : alt->second;
        ref.altSwitch = switchSlot(e.alternateSwitchId);
        if (ref.altSwitch >= 0) soundSwitch_[static_cast<size_t>(ref.altSwitch)] = 1;
      }
      ref.first = e.firstMappedDivisionNote;
      ref.num = e.numMappedNotes;
      ref.inc = e.midiIncrement;
      byDiv.emplace_back(d->second, static_cast<int32_t>(stopRanks_.size()));
      stopRanks_.push_back(ref);
    }
  }
  stopRanksByDivision_.build(divs.size(), byDiv);

  queueCap_ = std::max<size_t>(65536, 8 * (wires_.size() + model.controlLinkages.size()));
  queue_.reserve(queueCap_);
  engagedSet_.reserve(n);
  moved_.clear();
  moved_.reserve(1024);
  allMoved_ = true;
  changes_.reserve(4096);

  // The organ's defaults, then (NetworkRules::loadSettle) every wire judged
  // once against them: a wire that fires asserts its engage action; one that
  // does not fire asserts its disengage action only when that engages (an
  // inverting 7/4 wire holding its destination on).
  // The defaults are the starting state, not moves: no wire sees an edge.
  for (size_t i = 0; i < n; ++i) {
    if (const auto sw = model.switches.find(ids[i]); sw == model.switches.end() || !sw->second.defaultEngaged) continue;
    on_[i] = 1;
    engagedSet_.insert(ids[i]);
    const auto s = static_cast<int32_t>(i);
    for (const int32_t* in = inputsBySwitch_.begin(s); in != inputsBySwitch_.end(s); ++in) {
      const auto& [div, note] = inputs_[static_cast<size_t>(*in)];
      ++divInput_[static_cast<size_t>(div) * kNotes + static_cast<size_t>(note)];
    }
    soundDirty_ = true;
  }
  for (size_t w = 0; w < wires_.size(); ++w) {
    const Wire& x = wires_[w];
    const bool f = fires(static_cast<int32_t>(w));
    fired_[w] = f ? 1 : 0;
    // NetworkRules::loadSettle; a toggle never: loading is not a press.
    if (x.engage == 3 || !rules_.loadSettle) continue;
    if (!f) {
      if (engages(x.disengage)) push(now_, Ev::SetSwitch, x.dst, 1);
      continue;
    }
    if (engages(x.engage)) push(now_, Ev::SetSwitch, x.dst, 1);
    else if (disengages(x.engage)) push(now_, Ev::SetSwitch, x.dst, 0);
  }
  run(now_);
  changes_.clear();
}

bool EventNetwork::fires(int32_t w) const {
  const Wire& x = wires_[static_cast<size_t>(w)];
  if ((on_[static_cast<size_t>(x.src)] != 0) != x.srcWhen) return false;
  if (x.cond == kNoCondition) return true;
  const bool c = x.cond >= 0 && on_[static_cast<size_t>(x.cond)] != 0;
  return c == x.condWhen;
}

bool EventNetwork::heldByAnother(int32_t w) const {
  const int32_t dst = wires_[static_cast<size_t>(w)].dst;
  for (const int32_t* o = wiresByDest_.begin(dst); o != wiresByDest_.end(dst); ++o) {
    const Wire& y = wires_[static_cast<size_t>(*o)];
    if (*o != w && y.engage == 1 && y.disengage == 2 && fired_[static_cast<size_t>(*o)] != 0) return true;
  }
  return false;
}

bool EventNetwork::wiredHold(int32_t s) const {
  for (const int32_t* o = wiresByDest_.begin(s); o != wiresByDest_.end(s); ++o) {
    const Wire& y = wires_[static_cast<size_t>(*o)];
    if (y.engage == 1 && y.disengage == 2 && fired_[static_cast<size_t>(*o)] != 0) return true;
  }
  return false;
}

bool EventNetwork::keyedInput(int32_t s) const {
  for (const int32_t* in = inputsBySwitch_.begin(s); in != inputsBySwitch_.end(s); ++in) {
    const auto& [div, note] = inputs_[static_cast<size_t>(*in)];
    if (divKeyed_[static_cast<size_t>(div) * kNotes + static_cast<size_t>(note)] != 0) return true;
  }
  return false;
}

void EventNetwork::judgeWire(int32_t w) {
  const bool now = fires(w);
  if (now == (fired_[static_cast<size_t>(w)] != 0)) return;
  fired_[static_cast<size_t>(w)] = now ? 1 : 0;
  const Wire& x = wires_[static_cast<size_t>(w)];
  if (x.engage == 3) {
    if (now) push(now_, Ev::ToggleSwitch, x.dst);
    return;
  }
  const int code = now ? x.engage : x.disengage;
  // NetworkRules::code7Momentary: a wire stopping with a 7 releases a
  // momentary destination and leaves a latching one where it is.
  if (!now && code == 7 && rules_.code7Momentary && x.dstLatching) return;
  // NetworkRules::sharedHold: a plain wire letting go leaves a momentary
  // destination that another plain wire still holds in.
  // The same for a division input switch that a key action still reaches:
  // a coupled keyboard holds it in while the keyboard wired to it lets go.
  if (!now && x.engage == 1 && code == 2 && rules_.sharedHold && !x.dstLatching &&
      (heldByAnother(w) || keyedInput(x.dst)))
    return;
  if (engages(code)) push(now_, Ev::SetSwitch, x.dst, 1);
  else if (disengages(code)) push(now_, Ev::SetSwitch, x.dst, 0);
}

void EventNetwork::applySwitch(int32_t s, bool on) {
  const auto i = static_cast<size_t>(s);
  on_[i] = on ? 1 : 0;
  if (on) engagedSet_.insert(switchId_[i]);
  else engagedSet_.erase(switchId_[i]);
  if (moved_.size() < moved_.capacity()) moved_.push_back(s);
  else allMoved_ = true;
  if (recording_) changes_.emplace_back(switchId_[i], on);
  if (listener_ != nullptr) listener_->switchMoved(switchId_[i], on, now_);

  if (on && groupOf_[i] >= 0)
    for (int32_t other : groups_[static_cast<size_t>(groupOf_[i])])
      if (other != s && on_[static_cast<size_t>(other)] != 0) push(now_, Ev::SetSwitch, other, 0);

  for (const int32_t* w = wiresBySource_.begin(s); w != wiresBySource_.end(s); ++w) judgeWire(*w);
  for (const int32_t* w = wiresByCondition_.begin(s); w != wiresByCondition_.end(s); ++w) judgeWire(*w);
  for (const int32_t* l = linksByCondition_.begin(s); l != linksByCondition_.end(s); ++l)
    push(now_, Ev::EvalLink, *l);
  for (const int32_t* in = inputsBySwitch_.begin(s); in != inputsBySwitch_.end(s); ++in) {
    const auto& [div, note] = inputs_[static_cast<size_t>(*in)];
    uint16_t& count = divInput_[static_cast<size_t>(div) * kNotes + static_cast<size_t>(note)];
    if (on) ++count;
    else if (count > 0) --count;
    soundDirty_ = true;
  }
  if (soundSwitch_[i] != 0) soundDirty_ = true;
}

bool EventNetwork::takeMoved(std::vector<Id>& moved) {
  const bool told = !allMoved_ && moved.capacity() - moved.size() >= moved_.size();
  if (told)
    for (const int32_t s : moved_) moved.push_back(switchId_[static_cast<size_t>(s)]);
  moved_.clear();
  allMoved_ = false;
  return told;
}

void EventNetwork::set(Id switchId, bool engaged) {
  changes_.clear();
  ranAway_ = false;
  const int32_t s = switchSlot(switchId);
  if (s < 0) return;
  recording_ = true;
  push(now_, Ev::SetSwitch, s, engaged ? 1 : 0);
  run(now_);
  recording_ = false;
}

void EventNetwork::holdOff(std::unordered_set<Id> switches) {
  std::fill(heldOff_.begin(), heldOff_.end(), 0);
  changes_.clear();
  ranAway_ = false;
  recording_ = true;
  for (Id id : switches)
    if (const int32_t s = switchSlot(id); s >= 0) {
      heldOff_[static_cast<size_t>(s)] = 1;
      if (on_[static_cast<size_t>(s)] != 0) push(now_, Ev::SetSwitch, s, 0);
    }
  run(now_);
  recording_ = false;
}

// ---------------------------------------------------------------- controls

int32_t EventNetwork::controlSlot(Id id) const {
  const auto it = controlSlot_.find(id);
  return it == controlSlot_.end() ? -1 : it->second;
}

void EventNetwork::resetControls(const OrganModel& model, const std::unordered_set<Id>* waitForTime) {
  model_ = &model;
  // NetworkRules::timedStart: timed linkages run in time from the load.
  timed_ = rules_.timedStart;
  inertiaTimed_ = false;
  movingCount_ = 0;
  const std::vector<Id> ids = sortedIds(model.continuousControls);
  const size_t n = ids.size();
  controlSlot_.clear();
  controlSlot_.reserve(n);
  controlId_ = ids;
  lo_.assign(n, 0);
  hi_.assign(n, 127);
  val_.assign(n, 0);
  reading_.assign(n, 0.0);
  woken_.assign(n, 0.0);
  inverted_.assign(n, 0);
  for (size_t i = 0; i < n; ++i) {
    const ContinuousControl& c = model.continuousControls.at(ids[i]);
    controlSlot_.emplace(ids[i], static_cast<int32_t>(i));
    lo_[i] = std::min(c.minValue, c.maxValue);
    hi_[i] = std::max(c.minValue, c.maxValue);
    val_[i] = std::clamp(c.defaultValue, lo_[i], hi_[i]);
    reading_[i] = woken_[i] = val_[i];
    inverted_[i] = c.inverted ? 1 : 0;
  }

  links_.clear();
  std::vector<std::pair<int32_t, int32_t>> bySrc, byCond;
  for (const ContinuousControlLinkage& l : model.controlLinkages) {
    Link k;
    k.src = controlSlot(l.sourceControlId);
    k.dst = controlSlot(l.destControlId);
    if (k.src < 0 || k.dst < 0) continue;
    if (l.conditionSwitchId != 0) {
      const int32_t s = switchSlot(l.conditionSwitchId);
      k.cond = s >= 0 ? s : kUnknownSwitch;
    }
    k.condWhen = l.conditionWhenEngaged;
    k.invert = l.invert;
    k.increment = l.increment;
    k.coefficient = l.coefficient;
    k.type = l.linkType;
    k.msPerStep = l.willisMsPerStep;
    k.accel = l.inertiaAccel;
    k.damping = l.inertiaDamping;
    k.waitsForTime = waitForTime != nullptr && waitForTime->count(l.destControlId) != 0 && k.isTimed();
    const auto li = static_cast<int32_t>(links_.size());
    bySrc.emplace_back(k.src, li);
    if (k.cond >= 0) byCond.emplace_back(k.cond, li);
    links_.push_back(k);
  }
  linksBySource_.build(n, bySrc);
  linksByCondition_.build(switchId_.size(), byCond);

  doubles_.clear();
  std::vector<std::pair<int32_t, int32_t>> byControl;
  for (const ContinuousControlDoubleLinkage& d : model.controlDoubleLinkages) {
    Double k;
    k.a = controlSlot(d.firstControlId);
    k.b = controlSlot(d.secondControlId);
    k.dst = controlSlot(d.destControlId);
    if (k.a < 0 || k.b < 0 || k.dst < 0) continue;
    k.op = d.operationCode;
    k.ac = d.firstCoefficient;
    k.ai = d.firstIncrement;
    k.bc = d.secondCoefficient;
    k.bi = d.secondIncrement;
    k.dc = d.destCoefficient;
    k.di = d.destIncrement;
    const auto di = static_cast<int32_t>(doubles_.size());
    byControl.emplace_back(k.a, di);
    if (k.b != k.a) byControl.emplace_back(k.b, di);
    doubles_.push_back(k);
  }
  doublesByControl_.build(n, byControl);

  // Stage rows, per control, in threshold order.
  stageRows_.clear();
  std::unordered_set<Id> pistons;
  for (const auto& [id, combination] : model.combinations) {
    (void)id;
    if (combination.activatingSwitchId != 0) pistons.insert(combination.activatingSwitchId);
  }
  std::vector<std::pair<int32_t, StageRow>> rows;
  for (const ContinuousControlStageSwitch& r : model.controlStageSwitches) {
    const int32_t c = controlSlot(r.controlId);
    const int32_t s = switchSlot(r.controlledSwitchId);
    if (c < 0 || s < 0) continue;
    rows.push_back({c, {r.value, s, r.engageWhenIncreasing, r.engageWhenDecreasing, r.disengageWhenIncreasing,
                        r.disengageWhenDecreasing, pistons.count(r.controlledSwitchId) != 0}});
  }
  std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
    return a.first != b.first ? a.first < b.first : a.second.value < b.second.value;
  });
  std::vector<std::pair<int32_t, int32_t>> byStage;
  for (const auto& [c, row] : rows) {
    byStage.emplace_back(c, static_cast<int32_t>(stageRows_.size()));
    stageRows_.push_back(row);
  }
  stageRowsByControl_.build(n, byStage);

  queueCap_ = std::max(queueCap_, 8 * (wires_.size() + links_.size()));
  queue_.reserve(queueCap_);

  // Settle once: every linkage judged against the defaults and the switches,
  // at once, since nothing is timed yet. Loading crosses no stage rows.
  const bool stages = drivesStages_;
  drivesStages_ = false;
  for (size_t l = 0; l < links_.size(); ++l) push(now_, Ev::EvalLink, static_cast<int32_t>(l));
  for (size_t d = 0; d < doubles_.size(); ++d) push(now_, Ev::EvalDouble, static_cast<int32_t>(d));
  run(now_);
  drivesStages_ = stages;
}

bool EventNetwork::linkLive(int32_t l) const {
  const Link& k = links_[static_cast<size_t>(l)];
  if (k.cond == kNoCondition) return true;
  const bool c = k.cond >= 0 && on_[static_cast<size_t>(k.cond)] != 0;
  return c == k.condWhen;
}

void EventNetwork::writeControl(int32_t c, double reading, double wakeStep) {
  const auto i = static_cast<size_t>(c);
  const double r = std::clamp(reading, static_cast<double>(lo_[i]), static_cast<double>(hi_[i]));
  const int v = std::clamp(static_cast<int>(std::lround(r)), lo_[i], hi_[i]);
  const int was = val_[i];
  if (v == was && r == reading_[i]) return;
  val_[i] = v;
  reading_[i] = r;
  if (v != was) {
    if (listener_ != nullptr) listener_->controlMoved(controlId_[i], v, now_);
    if (drivesStages_) fireStageRows(c, was, v);
  }
  if (v == was && std::abs(r - woken_[i]) < wakeStep) return;
  woken_[i] = r;
  for (const int32_t* l = linksBySource_.begin(c); l != linksBySource_.end(c); ++l) push(now_, Ev::EvalLink, *l);
  for (const int32_t* d = doublesByControl_.begin(c); d != doublesByControl_.end(c); ++d)
    push(now_, Ev::EvalDouble, *d);
}

void EventNetwork::evalLink(int32_t l) {
  if (!linkLive(l)) return;
  Link& k = links_[static_cast<size_t>(l)];
  const double s = reading_[static_cast<size_t>(k.src)];
  const double target = ((k.invert ? 127.0 - s : s) + k.increment) * k.coefficient;
  if (k.isTimed()) {
    if (!(k.type == 2 ? timed_ : inertiaTimed_)) {
      if (k.waitsForTime) return;
      // NetworkRules::rampOrder: settled at once, but landing after this
      // instant's other events, in the order of the ramps' own times.
      if (rules_.rampOrder) {
        k.target = target;
        const double ramp = k.type == 2 ? k.msPerStep : 1000.0 / std::sqrt(k.accel);
        push(now_, Ev::LandLink, l, 0, ramp);
        return;
      }
    } else {
      k.target = target;
      if (!k.scheduled) {
        k.pos = reading_[static_cast<size_t>(k.dst)];
        k.vel = 0.0;
        if (k.pos == target) return;
        k.scheduled = true;
        ++movingCount_;
        if (k.type == 2) push(now_ + willisDelay(k.msPerStep), Ev::WillisStep, l);
        else push(now_ + kInertiaTick, Ev::InertiaTick, l);
      }
      return;
    }
  }
  writeControl(k.dst, target);
}

// Willis: an even ramp toward where the source last sent it, the whole range
// of 127 steps in msPerStep, one event per step. Read as its field name has
// it (one step per msPerStep with one step left, faster with more), the
// Sherborne trace opened its pipe delays four times late and the first key
// sounded nothing; ContinuousControlBank came to the even ramp on Rotterdam's
// bellows (#1121).
void EventNetwork::willisStep(int32_t l) {
  Link& k = links_[static_cast<size_t>(l)];
  k.scheduled = false;
  --movingCount_;
  if (!linkLive(l)) return;
  const double goal = std::clamp(k.target, static_cast<double>(lo_[static_cast<size_t>(k.dst)]),
                                 static_cast<double>(hi_[static_cast<size_t>(k.dst)]));
  const double left = goal - k.pos;
  k.pos = std::abs(left) <= 1.0 ? goal : k.pos + (left > 0 ? 1.0 : -1.0);
  writeControl(k.dst, k.pos);
  if (k.pos != goal) {
    k.scheduled = true;
    ++movingCount_;
    push(now_ + willisDelay(k.msPerStep), Ev::WillisStep, l);
  }
}

// Inertia: a mass pulled toward the target by accel per step left, damped
// per second. One event every kInertiaTick, integrated inside it in 1 ms
// sub-steps (semi-implicit Euler), until it comes to rest: within a
// hundredth of a step and nearly still. A link too stiff for a 1 ms step
// (sqrt(accel) or damping above 1000 per second) arrives at once: that is
// numerics, not a rule.
void EventNetwork::inertiaTick(int32_t l) {
  Link& k = links_[static_cast<size_t>(l)];
  k.scheduled = false;
  --movingCount_;
  if (!linkLive(l)) return;
  bool rest = std::sqrt(k.accel) * kInertiaSubStep > 1.0 || k.damping * kInertiaSubStep > 1.0;
  const double lo = lo_[static_cast<size_t>(k.dst)], hi = hi_[static_cast<size_t>(k.dst)];
  const double goal = std::clamp(k.target, lo, hi);
  for (int i = 0; i < kInertiaSubSteps && !rest; ++i) {
    // Damping taken implicitly, so a heavy one cannot overshoot the step.
    k.vel = (k.vel + k.accel * (goal - k.pos) * kInertiaSubStep) / (1.0 + k.damping * kInertiaSubStep);
    k.pos += k.vel * kInertiaSubStep;
    // The ends of the control's range are walls: a shutter that reaches
    // fully open stops there, and does not ring back through its range.
    if (k.pos <= lo) {
      k.pos = lo;
      if (k.vel < 0.0) k.vel = 0.0;
    }
    if (k.pos >= hi) {
      k.pos = hi;
      if (k.vel > 0.0) k.vel = 0.0;
    }
    rest = std::abs(goal - k.pos) < 1e-2 && std::abs(k.vel) < 5e-2;
  }
  if (rest) {
    k.pos = goal;
    k.vel = 0.0;
  }
  writeControl(k.dst, k.pos);
  if (!rest) {
    k.scheduled = true;
    ++movingCount_;
    push(now_ + kInertiaTick, Ev::InertiaTick, l);
  }
}

void EventNetwork::evalDouble(int32_t d) {
  const Double& k = doubles_[static_cast<size_t>(d)];
  const double x = reading_[static_cast<size_t>(k.a)] * k.ac + k.ai;
  const double y = reading_[static_cast<size_t>(k.b)] * k.bc + k.bi;
  double v = 0.0;
  switch (k.op) {
    case 1: v = x + y; break;
    case 2: v = x - y; break;
    case 3: v = x * y; break;
    case 7: v = x * y / 127.0; break;
    default: return;
  }
  writeControl(k.dst, v * k.dc + k.di);
}

void EventNetwork::fireStageRows(int32_t c, int from, int to) {
  const int32_t* b = stageRowsByControl_.begin(c);
  const int32_t* e = stageRowsByControl_.end(c);
  if (b == e || from == to) return;
  const bool rising = to > from;
  // A crescendo step left on the way down: the step below is the one now, and
  // its combination is what the shoe should play (#1274). Its rows engaged on
  // the way up and are most likely engaged still, so they are released and
  // engaged again, and their switches fire the step's combination once more.
  // Rows sharing the threshold left are one step: the first does it.
  int belowOf = std::numeric_limits<int>::min();
  auto stepBelow = [&](const StageRow& left) {
    if (left.value == belowOf) return;
    belowOf = left.value;
    int below = -1;
    for (const int32_t* r = b; r != e; ++r) {
      const StageRow& y = stageRows_[static_cast<size_t>(*r)];
      if (y.value < left.value && y.engInc && y.piston && y.sw != left.sw) below = std::max(below, y.value);
    }
    if (below < 0) return;
    for (const int32_t* r = b; r != e; ++r) {
      const StageRow& y = stageRows_[static_cast<size_t>(*r)];
      if (y.value != below || !y.engInc || !y.piston) continue;
      push(now_, Ev::SetSwitch, y.sw, 0);
      push(now_, Ev::SetSwitch, y.sw, 1);
    }
  };
  auto row = [&](int32_t r) {
    const StageRow& x = stageRows_[static_cast<size_t>(r)];
    // Half-open, so that arriving exactly on a threshold counts and leaving it
    // does not count twice. Except for a row that engages one way and
    // releases the other: its switch is on while the value is at or past the
    // threshold, so its release counts on leaving the threshold, not on
    // arriving at it (Düren's 13, #1274; a swell's open detent at 123).
    const bool onFromBelow = x.engInc && x.disDec && !x.engDec;
    const bool onFromAbove = x.engDec && x.disInc && !x.engInc;
    bool crossed = rising ? (from < x.value && x.value <= to) : (to <= x.value && x.value < from);
    if (rising && onFromAbove) crossed = from <= x.value && x.value < to;
    if (!rising && onFromBelow) crossed = to < x.value && x.value <= from;
    if (!crossed) return;
    const bool engage = rising ? x.engInc : x.engDec;
    const bool release = rising ? x.disInc : x.disDec;
    if (engage) {
      push(now_, Ev::SetSwitch, x.sw, 1);
      // Both for one direction: engaged and released again, a pulse. Each
      // crossing then fires what the switch fires, whichever way the shoe
      // goes: Alessandria's crescendo rows claim all four (#1274), and taken
      // as engage alone a step passed on the way up stayed engaged and fired
      // nothing on the way down.
      if (release) push(now_, Ev::SetSwitch, x.sw, 0);
    } else if (release) {
      push(now_, Ev::SetSwitch, x.sw, 0);
      // A blower's or a noise's own release row means just that.
      if (!rising && x.engInc && x.piston) stepBelow(x);
    }
  };
  if (rising)
    for (const int32_t* r = b; r != e; ++r) row(*r);
  else
    for (const int32_t* r = e; r != b;) row(*--r);
}

void EventNetwork::setValue(Id controlId, int v) {
  const int32_t c = controlSlot(controlId);
  if (c < 0) return;
  writeControl(c, static_cast<double>(v));
  run(now_);
}

void EventNetwork::setExact(Id controlId, double v, double wakeStep) {
  const int32_t c = controlSlot(controlId);
  if (c < 0) return;
  writeControl(c, v, wakeStep);
  run(now_);
}

int EventNetwork::value(Id controlId) const {
  const int32_t c = controlSlot(controlId);
  return c < 0 ? 0 : val_[static_cast<size_t>(c)];
}

double EventNetwork::readingOf(Id controlId) const {
  const int32_t c = controlSlot(controlId);
  return c < 0 ? 0.0 : reading_[static_cast<size_t>(c)];
}

double EventNetwork::normalised(Id controlId) const {
  const int32_t c = controlSlot(controlId);
  if (c < 0) return 0.0;
  const auto i = static_cast<size_t>(c);
  if (hi_[i] <= lo_[i]) return 0.0;
  const double t = static_cast<double>(val_[i] - lo_[i]) / static_cast<double>(hi_[i] - lo_[i]);
  return inverted_[i] != 0 ? 1.0 - t : t;
}

double EventNetwork::shutterFor(const Enclosure& e) const {
  if (e.continuousControlId == 0 || controlSlot(e.continuousControlId) < 0) return 1.0;
  return normalised(e.continuousControlId);
}

void EventNetwork::propagate(Id /*pinned*/, const std::unordered_set<Id>* /*engagedSwitches*/) { run(now_); }

void EventNetwork::advance(double seconds) {
  if (seconds <= 0.0) return run(now_);
  run(now_ + seconds);
}


// NetworkRules::startPulse and timedStart. A start signal is an internal
// control -- nothing drives it, nothing draws it -- with stage switches on it,
// which the organ moves to its top once as it comes up. Ids in order, so the
// trace is stable.
void EventNetwork::startUp() {
  if (model_ == nullptr) return;
  if (!rules_.startPulse) return run(now_);
  const size_t n = controlId_.size();
  std::vector<uint8_t> driven(n, 0);
  for (const Link& k : links_) driven[static_cast<size_t>(k.dst)] = 1;
  for (const Double& d : doubles_) driven[static_cast<size_t>(d.dst)] = 1;
  auto staged = [this](int32_t c) { return stageRowsByControl_.begin(c) != stageRowsByControl_.end(c); };
  for (size_t i = 0; i < n; ++i) {
    const auto c = static_cast<int32_t>(i);
    if (driven[i] != 0) continue;
    const auto cc = model_->continuousControls.find(controlId_[i]);
    if (cc == model_->continuousControls.end() || cc->second.imageSetInstanceId != 0) continue;
    // A pedal the player can assign is the player's, drawn or not (#1386).
    if (staged(c) && !cc->second.accessibleForInput) writeControl(c, hi_[i]);
    // A "Hidden OffToOn" that nothing drives is the start signal itself, as
    // the legacy start-up reads it (#263): it goes to its top once. Driven
    // -- "Hidden On" through an inertia linkage, as on the sets at hand --
    // it follows its driver (TimedStart).
    else if (cc->second.name.rfind("Hidden OffToOn", 0) == 0) writeControl(c, hi_[i]);
  }
  // NetworkRules::namedStartPair: the "Hidden OffToOn" / "Hidden OnToOff"
  // pair, put at rest and then moved once, whatever drives it, as the legacy
  // start-up does. Keyed by a name convention: unresolved.
  if (rules_.namedStartPair)
    for (const bool start : {false, true})
      for (size_t i = 0; i < n; ++i) {
        const auto cc = model_->continuousControls.find(controlId_[i]);
        if (cc == model_->continuousControls.end() || cc->second.imageSetInstanceId != 0) continue;
        const auto c = static_cast<int32_t>(i);
        if (cc->second.name.rfind("Hidden OffToOn", 0) == 0) writeControl(c, start ? hi_[i] : lo_[i]);
        else if (cc->second.name.rfind("Hidden OnToOff", 0) == 0) writeControl(c, start ? lo_[i] : hi_[i]);
        run(now_);
      }
  run(now_);
}
// ---------------------------------------------------------------- keys

void EventNetwork::keyDown(Id keyboardId, int midiNote, int /*velocity*/) {
  const auto kb = keyboardSlot_.find(keyboardId);
  if (kb == keyboardSlot_.end() || midiNote < 0 || midiNote >= kNotes) return;
  uint8_t& held = keyHeld_[static_cast<size_t>(kb->second) * kNotes + static_cast<size_t>(midiNote)];
  if (held != 0) return;
  const size_t key = static_cast<size_t>(kb->second) * kNotes + static_cast<size_t>(midiNote);
  keyMoved(key);
  keyHeld_[key] = 1;
  keyChanged(kb->second, midiNote);
  soundDirty_ = true;
  if (!holdKeys_) run(now_);
}

void EventNetwork::keyUp(Id keyboardId, int midiNote) {
  const auto kb = keyboardSlot_.find(keyboardId);
  if (kb == keyboardSlot_.end() || midiNote < 0 || midiNote >= kNotes) return;
  uint8_t& held = keyHeld_[static_cast<size_t>(kb->second) * kNotes + static_cast<size_t>(midiNote)];
  if (held == 0) return;
  const size_t key = static_cast<size_t>(kb->second) * kNotes + static_cast<size_t>(midiNote);
  keyMoved(key);
  keyHeld_[key] = 0;
  keyChanged(kb->second, midiNote);
  soundDirty_ = true;
  if (!holdKeys_) run(now_);
}

// A key moving a second time while held: what came before sounds first.
void EventNetwork::keyMoved(size_t key) {
  if (!holdKeys_) return;
  if (keyTouched_[key] != 0) settleKeys();
  keyTouched_[key] = 1;
  touchedKeys_.push_back(static_cast<int32_t>(key));
}

void EventNetwork::holdKeySettle(bool hold) {
  if (!hold) settleKeys();
  holdKeys_ = hold;
}

void EventNetwork::settleKeys() {
  for (int32_t k : touchedKeys_) keyTouched_[static_cast<size_t>(k)] = 0;
  touchedKeys_.clear();
  run(now_);
}

void EventNetwork::keyChanged(int32_t kb, int note) {
  if (!hasExtremes_) return;
  keyExtreme_[static_cast<size_t>(kb) * kNotes + static_cast<size_t>(note)] = 0;
  push(now_ + kExtremeSettle, Ev::Extremes, kb, ++extremeGen_[static_cast<size_t>(kb)]);
}

void EventNetwork::settleExtremes(int32_t kb, int32_t gen) {
  if (gen != extremeGen_[static_cast<size_t>(kb)]) return;
  const size_t base = static_cast<size_t>(kb) * kNotes;
  int lowest = -1, highest = -1;
  for (int n = 0; n < kNotes; ++n)
    if (keyHeld_[base + static_cast<size_t>(n)] != 0) {
      if (lowest < 0) lowest = n;
      highest = n;
    }
  for (int n = 0; n < kNotes; ++n)
    keyExtreme_[base + static_cast<size_t>(n)] =
        keyHeld_[base + static_cast<size_t>(n)] == 0
            ? 0
            : static_cast<uint8_t>((n == lowest ? kLowest : 0) | (n == highest ? kHighest : 0));
  soundDirty_ = true;
}

void EventNetwork::setProgramCouplers(const std::vector<ProgramCouplerSpec>& couplers) {
  programCouplers_.clear();
  std::vector<std::pair<int32_t, int32_t>> byKb;
  for (const ProgramCouplerSpec& s : couplers) {
    const auto kb = keyboardSlot_.find(s.keyboard);
    const auto div = divisionSlot_.find(s.srcDivision);
    const int32_t sw = switchSlot(s.switchId);
    if (kb == keyboardSlot_.end() || div == divisionSlot_.end() || sw < 0) continue;
    soundSwitch_[static_cast<size_t>(sw)] = 1;  // drawing it re-sounds the keys held
    byKb.emplace_back(kb->second, static_cast<int32_t>(programCouplers_.size()));
    programCouplers_.push_back({sw, div->second, s.shift, s.extreme});
    hasExtremes_ = hasExtremes_ || s.extreme != 0;
  }
  programByKeyboard_.build(keyHeld_.size() / kNotes, byKb);
}

void EventNetwork::walkKey(int32_t kb, int note, int depth, int extreme) {
  ++keyDownNext_[static_cast<size_t>(kb) * kNotes + static_cast<size_t>(note)];
  auto live = [this](int32_t cond, bool when) {
    if (cond == kNoCondition) return true;
    return (cond >= 0 && on_[static_cast<size_t>(cond)] != 0) == when;
  };
  // The program's own couplers start at the keyboard played, and only there.
  if (depth == 0)
    for (const int32_t* p = programByKeyboard_.begin(kb); p != programByKeyboard_.end(kb); ++p) {
      const ProgramCoupler& c = programCouplers_[static_cast<size_t>(*p)];
      if (on_[static_cast<size_t>(c.sw)] == 0) continue;
      if (c.extreme != 0 && (extreme & c.extreme) == 0) continue;
      const int to = note + c.shift;
      if (to < 0 || to >= kNotes) continue;
      ++divKeyedNext_[static_cast<size_t>(c.srcDiv) * kNotes + static_cast<size_t>(to)];
    }
  if (depth >= kMaxKeyDepth) return;
  for (const int32_t* a = actionsByKeyboard_.begin(kb); a != actionsByKeyboard_.end(kb); ++a) {
    const Action& x = actions_[static_cast<size_t>(*a)];
    if (x.num > 0 && (note < x.first || note >= x.first + x.num)) continue;
    if (!live(x.cond, x.condWhen)) continue;
    if (x.type == 2 && (extreme & kLowest) == 0) continue;
    if (x.type == 3 && (extreme & kHighest) == 0) continue;
    const int to = note + x.inc;
    if (to < 0 || to >= kNotes) continue;
    if (x.destKb >= 0) walkKey(x.destKb, to, depth + 1, extreme);
    else ++divKeyedNext_[static_cast<size_t>(x.destDiv) * kNotes + static_cast<size_t>(to)];
  }
}

// Keys, divisions and pipes, from the keys held and the switches as they
// stand: a pure function of the state, re-run when an instant that touched
// any of it is over.
void EventNetwork::settleSounding() {
  soundDirty_ = false;
  std::fill(keyDownNext_.begin(), keyDownNext_.end(), 0);
  std::fill(divKeyedNext_.begin(), divKeyedNext_.end(), 0);
  const auto keyboards = static_cast<int32_t>(keyHeld_.size() / kNotes);
  for (int32_t kb = 0; kb < keyboards; ++kb) {
    const uint8_t* held = keyHeld_.data() + static_cast<size_t>(kb) * kNotes;
    const uint8_t* extreme = keyExtreme_.data() + static_cast<size_t>(kb) * kNotes;
    for (int n = 0; n < kNotes; ++n)
      if (held[n] != 0) walkKey(kb, n, 0, extreme[n]);
  }

  // A key down, played or coupled, engages its key switch.
  for (size_t k = 0; k < keyDown_.size(); ++k) {
    const bool down = keyDownNext_[k] != 0;
    if (down != (keyDown_[k] != 0) && keySwitch_[k] >= 0) push(now_, Ev::SetSwitch, keySwitch_[k], down ? 1 : 0);
  }
  keyDown_.swap(keyDownNext_);

  // A division note the keys reach closes its input switches, and opens them
  // when the last key reaching it lets go. The note sounds while it is keyed
  // or while an input switch of it is engaged, by whatever engaged it.
  for (size_t k = 0; k < divKeyed_.size(); ++k) {
    const bool keyed = divKeyedNext_[k] != 0;
    if (keyed != (divKeyed_[k] != 0)) {
      const auto note = static_cast<int32_t>(k);
      for (const int32_t* s = inputSwitchesByNote_.begin(note); s != inputSwitchesByNote_.end(note); ++s) {
        // NetworkRules::sharedHold: the last key action letting go leaves an
        // input switch that the organ's own wiring still holds in. Ermelo's
        // keys reach their division by wires from the key switches; the same
        // key coupled from another manual took the held note's input out with
        // it on its release, and the pipes behind it stopped.
        if (!keyed && rules_.sharedHold && wiredHold(*s)) continue;
        push(now_, Ev::SetSwitch, *s, keyed ? 1 : 0);
      }
    }
    divNoteNext_[k] = static_cast<uint16_t>(divKeyedNext_[k] + divInput_[k]);
  }
  divKeyed_.swap(divKeyedNext_);

  for (size_t k = 0; k < divNote_.size(); ++k) {
    const bool on = divNoteNext_[k] != 0;
    if (on != (divNote_[k] != 0) && listener_ != nullptr)
      listener_->divisionNote(divisionId_[k / kNotes], static_cast<int>(k % kNotes), on, now_);
  }
  divNote_.swap(divNoteNext_);

  // The pipes reached now, counted into pipeNext_ (all zero between settles)
  // and listed as they are first reached; compared with the list of the
  // pipes speaking, so a settle costs what sounds, not the organ's size.
  nextList_.clear();
  auto reach = [this](int32_t p) {
    if (pipeNext_[static_cast<size_t>(p)]++ == 0) nextList_.push_back(p);
  };
  const auto divisions = static_cast<int32_t>(divisionId_.size());
  for (int32_t d = 0; d < divisions; ++d)
    for (int n = 0; n < kNotes; ++n) {
      if (divNote_[static_cast<size_t>(d) * kNotes + static_cast<size_t>(n)] == 0) continue;
      for (const int32_t* r = stopRanksByDivision_.begin(d); r != stopRanksByDivision_.end(d); ++r) {
        const StopRankRef& x = stopRanks_[static_cast<size_t>(*r)];
        if (on_[static_cast<size_t>(x.stopSwitch)] == 0) continue;
        if (n < x.first || n >= x.first + x.num) continue;
        const int pn = n + x.inc;
        if (pn < 0 || pn >= kNotes) continue;
        const int32_t rank =
            x.altRank >= 0 && x.altSwitch >= 0 && on_[static_cast<size_t>(x.altSwitch)] != 0 ? x.altRank : x.rank;
        const int32_t p = rankPipeAt_[static_cast<size_t>(rank) * kNotes + static_cast<size_t>(pn)];
        if (p >= 0 && pipeHasPallet_[static_cast<size_t>(p)] == 0) reach(p);
      }
    }
  for (int32_t s : palletSwitches_)
    if (on_[static_cast<size_t>(s)] != 0)
      for (const int32_t* p = pipesByPallet_.begin(s); p != pipesByPallet_.end(s); ++p) reach(*p);
  // Those that stop, then those that start; what each will read is fetched
  // while the ones before it are seen to.
  constexpr int kAhead[] = {NetworkListener::kPipeAhead, NetworkListener::kPipeAhead / 2, NetworkListener::kPipeAhead / 4};
  const auto nameAhead = [this](const std::vector<int32_t>& list, size_t k) {
    if (k + 2 * NetworkListener::kPipeAhead < list.size())
      prefetchLines(&pipes_[static_cast<size_t>(list[k + 2 * NetworkListener::kPipeAhead])], sizeof(PipeName));
  };
  for (size_t k = 0; k < onList_.size(); ++k) {
    if (listener_ != nullptr) {
      nameAhead(onList_, k);
      for (const int ahead : kAhead) {
        if (k + static_cast<size_t>(ahead) >= onList_.size()) continue;
        const auto p = static_cast<size_t>(onList_[k + static_cast<size_t>(ahead)]);
        if (pipeNext_[p] == 0) listener_->pipeGoing(pipes_[p].rank, pipes_[p].id, ahead);
      }
    }
    const auto i = static_cast<size_t>(onList_[k]);
    if (pipeNext_[i] != 0) continue;
    pipeOn_[i] = 0;
    if (listener_ != nullptr) listener_->pipeMoved(pipes_[i].rank, pipes_[i].id, false, now_, pipes_[i].pipe);
  }
  for (size_t k = 0; k < nextList_.size(); ++k) {
    if (listener_ != nullptr) {
      nameAhead(nextList_, k);
      for (const int ahead : kAhead) {
        if (k + static_cast<size_t>(ahead) >= nextList_.size()) continue;
        const auto p = static_cast<size_t>(nextList_[k + static_cast<size_t>(ahead)]);
        if (pipeOn_[p] == 0) listener_->pipeComing(pipes_[p].pipe, ahead);
      }
    }
    const auto i = static_cast<size_t>(nextList_[k]);
    if (pipeOn_[i] == 0 && listener_ != nullptr)
      listener_->pipeMoved(pipes_[i].rank, pipes_[i].id, true, now_, pipes_[i].pipe);
    pipeOn_[i] = pipeNext_[i];
    pipeNext_[i] = 0;
  }
  onList_.swap(nextList_);
}


void EventNetwork::releaseAllKeys() {
  if (std::find(keyHeld_.begin(), keyHeld_.end(), uint8_t{1}) == keyHeld_.end()) return;
  std::fill(keyHeld_.begin(), keyHeld_.end(), 0);
  std::fill(keyExtreme_.begin(), keyExtreme_.end(), 0);
  soundDirty_ = true;
  run(now_);
}

void EventNetwork::replaySounding() {
  if (listener_ == nullptr) return;
  for (size_t p = 0; p < pipes_.size(); ++p)
    if (pipeOn_[p] != 0) listener_->pipeMoved(pipes_[p].rank, pipes_[p].id, true, now_, pipes_[p].pipe);
}

size_t EventNetwork::soundingPipes() const {
  return static_cast<size_t>(std::count_if(pipeOn_.begin(), pipeOn_.end(), [](uint16_t c) { return c != 0; }));
}

}  // namespace mp
