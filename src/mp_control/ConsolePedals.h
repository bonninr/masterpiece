// The console's expression pedals, learned once for every organ (#1389).
//
// The console file keeps each pedal as a controller binding by order: target
// -1 the first pedal, -2 the second, as the divisional pistons are kept by
// manual. On an organ, pedal n works its n-th swell shoe, the shoes in the
// order of their enclosures; a shoe the organ maps itself keeps its own, the
// exception for that organ.
//
// JUCE-free, for the fast tests.
#pragma once

#include "../mp_core/OrganModel.h"
#include "MidiMap.h"

#include <algorithm>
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

// The console's pedals on this organ: each onto its shoe, in the console's
// device numbering (MidiMap::bindFrom names the device again). A shoe the
// organ maps itself, and a pedal past the organ's shoes, are left out.
inline std::vector<MidiBinding> consolePedalsOnOrgan(const MidiMap& console, const std::vector<Id>& shoes,
                                                     const MidiMap& organ, Id crescendo = 0) {
  std::vector<MidiBinding> out;
  for (const auto& b : console.bindings()) {
    const int n = consolePedalOf(b);
    if (n <= 0 || (n != kConsoleCrescendo && n > static_cast<int>(shoes.size()))) continue;
    const Id shoe = n == kConsoleCrescendo ? crescendo : shoes[static_cast<size_t>(n - 1)];
    if (shoe == 0) continue;
    if (!organ.bindingsFor(MidiTargetKind::ContinuousControl, shoe).empty()) continue;
    MidiBinding here = b;
    here.targetId = shoe;
    out.push_back(here);
  }
  return out;
}

}  // namespace mp
