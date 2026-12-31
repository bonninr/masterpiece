#include "DivisionGround.h"

#include <algorithm>
#include <cstdlib>
#include <map>

namespace mp {

const Pipe* DivisionGround::nearest(int key) const {
  const Pipe* best = nullptr;
  if (rank != nullptr)
    for (const auto& p : rank->pipes)
      if (best == nullptr || std::abs(p.midiNote - key) < std::abs(best->midiNote - key)) best = &p;
  return best;
}

void OrganWiring::read() {
  if (read_) return;
  read_ = true;
  for (const auto& l : model_.switchLinkages)
    for (const Id from : {l.sourceSwitchId, l.conditionSwitchId})
      if (from != 0 && from != l.destSwitchId) next_[from].push_back(l.destSwitchId);
  for (const auto& [id, key] : model_.keyboardKeys) keys_.insert(id);
  for (const auto& in : model_.divisionInputs) keys_.insert(in.switchId);
  for (const auto& [id, rank] : model_.ranks)
    for (const auto& p : rank.pipes)
      if (p.palletSwitchId != 0) pallets_[p.palletSwitchId].push_back({id, p.midiNote});
}

std::unordered_set<Id> OrganWiring::ledTo(std::vector<Id> from, bool stopAtKeys) const {
  std::unordered_set<Id> seen(from.begin(), from.end());
  while (!from.empty()) {
    const Id at = from.back();
    from.pop_back();
    if (stopAtKeys && keys_.count(at) != 0) continue;
    if (const auto n = next_.find(at); n != next_.end())
      for (const Id to : n->second)
        if (seen.insert(to).second) from.push_back(to);
  }
  return seen;
}

std::set<Id> OrganWiring::ranksOf(Id division) {
  std::vector<Id> notes;
  for (const auto& in : model_.divisionInputs)
    if (in.divisionId == division && in.switchId != 0) notes.push_back(in.switchId);
  if (notes.empty()) return {};
  read();
  const auto keyed = ledTo(std::move(notes), false);
  std::set<Id> out;
  for (const auto& [id, stop] : model_.stops) {
    if (stop.divisionId != division || stop.controllingSwitchId == 0) continue;
    for (const Id at : ledTo({stop.controllingSwitchId}, true))
      if (keyed.count(at) != 0)
        if (const auto r = pallets_.find(at); r != pallets_.end())
          for (const auto& p : r->second) out.insert(p.rank);
  }
  return out;
}

std::vector<StopRankEntry> OrganWiring::ranksOfStop(const Stop& stop) {
  if (stop.controllingSwitchId == 0) return {};
  read();
  if (pallets_.empty()) return {};
  // What the stop's switch leads to, less what a key alone does.
  const auto drawn = ledTo({stop.controllingSwitchId}, true);
  // For every rank, the notes of it each key opens.
  std::map<Id, std::map<int, int>> played;  // rank -> key -> its note
  for (const auto& in : model_.divisionInputs) {
    if (in.divisionId != stop.divisionId || in.switchId == 0) continue;
    for (const Id at : ledTo({in.switchId}, false))
      if (drawn.count(at) != 0)
        if (const auto r = pallets_.find(at); r != pallets_.end())
          for (const auto& p : r->second) {
            // The lowest note, where a key opens several: a mixture's ranks
            // are ranks of their own.
            const auto was = played[p.rank].emplace(in.midiNote, p.note);
            if (!was.second) was.first->second = std::min(was.first->second, p.note);
          }
  }
  std::vector<StopRankEntry> out;
  for (const auto& [rank, keys] : played) {
    // One run of keys an entry: a rank that breaks back has several.
    for (auto k = keys.begin(); k != keys.end();) {
      StopRankEntry e;
      e.rankId = rank;
      e.firstMappedDivisionNote = k->first;
      e.midiIncrement = k->second - k->first;
      int last = k->first;
      for (++k; k != keys.end() && k->second - k->first == e.midiIncrement; ++k) last = k->first;
      e.numMappedNotes = last - e.firstMappedDivisionNote + 1;
      out.push_back(e);
    }
  }
  return out;
}

std::vector<size_t> OrganWiring::wiresToPallets(Id stopSwitch) {
  std::vector<size_t> out;
  if (stopSwitch == 0) return out;
  read();
  for (size_t i = 0; i < model_.switchLinkages.size(); ++i) {
    const auto& l = model_.switchLinkages[i];
    if (l.sourceSwitchId != stopSwitch && l.conditionSwitchId != stopSwitch) continue;
    const auto led = ledTo({l.destSwitchId}, true);
    if (std::any_of(led.begin(), led.end(), [this](Id at) { return pallets_.count(at) != 0; })) out.push_back(i);
  }
  return out;
}

DivisionGround OrganWiring::groundOf(Id division) {
  DivisionGround g;
  // The division's ranks, by the box most of them stand in: a division may
  // keep a stop or two outside its box.
  std::map<Id, std::vector<const Rank*>> byBox;
  const auto take = [&](Id rankId) {
    const auto r = model_.ranks.find(rankId);
    if (r == model_.ranks.end() || r->second.generated || r->second.pipes.empty()) return false;
    if (r->second.isNoise || r->second.noiseEffect || r->second.percussive) {
      g.noises = true;
      return false;
    }
    const auto box = model_.pipeEnclosure.find(r->second.pipes.front().pipeId);
    auto& there = byBox[box == model_.pipeEnclosure.end() ? 0 : box->second];
    if (std::find(there.begin(), there.end(), &r->second) == there.end()) there.push_back(&r->second);
    return true;
  };
  const auto reach = [&g](int lowest, int highest) {
    g.keyed = true;
    g.lowest = std::min(g.lowest, lowest);
    g.highest = std::max(g.highest, highest);
  };
  for (const auto& [id, stop] : model_.stops) {
    if (stop.divisionId != division) continue;
    for (const auto& e : stop.ranks)
      if (e.actionType == StopRankEntry::kKeys && !e.isActionNoise() && e.numMappedNotes > 0 && take(e.rankId))
        reach(e.firstMappedDivisionNote, e.firstMappedDivisionNote + e.numMappedNotes - 1);
  }
  if (byBox.empty())
    for (const Id r : ranksOf(division))
      if (take(r))
        for (const auto& p : model_.ranks.at(r).pipes) reach(p.midiNote, p.midiNote);
  g.noises = g.noises && byBox.empty();
  if (!g.keyed)
    for (const auto& in : model_.divisionInputs)
      if (in.divisionId == division) reach(in.midiNote, in.midiNote);
  if (!g.keyed)
    for (const auto& [id, kb] : model_.keyboards)
      if (kb.primaryDivisionHint == division && kb.numKeys > 0) reach(kb.firstMidiNote, kb.firstMidiNote + kb.numKeys - 1);
  g.lowest = std::clamp(g.lowest, 0, 127);
  g.highest = std::clamp(g.highest, 0, 127);

  const std::vector<const Rank*>* most = nullptr;
  for (const auto& [box, ranks] : byBox)
    if (most == nullptr || ranks.size() > most->size()) most = &ranks;
  if (most != nullptr) {
    // An 8' rank with the most pipes; the lowest id of equals.
    const auto worth = [](const Rank* r) {
      return std::make_pair(r->pipes.front().basePitch64ftHarmonicNum == 8, r->pipes.size());
    };
    for (const auto* r : *most)
      if (g.rank == nullptr || worth(r) > worth(g.rank) || (worth(r) == worth(g.rank) && r->rankId < g.rank->rankId))
        g.rank = r;
  }
  return g;
}

void standBeside(const Pipe& like, Pipe& pipe, OrganModel& model) {
  pipe.windSourceCompartmentId = like.windSourceCompartmentId;
  pipe.windOutputCompartmentId = like.windOutputCompartmentId;
  pipe.windRefPressureInches = like.windRefPressureInches;
  pipe.windFlowRandom = like.windFlowRandom;
  // The longer the pipe, the more air it takes.
  const double size = static_cast<double>(std::max(1, like.basePitch64ftHarmonicNum)) / std::max(1, pipe.basePitch64ftHarmonicNum);
  pipe.windMassFlowKgPerSec = like.windMassFlowKgPerSec * std::clamp(size, 0.125, 4.0);
  // Each value by copy: putting one in may move the table it came from.
  if (const auto box = model.pipeEnclosure.find(like.pipeId); box != model.pipeEnclosure.end()) {
    const Id b = box->second;
    model.pipeEnclosure[pipe.pipeId] = b;
    if (const auto e = model.enclosures.find(b); e != model.enclosures.end()) ++e->second.numShades;
  }
  if (const auto boxes = model.pipeExtraEnclosures.find(like.pipeId); boxes != model.pipeExtraEnclosures.end()) {
    const auto b = boxes->second;
    model.pipeExtraEnclosures[pipe.pipeId] = b;
  }
  if (const auto trem = model.tremulantPipes.find(like.pipeId); trem != model.tremulantPipes.end()) {
    const TremulantPipeMod t = trem->second;
    model.tremulantPipes[pipe.pipeId] = t;
    pipe.tremDepthRandom = like.tremDepthRandom;
  }
}

}  // namespace mp
