// The console's expression pedals, learned once for every organ (#1389).
//
// The console file keeps each pedal as a controller binding by order: target
// -1 the first pedal, -2 the second, as the divisional pistons are kept by
// manual. On an organ, pedal n works its n-th swell shoe, the shoes in the
// order of their enclosures; a shoe the organ maps itself keeps its own, the
// exception for that organ, and the player can choose another pedal, or none,
// for a shoe of one organ (#1887).
//
// JUCE-free, for the fast tests.
#pragma once

#include "../mp_core/OrganModel.h"
#include "MidiMap.h"

#include <algorithm>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace mp {

// The pedals a console can name: the Settings page shows this many.
inline constexpr int kConsolePedals = 4;
// The crescendo pedal, beside them: past any swell shoe an organ has, so a
// version that does not know it leaves it alone.
inline constexpr int kConsoleCrescendo = 100;

// The organ's swell shoes, in the order of their enclosures, each once.
inline std::vector<Id> expressionShoes(const OrganModel& m) {
  std::vector<std::pair<Id, Id>> boxes;  // enclosure, its shoe
  for (const auto& [id, e] : m.enclosures)
    if (e.continuousControlId != 0) boxes.emplace_back(id, e.continuousControlId);
  std::sort(boxes.begin(), boxes.end());
  std::vector<Id> shoes;
  for (const auto& b : boxes)
    if (std::find(shoes.begin(), shoes.end(), b.second) == shoes.end()) shoes.push_back(b.second);
  return shoes;
}

// The console's target for pedal n, 1-based, and back: 0 for anything else.
inline Id consolePedalTarget(int n) { return -static_cast<Id>(n); }
inline int consolePedalOf(const MidiBinding& b) {
  return b.targetKind == MidiTargetKind::ContinuousControl && b.targetId < 0 ? static_cast<int>(-b.targetId) : 0;
}

// The values a pedal sends closed and open: closed is the higher one on a
// pedal wired backwards. Two ends the same are refused.
inline std::pair<int, int> pedalEnds(const MidiBinding& b) {
  const int lo = std::min(b.lowValue, b.highValue), hi = std::max(b.lowValue, b.highValue);
  return b.invert ? std::make_pair(hi, lo) : std::make_pair(lo, hi);
}
inline bool setPedalEnds(MidiBinding& b, int closedAt, int openAt) {
  closedAt = std::clamp(closedAt, 0, 127);
  openAt = std::clamp(openAt, 0, 127);
  if (closedAt == openAt) return false;
  b.lowValue = std::min(closedAt, openAt);
  b.highValue = std::max(closedAt, openAt);
  b.invert = closedAt > openAt;
  return true;
}
// One end put where the pedal stands. A pedal wired backwards is closed at
// 127, where the other end starts: that one goes to the opposite side.
inline bool movePedalEnd(MidiBinding& b, bool open, int now) {
  const auto ends = pedalEnds(b);
  int other = open ? ends.first : ends.second;
  if (other == now && (now == 0 || now == 127)) other = 127 - now;
  return open ? setPedalEnds(b, other, now) : setPedalEnds(b, now, other);
}

// A message of the console's map and one of the organ's, the same controller:
// each map numbers its devices its own way, and "any device" covers every one.
inline bool samePedal(const MidiMap& console, MidiSource a, const MidiMap& organ, MidiSource b) {
  const auto any = MidiDeviceMap::kAnyDevice;
  if (a.deviceId != any && b.deviceId != any &&
      console.devices().nameFor(a.deviceId) != organ.devices().nameFor(b.deviceId))
    return false;
  a.deviceId = b.deviceId = any;
  return a == b;
}

// Which of the console's pedals each shoe takes on one organ, by the player's
// choice (#1887): the pedal's number, or 0 for none. A shoe not here takes its
// pedal by order.
using PedalChoices = std::map<Id, int>;

struct PlacedPedal {
  int pedal = 0;
  MidiBinding binding;  // on the shoe, in the console's device numbering
};

// The console's pedals on this organ (MidiMap::bindFrom names the device
// again). `organ` holds the organ's own mapping alone, without the pedals
// placed before.
//
// A shoe the organ maps itself keeps its own, and one with a pedal chosen for
// it takes that one. By order, pedal n goes on the n-th shoe only while this
// organ uses it nowhere else: a pedal learned here for the third box would
// move the first one too (#1887).
inline std::vector<PlacedPedal> consolePedalsOnOrgan(const MidiMap& console, const std::vector<Id>& shoes,
                                                     const MidiMap& organ, Id crescendo = 0,
                                                     const PedalChoices& choices = {}) {
  const auto mapped = [&](Id shoe) { return !organ.bindingsFor(MidiTargetKind::ContinuousControl, shoe).empty(); };
  const auto usedHere = [&](const MidiBinding& b) {
    return std::any_of(organ.bindings().begin(), organ.bindings().end(), [&](const MidiBinding& o) {
      return !MidiMap::isConsoleTarget(o.targetKind) && samePedal(console, b.source, organ, o.source);
    });
  };
  std::set<int> chosen;
  auto takers = shoes;
  if (crescendo != 0) takers.push_back(crescendo);
  for (const Id shoe : takers)
    if (const auto c = choices.find(shoe); c != choices.end() && !mapped(shoe)) chosen.insert(c->second);
  std::vector<PlacedPedal> out;
  const auto place = [&](int n, Id shoe, bool byChoice) {
    for (const auto& b : console.bindings()) {
      if (consolePedalOf(b) != n || (!byChoice && usedHere(b))) continue;
      PlacedPedal p{n, b};
      p.binding.targetId = shoe;
      // Beside whatever else the organ has on that controller.
      p.binding.alongside = byChoice;
      out.push_back(p);
    }
  };
  for (size_t i = 0; i < takers.size(); ++i) {
    if (mapped(takers[i])) continue;
    if (const auto c = choices.find(takers[i]); c != choices.end()) {
      if (c->second > 0) place(c->second, takers[i], true);
      continue;
    }
    const int n = i < shoes.size() ? static_cast<int>(i) + 1 : kConsoleCrescendo;
    if ((n <= kConsolePedals || i >= shoes.size()) && chosen.count(n) == 0) place(n, takers[i], false);
  }
  return out;
}

}  // namespace mp
