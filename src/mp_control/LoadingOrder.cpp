#include "LoadingOrder.h"

#include "PedalCoupling.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <unordered_set>

namespace mp {

namespace {

constexpr int kNoiseClass = 9;
constexpr int kUnknownClass = 8;

// How soon each division is wanted: 0 the main manual and the pedal, 1 the
// next manual, 2 the third and all after it.
std::unordered_map<Id, int> divisionClasses(const OrganModel& model) {
  struct Row {
    Id id;
    int manual;
    bool pedal, great;
  };
  std::vector<Row> rows;
  for (const auto& [id, d] : model.divisions) {
    int code = d.manualNumber > 0 ? d.manualNumber + 1 : 1000;
    bool pedal = pedal_coupling::namedPedal(d.name);
    const auto consider = [&](const Keyboard& kb) {
      if (kb.assignmentCode > 0) code = std::min(code, kb.assignmentCode);
      if (kb.assignmentCode == 1 || pedal_coupling::namedPedal(kb.name)) pedal = true;
    };
    for (const auto& [kid, kb] : model.keyboards)
      if (kb.primaryDivisionHint == id) consider(kb);
    for (const Id kid : d.keyboardIds)
      if (const auto kb = model.keyboards.find(kid); kb != model.keyboards.end()) consider(kb->second);
    rows.push_back({id, code, pedal, !pedal && pedal_coupling::namedGreat(d.name)});
  }
  // The Great first wherever it lies: the lower manual of a German organ, the
  // second of an English one. Then the manuals from the lowest up.
  std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
    if (a.pedal != b.pedal) return a.pedal;
    if (a.great != b.great) return a.great;
    return a.manual != b.manual ? a.manual < b.manual : a.id < b.id;
  });
  std::unordered_map<Id, int> out;
  int manuals = 0;
  for (const Row& r : rows) out[r.id] = r.pedal ? 0 : std::min(manuals++, 2);
  return out;
}

std::unordered_map<Id, int> rankClasses(const OrganModel& model) {
  const auto divisions = divisionClasses(model);
  std::unordered_map<Id, int> out;
  for (const auto& [id, rank] : model.ranks) out[id] = rank.isNoise || rank.noiseEffect ? kNoiseClass : kUnknownClass;
  for (const auto& [id, stop] : model.stops) {
    (void)id;
    const auto d = divisions.find(stop.divisionId);
    const int c = d == divisions.end() ? kUnknownClass : d->second;
    const auto reach = [&](Id rankId) {
      const auto r = out.find(rankId);
      if (r != out.end() && r->second != kNoiseClass) r->second = std::min(r->second, c);
    };
    for (const StopRankEntry& e : stop.ranks) {
      reach(e.rankId);
      reach(e.alternateRankId);
    }
    for (const Id rankId : stop.palletRanks) reach(rankId);
    reach(stop.hintPrimaryRankId);
  }
  return out;
}

}  // namespace

void PlayedPipes::endSession(const std::unordered_map<Id, uint32_t>& struck) {
  if (struck.empty()) return;
  for (auto& [id, c] : pipes_) {
    (void)id;
    c.last = 0;
    c.total *= kFade;
  }
  for (const auto& [id, n] : struck) {
    if (n == 0) continue;
    Count& c = pipes_[id];
    c.last = n;
    c.total += static_cast<float>(n);
  }
  for (auto it = pipes_.begin(); it != pipes_.end();)
    if (it->second.last == 0 && it->second.total < kForgotten) it = pipes_.erase(it);
    else ++it;
}

void PlayedPipes::write(std::ostream& os) const {
  std::vector<Id> ids;
  ids.reserve(pipes_.size());
  for (const auto& [id, c] : pipes_) {
    (void)c;
    ids.push_back(id);
  }
  std::sort(ids.begin(), ids.end());
  os << "played 1\n";
  for (const Id id : ids) {
    const Count& c = pipes_.at(id);
    os << id << ' ' << c.last << ' ' << std::lround(c.total * 10.0f) << '\n';  // tenths: the same in every locale
  }
}

bool PlayedPipes::read(std::istream& is) {
  std::string word;
  int version = 0;
  if (!(is >> word >> version) || word != "played" || version != 1) return false;
  std::unordered_map<Id, Count> got;
  Id id = 0;
  uint32_t last = 0;
  int64_t tenths = 0;
  while (is >> id >> last >> tenths)
    if (id != 0 && tenths >= 0) got[id] = {last, static_cast<float>(tenths) / 10.0f};
  pipes_ = std::move(got);
  return true;
}

std::vector<std::vector<Id>> loadingTiers(const OrganModel& model, LoadFirst first, const PlayedPipes& played) {
  std::vector<std::vector<Id>> tiers;
  std::unordered_set<Id> placed;  // pipes
  const auto place = [&](const Pipe& pipe, std::vector<Id>& tier) {
    if (!placed.insert(pipe.pipeId).second) return;
    for (const PipeLayer& layer : pipe.layers) {
      for (const AttackSample& a : layer.attacks) tier.push_back(a.sample.sampleId);
      for (const ReleaseSample& r : layer.releases) tier.push_back(r.sample.sampleId);
    }
  };
  const auto close = [&](std::vector<Id>& tier) {
    if (!tier.empty()) tiers.push_back(std::move(tier));
    tier = {};
  };

  // The ranks from the most wanted manual on, in the same order every time.
  const auto classes = rankClasses(model);
  std::vector<const Rank*> ranks;
  std::unordered_map<const Rank*, int> classOf;
  for (const auto& [id, rank] : model.ranks) {
    if (rank.generated) continue;  // nothing to load
    ranks.push_back(&rank);
    classOf[&rank] = classes.at(id);
  }
  std::sort(ranks.begin(), ranks.end(), [&](const Rank* a, const Rank* b) {
    const int ca = classOf.at(a), cb = classOf.at(b);
    return ca != cb ? ca < cb : a->rankId < b->rankId;
  });

  if ((first == LoadFirst::LastSession || first == LoadFirst::MostPlayed) && !played.empty()) {
    std::vector<std::pair<const Pipe*, PlayedPipes::Count>> known;
    std::vector<const Rank*> theirs;
    for (const Rank* rank : ranks) {
      bool any = false;
      for (const Pipe& pipe : rank->pipes)
        if (const auto it = played.pipes().find(pipe.pipeId); it != played.pipes().end()) {
          known.emplace_back(&pipe, it->second);
          any = true;
        }
      if (any) theirs.push_back(rank);
    }
    std::vector<Id> tier;
    if (first == LoadFirst::LastSession) {
      for (const auto& [pipe, count] : known)
        if (count.last > 0) place(*pipe, tier);
      close(tier);
      for (const auto& [pipe, count] : known) place(*pipe, tier);
      close(tier);
    } else {
      std::stable_sort(known.begin(), known.end(),
                       [](const auto& a, const auto& b) { return a.second.total > b.second.total; });
      const size_t part = known.size() / 4 + 1;
      for (size_t i = 0; i < known.size(); ++i) {
        place(*known[i].first, tier);
        if ((i + 1) % part == 0) close(tier);
      }
      close(tier);
    }
    for (const Rank* rank : theirs)
      for (const Pipe& pipe : rank->pipes) place(pipe, tier);
    close(tier);
  }

  if (first == LoadFirst::WholeRanks) {
    for (const Rank* rank : ranks) {
      std::vector<Id> tier;
      for (const Pipe& pipe : rank->pipes) place(pipe, tier);
      close(tier);
    }
    return tiers;
  }
  // From the middle of the keyboard outwards, an octave each way at a time.
  // The pedal's own keys lie low, and count from its middle.
  const auto distance = [](const Rank& rank, const Pipe& pipe) {
    int low = 127, high = 0;
    for (const Pipe& p : rank.pipes) {
      low = std::min(low, p.midiNote);
      high = std::max(high, p.midiNote);
    }
    const int middle = high - low <= 36 ? (low + high) / 2 : 60;
    return std::min(std::abs(pipe.midiNote - middle) / 12, 2);
  };
  for (const int c : {0, 1, 2, kUnknownClass, kNoiseClass})
    for (int ring = 0; ring < 3; ++ring) {
      std::vector<Id> tier;
      for (const Rank* rank : ranks) {
        if (classOf.at(rank) != c) continue;
        for (const Pipe& pipe : rank->pipes)
          if (distance(*rank, pipe) == ring) place(pipe, tier);
      }
      close(tier);
    }
  return tiers;
}

}  // namespace mp
