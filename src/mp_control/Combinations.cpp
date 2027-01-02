#include "Combinations.h"

#include <algorithm>
#include <sstream>

namespace mp {

void CombinationSystem::reset(const OrganModel& model) {
  model_ = &model;
  stored_.clear();
  extras_.clear();
  bySwitch_.clear();
  byMemory_.clear();
  captureMode_ = false;

  // Switches indexed by their assignment code, which is how a piston finds its
  // combination when the combination names no switch.
  std::unordered_map<int, Id> byAsgnCode;
  for (const auto& [id, sw] : model.switches)
    if (sw.asgnCode > 0) {
      // Of several with one code the lowest, on every system.
      const auto [at, first] = byAsgnCode.emplace(sw.asgnCode, id);
      if (!first) at->second = std::min(at->second, id);
    }

  for (const auto& [id, combo] : model.combinations) {
    auto& states = stored_[id];
    for (const CombinationElement& el : combo.elements)
      if (el.controlledSwitchId != 0) {
        states[el.controlledSwitchId] =
            stateOf(el.storedEngaged != el.invertWhenActivating);
        if (el.memorySwitchId != 0)
          byMemory_[el.memorySwitchId].push_back({id, el.controlledSwitchId, el.invertWhenActivating});
      }

    Id activating = combo.activatingSwitchId;
    if (activating == 0) {
      const auto it = byAsgnCode.find(combo.type);
      if (it != byAsgnCode.end()) activating = it->second;
    }
    // First combination wins a contested switch, in id order, so the mapping
    // does not depend on the hash table's layout.
    if (activating != 0) {
      const auto existing = bySwitch_.find(activating);
      if (existing == bySwitch_.end() || id < existing->second)
        bySwitch_[activating] = id;
    }
  }
}

Id CombinationSystem::combinationForSwitch(Id switchId) const {
  const auto it = bySwitch_.find(switchId);
  return it == bySwitch_.end() ? 0 : it->second;
}

bool CombinationSystem::memoryMoved(Id switchId, bool engaged) {
  const auto it = byMemory_.find(switchId);
  if (it == byMemory_.end()) return false;
  bool changed = false;
  for (const Held& h : it->second) {
    const auto states = stored_.find(h.combinationId);
    if (states == stored_.end()) continue;
    // Only an element already stored: the table is sized at reset, so this
    // never allocates on the audio thread.
    const auto s = states->second.find(h.controlledSwitchId);
    if (s == states->second.end()) continue;
    const State want = stateOf(engaged != h.invert);
    if (s->second == want) continue;
    s->second = want;
    changed = true;
  }
  return changed;
}

void CombinationSystem::memoryStates(std::vector<Change>& out) const {
  for (const auto& [memory, held] : byMemory_) {
    if (held.empty()) continue;
    const Held& h = held.front();
    const auto states = stored_.find(h.combinationId);
    if (states == stored_.end()) continue;
    const auto s = states->second.find(h.controlledSwitchId);
    if (s != states->second.end() && s->second != State::Left)
      out.push_back({memory, (s->second == State::On) != h.invert});
  }
}

void CombinationSystem::memoryStatesOf(Id combinationId, std::vector<Change>& out) const {
  if (model_ == nullptr) return;
  const auto combo = model_->combinations.find(combinationId);
  const auto states = stored_.find(combinationId);
  if (combo == model_->combinations.end() || states == stored_.end()) return;
  for (const CombinationElement& el : combo->second.elements) {
    if (el.memorySwitchId == 0 || el.controlledSwitchId == 0) continue;
    const auto s = states->second.find(el.controlledSwitchId);
    if (s != states->second.end() && s->second != State::Left)
      out.push_back({el.memorySwitchId, (s->second == State::On) != el.invertWhenActivating});
  }
}

void CombinationSystem::recall(Id combinationId,
                               std::vector<Change>& out) const {
  if (model_ == nullptr) return;
  const auto comboIt = model_->combinations.find(combinationId);
  if (comboIt == model_->combinations.end()) return;
  const Combination& combo = comboIt->second;

  const auto statesIt = stored_.find(combinationId);
  if (statesIt == stored_.end()) return;

  const auto move = [&](Id sw) {
    const auto s = statesIt->second.find(sw);
    if (s == statesIt->second.end() || s->second == State::Left) return;
    const bool want = s->second == State::On;
    // A cancel is not a special kind of object: it is a combination that is
    // permitted to disengage and not to engage. Honouring the permissions is
    // what makes it cancel instead of recalling an empty registration over
    // the top of what is drawn.
    if (want ? combo.canEngage : combo.canDisengage) out.push_back({sw, want});
  };
  for (const CombinationElement& el : combo.elements)
    if (el.controlledSwitchId != 0) move(el.controlledSwitchId);
  // What a stored registration names beyond the definition's list.
  if (const auto more = extras_.find(combinationId); more != extras_.end())
    for (const Id sw : more->second) move(sw);
}

bool CombinationSystem::store(Id combinationId, const std::vector<std::pair<Id, bool>>& states) {
  if (model_ == nullptr) return false;
  const auto combo = model_->combinations.find(combinationId);
  if (combo == model_->combinations.end()) return false;
  auto& stored = stored_[combinationId];
  stored.clear();
  extras_.erase(combinationId);
  for (const CombinationElement& el : combo->second.elements)
    if (el.controlledSwitchId != 0) stored[el.controlledSwitchId] = State::Left;
  for (const auto& [sw, on] : states)
    if (sw != 0 && stored.insert_or_assign(sw, stateOf(on)).second) extras_[combinationId].push_back(sw);
  if (const auto more = extras_.find(combinationId); more != extras_.end())
    std::sort(more->second.begin(), more->second.end());
  return true;
}

bool CombinationSystem::capture(Id combinationId,
                                const std::function<bool(Id)>& isEngaged) {
  if (model_ == nullptr || !isEngaged) return false;
  const auto comboIt = model_->combinations.find(combinationId);
  if (comboIt == model_->combinations.end()) return false;
  const Combination& combo = comboIt->second;
  if (!combo.allowsCapture) return false;

  auto& states = stored_[combinationId];
  for (const CombinationElement& el : combo.elements) {
    if (el.controlledSwitchId == 0) continue;
    // What the piston LOOKS AT can differ from what it moves; when the organ
    // says nothing, it watches what it drives.
    const Id watched =
        el.capturedSwitchId != 0 ? el.capturedSwitchId : el.controlledSwitchId;
    states[el.controlledSwitchId] = stateOf(isEngaged(watched));
  }
  if (const auto more = extras_.find(combinationId); more != extras_.end())
    for (const Id sw : more->second) states[sw] = stateOf(isEngaged(sw));
  return true;
}

int CombinationSystem::programmedCount() const {
  int n = 0;
  for (const auto& [id, states] : stored_) {
    (void)id;
    for (const auto& [sw, state] : states) {
      (void)sw;
      if (state == State::On) {
        ++n;
        break;
      }
    }
  }
  return n;
}

std::string CombinationSystem::toText() const {
  std::ostringstream out;
  out << "# Masterpiece combinations\n";
  out << "# <combination> <switch> <engaged>\n";
  // Only what is engaged. A combination is mostly zeros, and writing them all
  // would turn a ten-piston organ's file into thousands of lines saying
  // nothing; anything absent reads back as out. A switch beyond the organ's
  // own list is named either way, and so is one the piston leaves alone.
  for (const auto& [comboId, states] : stored_) {
    const auto more = extras_.find(comboId);
    for (const auto& [switchId, state] : states) {
      const bool extra =
          more != extras_.end() && std::binary_search(more->second.begin(), more->second.end(), switchId);
      if (state == State::Off && !extra) continue;
      out << comboId << ' ' << switchId << (state == State::On ? " 1" : " 0")
          << (state == State::Left ? " left" : extra ? " extra" : "") << '\n';
    }
  }
  return out.str();
}

bool CombinationSystem::fromText(const std::string& text) {
  // Clear only the states, not the wiring: the organ's own elements still
  // define which switches each combination controls.
  for (const auto& [id, more] : extras_)
    for (const Id sw : more) stored_[id].erase(sw);
  extras_.clear();
  for (auto& [id, states] : stored_) {
    (void)id;
    for (auto& [sw, state] : states) {
      (void)sw;
      state = State::Off;
    }
  }

  std::istringstream in(text);
  std::string line;
  bool anyBad = false;
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '#') continue;
    std::istringstream ls(line);
    long long comboId = 0, switchId = 0;
    int on = 0;
    if (!(ls >> comboId >> switchId >> on)) {
      anyBad = true;
      continue;
    }
    std::string how;
    ls >> how;
    // A line naming a combination this organ does not have is dropped rather
    // than invented: the file may have been saved against another version of
    // the set.
    const auto it = stored_.find(static_cast<Id>(comboId));
    if (it == stored_.end()) {
      anyBad = true;
      continue;
    }
    auto sw = it->second.find(static_cast<Id>(switchId));
    if (sw == it->second.end()) {
      if (how != "extra" || model_ == nullptr || model_->switches.count(static_cast<Id>(switchId)) == 0) {
        anyBad = true;
        continue;
      }
      sw = it->second.emplace(static_cast<Id>(switchId), State::Off).first;
      extras_[it->first].push_back(sw->first);
    }
    sw->second = how == "left" ? State::Left : stateOf(on != 0);
  }
  for (auto& [id, more] : extras_) {
    (void)id;
    std::sort(more.begin(), more.end());
  }
  return !anyBad;
}

} // namespace mp
