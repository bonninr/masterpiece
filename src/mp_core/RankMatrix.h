#pragma once
// Ranks by division and mic position (#1387): the grid of checkboxes that
// picks a surround set's ranks in one click per cell, and the ranks of the
// same stop recorded from the other positions.

#include "OrganModel.h"

#include <algorithm>
#include <set>
#include <string>
#include <vector>

namespace mp {

struct RankMatrixRow {
  Id rank = 0;
  int division = -1;        // -1: no division
  std::string perspective;  // empty: recorded from one place
};

struct RankMatrix {
  std::vector<int> divisions;             // in order, each once
  std::vector<std::string> perspectives;  // in order, each once
  // The ranks of one division and position, empty when the set has none there.
  std::vector<Id> ranks(int division, const std::string& perspective) const {
    std::vector<Id> out;
    for (const auto& r : rows)
      if (r.division == division && r.perspective == perspective) out.push_back(r.rank);
    return out;
  }
  // Worth showing: two or more positions.
  bool useful() const { return perspectives.size() >= 2; }
  std::vector<RankMatrixRow> rows;
};

// A position's column name. A set with a slider for each division's position
// names the groups "close", "close (1201)", "close (1202)" (Alessandria): one
// column for them all.
inline std::string matrixPosition(const std::string& perspective) {
  const auto open = perspective.rfind(" (");
  if (open == std::string::npos || open == 0 || perspective.back() != ')') return perspective;
  const auto digits = perspective.substr(open + 2, perspective.size() - open - 3);
  if (digits.empty() || !std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; }))
    return perspective;
  return perspective.substr(0, open);
}

inline RankMatrix rankMatrix(std::vector<RankMatrixRow> rows) {
  RankMatrix m;
  std::set<int> divisions;
  std::set<std::string> perspectives;
  for (auto& r : rows) r.perspective = matrixPosition(r.perspective);
  for (const auto& r : rows) {
    if (r.perspective.empty()) continue;
    divisions.insert(r.division);
    perspectives.insert(r.perspective);
  }
  m.divisions.assign(divisions.begin(), divisions.end());
  m.perspectives.assign(perspectives.begin(), perspectives.end());
  m.rows = std::move(rows);
  return m;
}

// Every rank of every stop that sounds `rank`: the same stop's other mic
// positions, and `rank` itself.
inline std::vector<Id> stopSiblings(const OrganModel& model, Id rank) {
  std::set<Id> out{rank};
  for (const auto& [id, stop] : model.stops) {
    const bool has = std::any_of(stop.ranks.begin(), stop.ranks.end(), [rank](const auto& r) { return r.rankId == rank; });
    if (!has) continue;
    for (const auto& r : stop.ranks) out.insert(r.rankId);
  }
  return {out.begin(), out.end()};
}

}  // namespace mp
