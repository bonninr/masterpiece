// The mixer: which bus each rank speaks through, and what each bus feeds.
//
// **This is the player's configuration, not the organ's.** Worth stating
// plainly, because the file name suggests otherwise: not one of the eight
// sample sets on disk declares a single audio-routing object — no bus, no
// group, no output table. The only audio-output fields that exist anywhere
// are four codes and a level trim on `_General`, plus per-pipe
// `VirtualOutputPos_*` placement. So a mixer is built the way a MIDI map is
// built: by the person at the console, saved per organ, never inside the
// sample set.
//
// That makes the routing model here a contract between the UI, the validator
// and the engine rather than a parser. See AudioGraph.h for the allocation
// primitives it is built on.
//
// Header-only and JUCE-free on purpose: routing is decided at note-on, never
// per sample, and the fast loop must be able to test it without audio.
#pragma once
#include "AudioGraph.h"
#include "OutputFilters.h"
#include "VoicingEq.h"

#include <algorithm>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace mp {

// A bus's own room. Separate from the master IR because the point of several
// buses is that they stand in different places: a Positiv on the gallery rail
// and a Pedal at the back of the case do not share a reverb tail, and running
// one IR over the sum cannot express that.
struct BusReverb {
  std::string irFile;   // empty = no IR on this bus
  float mix = 0.25f;    // wet fraction, 0..1
  bool enabled = false;

  bool active() const { return enabled && !irFile.empty(); }
};

// An output pair's FIR room correction (#1434): an impulse response file,
// on or off, with a level trim. Kept while it names a file, on or off; heard
// only while on. RoomCorrection.h does the filtering.
struct RoomCorrectionSettings {
  static constexpr float kMinDb = -24.0f, kMaxDb = 12.0f;
  std::string file;  // empty: none
  bool on = true;
  float levelDb = 0.0f;

  bool active() const { return on && !file.empty(); }
  bool operator==(const RoomCorrectionSettings& o) const {
    return file == o.file && on == o.on && levelDb == o.levelDb;
  }
};

// An output's own EQ (#1188): the ten bands of the organ's voicing EQ, for
// the speaker on that output. Heard only while it is on and not flat; kept
// while it is on or shaped, so a band moved and the EQ turned off comes back
// as it was.
inline bool busEqHeard(const VoicingEqSettings& s) { return s.on && !s.flat(); }
inline bool busEqKept(const VoicingEqSettings& s) { return s.on || !s.flat() || !s.shapeAsDefault(); }

// One rank's routing, plus the buses and groups it can reach.
struct MixerConfig {
  std::vector<MixerBus> buses;
  std::vector<BusGroup> groups;
  // Indexed by BusId.value, so a bus with no entry simply has no reverb. Kept
  // beside the bus list rather than inside MixerBus because AudioGraph.h is
  // the shared contract with the UI and validator, and a file path is neither
  // of their business.
  std::unordered_map<int, BusReverb> busReverb;
  // Indexed by BusId.value as the rooms are: an output with no entry has no
  // EQ, and no filters, delay or inversion (#1188).
  std::unordered_map<int, VoicingEqSettings> busEq;
  std::unordered_map<int, BusFilters> busFilters;
  // EQ profiles for speakers (#1463): named EQs, the machine's, and the one
  // each pair follows by BusId.value. A pair with a profile has the
  // profile's EQ as its own in busEq; one with none keeps its own.
  std::map<std::string, VoicingEqSettings> eqProfiles;
  std::unordered_map<int, std::string> busProfile;
  // The pairs' room corrections (#1434), by BusId.value as the rooms are.
  std::unordered_map<int, RoomCorrectionSettings> busCorrection;
  const RoomCorrectionSettings* correctionFor(BusId id) const {
    const auto it = busCorrection.find(id.value);
    return it == busCorrection.end() ? nullptr : &it->second;
  }
  const VoicingEqSettings* eqFor(BusId id) const {
    const auto it = busEq.find(id.value);
    return it == busEq.end() ? nullptr : &it->second;
  }
  const BusFilters* filtersFor(BusId id) const {
    const auto it = busFilters.find(id.value);
    return it == busFilters.end() ? nullptr : &it->second;
  }
  const BusReverb* reverbFor(BusId id) const {
    const auto it = busReverb.find(id.value);
    return it == busReverb.end() ? nullptr : &it->second;
  }
  bool anyBusReverb() const {
    for (const auto& [id, r] : busReverb)
      if (r.active()) return true;
    return false;
  }
  // Only ranks the player has actually routed. Anything absent falls back to
  // the simple default, so a fresh organ is audible before anyone opens the
  // mixer -- the same principle as an unmapped MIDI message still playing.
  std::unordered_map<Id, RankRouting> rankRoutings;
  // Where every rank with no route of its own plays: an output, or a speaker
  // group by its id. Saved with the outputs, so it holds for every organ.
  std::variant<BusId, int> defaultDest = BusId{1};

  const MixerBus* bus(BusId id) const {
    for (const auto& b : buses)
      if (b.id == id) return &b;
    return nullptr;
  }

  // Whether output `from` plays into output `to`, through its sends or theirs:
  // a send from `to` into `from` would then close a loop (#1245).
  bool reaches(int from, int to) const {
    std::vector<int> stack{from}, seen;
    while (!stack.empty()) {
      const int b = stack.back();
      stack.pop_back();
      if (b == to) return true;
      if (std::find(seen.begin(), seen.end(), b) != seen.end()) continue;
      seen.push_back(b);
      if (const MixerBus* m = bus(BusId{b}))
        for (int s : m->sends) stack.push_back(s);
    }
    return false;
  }

  const BusGroup* group(int groupId) const {
    for (const auto& g : groups)
      if (g.groupId == groupId) return &g;
    return nullptr;
  }

  // A speaker group that can be played on. One with no output ticked is: the
  // player silenced it. One whose outputs were all removed is not.
  bool groupThere(int groupId) const {
    const BusGroup* const g = group(groupId);
    return g != nullptr && (g->members.empty() || std::any_of(g->members.begin(), g->members.end(),
                                                              [this](BusId m) { return bus(m) != nullptr; }));
  }

  // A rank's own route while the output or the speaker group it names is
  // there, else null: a rank sent to one that was removed follows the default.
  const RankRouting* routeOf(Id rankId) const {
    const auto it = rankRoutings.find(rankId);
    if (it == rankRoutings.end()) return nullptr;
    const auto& dest = it->second.perspectives[0].dest;
    const int* const g = std::get_if<int>(&dest);
    const bool there = g != nullptr ? groupThere(*g)
                                    : std::get<BusId>(dest).value == 1 || bus(std::get<BusId>(dest)) != nullptr;
    return there ? &it->second : nullptr;
  }
  // Where a rank is heard: its route, or the default.
  std::variant<BusId, int> destinationOf(Id rankId) const {
    const RankRouting* const r = routeOf(rankId);
    return r != nullptr ? r->perspectives[0].dest : defaultDest;
  }

  // What a rank plays through. Falls back to the simple 1:1 perspective
  // mapping rather than to silence: an unrouted rank that cannot be heard is
  // indistinguishable from a broken engine.
  RankRouting routingFor(Id rankId) const {
    const auto it = rankRoutings.find(rankId);
    if (it != rankRoutings.end()) return it->second;
    RankRouting r = simpleRoutingForRank(rankId);
    r.perspectives[0].dest = defaultDest;
    return r;
  }

  // A stereo pair on the first two device channels, which is what almost
  // every player actually has. Built rather than assumed so the mixer opens
  // showing something true.
  static MixerConfig stereoDefault() {
    MixerConfig c;
    MixerBus left;
    left.id = BusId{1};
    left.deviceChannels = {0, 1};
    c.buses.push_back(left);
    return c;
  }
};

// --- validation -----------------------------------------------------------
//
// Both queries from the roadmap index. They take a model AND a config,
// because neither can be answered from the organ file alone: what is being
// checked is whether the player's routing covers the organ they loaded.

struct MixerDiagnostics {
  // bus-unrouted-rank: a rank whose primary perspective resolves to no bus, so
  // every pipe in it is silent. The single most expensive mistake a mixer can
  // make, and invisible until someone draws that stop.
  std::vector<Id> unroutedRanks;
  // A bus that nothing reaches a device through: no channels and no sends. Not
  // an error by itself -- a freshly added bus looks like this -- but a rank
  // routed into one is inaudible for a reason that is nowhere on screen.
  std::vector<int> busesWithoutOutput;
  // A rank routed to a bus id the config does not define. Distinct from
  // unrouted: this is a stale reference, usually a bus deleted under a
  // routing, and silently falling back would hide the deletion.
  std::vector<Id> ranksRoutedToMissingBus;

  bool clean() const {
    return unroutedRanks.empty() && busesWithoutOutput.empty() &&
           ranksRoutedToMissingBus.empty();
  }
};

inline MixerDiagnostics validateMixer(const OrganModel& model,
                                      const MixerConfig& config) {
  MixerDiagnostics d;

  for (const auto& b : config.buses)
    if (b.deviceChannels.empty()) d.busesWithoutOutput.push_back(b.id.value);

  // Sorted so two runs over the same organ report in the same order: an
  // unordered_map's order is not stable across builds, and a diagnostic that
  // reshuffles cannot be diffed.
  std::vector<Id> rankIds;
  rankIds.reserve(model.ranks.size());
  for (const auto& [id, rank] : model.ranks) rankIds.push_back(id);
  std::sort(rankIds.begin(), rankIds.end());

  for (Id rankId : rankIds) {
    const RankRouting routing = config.routingFor(rankId);
    const auto& primary = routing.perspectives[0];

    BusId dest{0};
    if (std::holds_alternative<BusId>(primary.dest)) {
      dest = std::get<BusId>(primary.dest);
    } else {
      const BusGroup* g = config.group(std::get<int>(primary.dest));
      if (g == nullptr || g->members.empty()) {
        d.unroutedRanks.push_back(rankId);
        continue;
      }
      // Any member that is there will do for "is this reachable at all";
      // which one a given key lands on is allocateBus's business.
      const auto here = std::find_if(g->members.begin(), g->members.end(),
                                     [&config](BusId m) { return config.bus(m) != nullptr; });
      dest = here != g->members.end() ? *here : g->members.front();
    }

    if (dest.value == 0) {
      d.unroutedRanks.push_back(rankId);
    } else if (config.bus(dest) == nullptr) {
      d.ranksRoutedToMissingBus.push_back(rankId);
    }
  }
  return d;
}

} // namespace mp
