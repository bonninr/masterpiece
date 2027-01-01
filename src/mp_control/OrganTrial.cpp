#include "OrganTrial.h"

#include <algorithm>
#include <map>
#include <unordered_map>

namespace mp {

OrganTrial::OrganTrial(const OrganModel& model) : model_(model) {
  net_.setTimed(true);
  net_.setDrivesStages(true);
  net_.resetSwitches(model);
  net_.resetControls(model, nullptr);
  net_.startUp();
  // Blowers and the delays that open the pallets.
  net_.advance(30.0);
}

int OrganTrial::value(Id control) const { return model_.continuousControls.count(control) != 0 ? net_.value(control) : -1; }

std::vector<StopRankEntry> OrganTrial::ranksOf(const Stop& stop) {
  std::vector<StopRankEntry> named;
  for (const auto& r : stop.ranks)
    if (!r.isActionNoise() && r.rankId != 0) named.push_back(r);
  if (!named.empty() || stop.controllingSwitchId == 0) return named;

  if (!wiring_) wiring_.emplace(model_);
  const auto reached = wiring_->ranksOfStop(stop);
  // The pallet of each note of each rank.
  std::map<Id, std::unordered_map<int, Id>> pallets;
  for (const auto& e : reached)
    if (const auto r = model_.ranks.find(e.rankId); r != model_.ranks.end())
      for (const auto& p : r->second.pipes) pallets[e.rankId].emplace(p.midiNote, p.palletSwitchId);

  const bool was = net_.engaged(stop.controllingSwitchId);
  net_.set(stop.controllingSwitchId, true);
  net_.advance(1.0);
  std::map<Id, std::map<int, int>> played;  // rank -> key -> its note
  for (const auto& in : model_.divisionInputs) {
    if (in.divisionId != stop.divisionId || in.switchId == 0 || net_.engaged(in.switchId)) continue;
    net_.set(in.switchId, true);
    for (const auto& e : reached) {
      if (in.midiNote < e.firstMappedDivisionNote || in.midiNote >= e.firstMappedDivisionNote + e.numMappedNotes) continue;
      const int note = in.midiNote + e.midiIncrement;
      const auto pallet = pallets[e.rankId].find(note);
      if (pallet != pallets[e.rankId].end() && net_.engaged(pallet->second)) played[e.rankId].emplace(in.midiNote, note);
    }
    net_.set(in.switchId, false);
  }
  net_.set(stop.controllingSwitchId, was);
  net_.advance(1.0);
  // An organ that stays shut without its player's hand says nothing.
  if (played.empty()) return reached;

  std::vector<StopRankEntry> out;
  for (const auto& e : reached) {
    const auto keys = played.find(e.rankId);
    if (keys == played.end()) continue;
    StopRankEntry one = e;
    int first = -1, last = -1;
    for (const auto& [key, note] : keys->second)
      if (note - key == e.midiIncrement && key >= e.firstMappedDivisionNote && key < e.firstMappedDivisionNote + e.numMappedNotes) {
        if (first < 0) first = key;
        last = key;
      }
    if (first < 0) continue;
    one.firstMappedDivisionNote = first;
    one.numMappedNotes = last - first + 1;
    out.push_back(one);
  }
  return out;
}

std::unordered_map<Id, int> controlsAtRest(const OrganModel& model) {
  std::unordered_map<Id, int> out;
  for (const auto& [id, rank] : model.ranks)
    for (const auto& pipe : rank.pipes)
      for (const auto& layer : pipe.layers)
        for (const Id control : {layer.ampScalingControlId, layer.attackSelectControlId, layer.releaseSelectControlId})
          if (control != 0) out.emplace(control, 127);
  if (out.empty()) return out;
  const OrganTrial trial(model);
  std::erase_if(out, [&](auto& one) { return (one.second = trial.value(one.first)) < 0; });
  return out;
}

}  // namespace mp
