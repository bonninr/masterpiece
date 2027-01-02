#pragma once
// Ranks by division and mic position (#1387): the grid of checkboxes that
// picks a surround set's ranks in one click per cell, and the ranks of the
// same stop recorded from the other positions.

#include "OrganModel.h"
#include "Perspectives.h"

#include <algorithm>
#include <cctype>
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
// column for them all. Named by their sliders, the groups carry the division
// too, "pedale close" and "grande organo close": the position word alone,
// or the grid had a column for each division's position, too narrow to read
// (JPIL04, D#1420).
inline std::string matrixPosition(const std::string& perspective) {
  std::string name = perspective;
  const auto open = name.rfind(" (");
  if (open != std::string::npos && open != 0 && name.back() == ')') {
    const auto digits = name.substr(open + 2, name.size() - open - 3);
    if (!digits.empty() && std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; }))
      name = name.substr(0, open);
  }
  // A bracket left is the group's own ("level (a)"): kept whole, unless it
  // names a position, "1. pedale (close)" (the full Alessandria set's
  // windchest groups, JPIL04 #1722).
  if (!name.empty() && name.back() == ')') {
    const auto at = name.rfind('(');
    const std::string inside = at == std::string::npos ? std::string() : name.substr(at + 1, name.size() - at - 2);
    const std::string position = inside.empty() ? std::string() : perspectiveOf(inside);
    return position.empty() ? name : position;
  }
  if (name.empty()) return name;
  if (const std::string position = perspectiveOf(name); !position.empty()) return position;
  // The position word inside a slider's name, "03. audiogroup close level"
  // and "pedale close level" (Alessandria): the one word of the name that
  // names a position.
  std::string found, word;
  for (const char c : name + " ") {
    if (std::isalpha(static_cast<unsigned char>(c)) != 0) { word += c; continue; }
    if (const std::string p = word.empty() ? std::string() : perspectiveOf(word); !p.empty()) {
      if (!found.empty() && found != p) return name;
      found = p;
    }
    word.clear();
  }
  return found.empty() ? name : found;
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
