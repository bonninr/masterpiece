#include "Perspectives.h"

#include <algorithm>
#include <cctype>
#include <set>

namespace mp {
namespace {

std::string lowerTrim(std::string s) {
  const auto notSpace = [](unsigned char c) { return !std::isspace(c); };
  s.erase(s.begin(), std::find_if(s.begin(), s.end(), notSpace));
  s.erase(std::find_if(s.rbegin(), s.rend(), notSpace).base(), s.end());
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// Words that name where the microphones stood and nothing else. "Front" or
// "Rear" could never be a stop's own name; "Echo" or "Solo" could, and are
// not here.
const std::set<std::string>& positions() {
  static const std::set<std::string> words = {
      "close",  "direct", "near",     "dry",     "front",   "middle", "mid",
      "diffuse", "rear",  "far",      "back",    "surround", "ambient", "ambience",
      "distant", "wet",   "gallery",  "nave",    "center",  "centre",  "room",   "hall",
      "semidry",
      // German and French.
      "nah",     "vorne", "mitte",    "hinten",  "proche",  "lointain"};
  return words;
}

// One letter added, dropped, changed, or two neighbours swapped.
bool oneEditApart(const std::string& a, const std::string& b) {
  if (a == b) return false;
  const std::string& s = a.size() <= b.size() ? a : b;
  const std::string& l = a.size() <= b.size() ? b : a;
  if (l.size() - s.size() > 1) return false;
  size_t i = 0;
  while (i < s.size() && s[i] == l[i]) ++i;
  if (s.size() == l.size())
    return s.compare(i + 1, std::string::npos, l, i + 1, std::string::npos) == 0 ||
           (i + 1 < s.size() && s[i] == l[i + 1] && s[i + 1] == l[i] &&
            s.compare(i + 2, std::string::npos, l, i + 2, std::string::npos) == 0);
  return s.compare(i, std::string::npos, l, i + 1, std::string::npos) == 0;
}

// The position a word names: the word itself, or the position word it
// misses by one letter ("Difuse: 1. Principal 8", Chemnitz; "Direkt").
// Long words only: a short word a letter off a position is often a stop's
// own ("Mixte").
std::string positionWord(const std::string& word) {
  if (positions().count(word) != 0) return word;
  if (word.size() < 6) return {};
  for (const auto& p : positions())
    if (p.size() >= 6 && oneEditApart(word, p)) return p;
  return {};
}

// The text with each misspelt position word written right, so "Difuse" and
// "Diffuse" ranks are one perspective.
std::string spelledRight(const std::string& text) {
  std::string out, word;
  for (const char c : text + " ") {
    if (std::isalpha(static_cast<unsigned char>(c))) { word += c; continue; }
    const std::string w = positionWord(word);
    out += w.empty() ? word : w;
    out += c;
    word.clear();
  }
  out.pop_back();
  return out;
}

}  // namespace

std::string perspectiveOf(const std::string& rankName) {
  const std::string name = lowerTrim(rankName);
  // A prefix before a colon, when it names a position: "Rear: Ped Octave 4",
  // "Front (Diffuse): HW Fagott 16 (tremmed)" (Buckeburg). It comes first,
  // because the bracket at the end of such a name is the stop's own. A
  // prefix naming no position ("HW: Principal 8") is a division, not this.
  const auto colon = name.find(':');
  if (colon != std::string::npos) {
    const std::string prefix = lowerTrim(name.substr(0, colon));
    std::string word;
    for (const char c : prefix + " ") {
      if (std::isalpha(static_cast<unsigned char>(c))) { word += c; continue; }
      if (!positionWord(word).empty()) return spelledRight(prefix);
      word.clear();
    }
  }
  if (!name.empty() && name.back() == ')') {
    const auto open = name.rfind('(');
    if (open != std::string::npos) {
      std::string p = lowerTrim(name.substr(open + 1, name.size() - open - 2));
      // A tremulant recorded from a position belongs to that position:
      // "(rear tremmed)" (Rotterdam), "(rear, tremmed)" (Pinerolo) are rear.
      for (const char* trem : {"tremmed", "tremulant", "trem"}) {
        const std::string t = trem;
        if (p.size() > t.size() && p.compare(p.size() - t.size(), t.size(), t) == 0) {
          std::string rest = p.substr(0, p.size() - t.size());
          if (rest.back() == ' ' || rest.back() == ',') {
            while (!rest.empty() && (rest.back() == ' ' || rest.back() == ',')) rest.pop_back();
            if (!rest.empty()) p = lowerTrim(rest);
          }
          break;
        }
      }
      return spelledRight(p);
    }
  }
  // The last word, after a space, a dash or an underscore.
  const auto cut = name.find_last_of(" -_");
  const std::string last = cut == std::string::npos ? name : name.substr(cut + 1);
  return positionWord(last);
}

namespace {

// The level control every layer of a rank answers to, or 0 when they differ
// or name none.
Id levelControlOf(const Rank& rank) {
  Id found = 0;
  for (const auto& pipe : rank.pipes)
    for (const auto& layer : pipe.layers) {
      if (layer.ampScalingControlId == 0 || (found != 0 && layer.ampScalingControlId != found)) return 0;
      found = layer.ampScalingControlId;
    }
  return found;
}

// The words before a rank name's first colon, past its number: "close" for
// "028. Close: Sw. Open Diapason 8". Empty when the name has no colon.
std::string prefixOf(const std::string& rankName) {
  const std::string name = lowerTrim(rankName);
  const auto colon = name.find(':');
  if (colon == std::string::npos) return {};
  size_t start = 0;
  while (start < colon && std::isdigit(static_cast<unsigned char>(name[start]))) ++start;
  if (start > 0) {
    if (start < colon && name[start] == '.') ++start;
    if (start == colon || !std::isspace(static_cast<unsigned char>(name[start]))) start = 0;
  }
  return lowerTrim(name.substr(start, colon - start));
}

// The prefix every rank of the group carries, or empty.
std::string commonPrefixOf(const OrganModel& model, const std::vector<Id>& ranks) {
  if (ranks.empty()) return {};
  const std::string p = prefixOf(model.ranks.at(ranks.front()).name);
  for (const Id r : ranks)
    if (prefixOf(model.ranks.at(r).name) != p) return {};
  return p;
}

// A surround set gives each microphone position a level slider of its own
// (Buckeburg: "Volume Direct chan.", "Volume Diffuse chan.", "Volume Distant
// chan."), and every layer of a rank answers to one. That is the organ's own
// account of its perspectives, whatever the ranks are called. A set can give
// each division a slider too; perspectives record the SAME stops, divisions
// different ones, so most stops must draw ranks from two groups or more.
std::map<std::string, std::vector<Id>> byLevelControl(const OrganModel& model, size_t floor) {
  std::map<Id, std::vector<Id>> groups;
  for (const auto& [rankId, rank] : model.ranks)
    if (const Id c = levelControlOf(rank); c != 0) groups[c].push_back(rankId);
  // Groups too small to establish that the organ has perspectives, kept
  // aside: once the large ones have, a small one recorded for part of the
  // organ is one too (#260).
  std::map<Id, std::vector<Id>> small;
  for (auto it = groups.begin(); it != groups.end();) {
    if (it->second.size() >= floor) { ++it; continue; }
    if (it->second.size() >= 3) small.insert(*it);
    it = groups.erase(it);
  }
  if (groups.size() < 2) return {};

  std::map<Id, Id> groupOfRank;
  for (const auto& [c, ranks] : groups)
    for (const Id r : ranks) groupOfRank[r] = c;
  size_t stops = 0, spanning = 0;
  for (const auto& [stopId, stop] : model.stops) {
    std::set<Id> touched;
    for (const auto& e : stop.ranks)
      if (const auto it = groupOfRank.find(e.rankId); it != groupOfRank.end()) touched.insert(it->second);
    if (touched.empty()) continue;
    ++stops;
    if (touched.size() >= 2) ++spanning;
  }
  if (spanning * 2 <= stops) return {};

  // A small group whose ranks carry the prefix every rank of one large group
  // carries belongs to that position (#1304). Sherborne gives each position's
  // Swell a slider of its own, the mix through the swell box: 12 ranks each,
  // under the tenth, numbered "028. Close: Sw. Open Diapason 8" and "100.
  // Main: ...". Left out of every group, the Swell's Main and Surround ranks
  // loaded with the Close alone.
  std::map<std::string, Id> largeByPrefix;
  std::set<std::string> sharedPrefixes;
  for (const auto& [c, ranks] : groups) {
    const std::string p = commonPrefixOf(model, ranks);
    if (p.empty()) continue;
    if (!largeByPrefix.emplace(p, c).second) sharedPrefixes.insert(p);
  }
  for (const auto& p : sharedPrefixes) largeByPrefix.erase(p);
  for (auto it = small.begin(); it != small.end();) {
    const auto large = largeByPrefix.find(commonPrefixOf(model, it->second));
    if (large == largeByPrefix.end()) { ++it; continue; }
    auto& into = groups[large->second];
    into.insert(into.end(), it->second.begin(), it->second.end());
    it = small.erase(it);
  }

  // A small group joins when every rank in it names the same position:
  // Ashton's Rear has a slider of its own and covers the Great alone, 11
  // ranks of 211, under the tenth the large ones need. A group that names
  // no position (a noise, a division) stays out.
  for (auto& [c, ranks] : small) {
    const std::string name = perspectiveOf(model.ranks.at(ranks.front()).name);
    if (name.empty()) continue;
    bool agree = true;
    for (const Id r : ranks) agree = agree && perspectiveOf(model.ranks.at(r).name) == name;
    if (agree) groups[c] = std::move(ranks);
  }

  // Named as the rank names put it when they all agree ("rear"), so a choice
  // saved by name still applies; else by the slider.
  std::map<std::string, std::vector<Id>> named;
  for (auto& [c, ranks] : groups) {
    std::string name = perspectiveOf(model.ranks.at(ranks.front()).name);
    for (const Id r : ranks)
      if (perspectiveOf(model.ranks.at(r).name) != name) name.clear();
    if (name.empty()) {
      const auto it = model.continuousControls.find(c);
      name = it != model.continuousControls.end() && !lowerTrim(it->second.name).empty()
                 ? lowerTrim(it->second.name)
                 : "level " + std::to_string(c);
    }
    if (named.count(name) != 0) name += " (" + std::to_string(c) + ")";
    std::sort(ranks.begin(), ranks.end());
    named[name] = std::move(ranks);
  }
  return named;
}

}  // namespace

std::map<std::string, std::vector<Id>> perspectivesOf(const OrganModel& model) {
  // A perspective is a large share of the organ: a tenth of the ranks at the
  // least, and never fewer than three. Of the recorded ranks: one the program
  // makes (Rank::generated) was heard from nowhere.
  const size_t recorded = static_cast<size_t>(std::count_if(
      model.ranks.begin(), model.ranks.end(), [](const auto& r) { return !r.second.generated; }));
  const size_t floor = std::max<size_t>(3, recorded / 10);
  if (auto byLevel = byLevelControl(model, floor); !byLevel.empty()) return byLevel;

  // Names alone can mislead: a drawstop's action noise recorded as it is
  // drawn and put in, "Stop Fluit 4 (on)" and "(off)", names no microphone
  // position, and no stop plays it. A position's group holds stops' ranks;
  // its noises recorded from there go with it.
  std::set<Id> played;
  for (const auto& [stopId, stop] : model.stops) {
    (void)stopId;
    for (const auto& e : stop.ranks) {
      if (const auto r = model.ranks.find(e.rankId); r != model.ranks.end() && r->second.generated) continue;
      played.insert(e.rankId);
      if (e.alternateRankId != 0) played.insert(e.alternateRankId);
    }
  }
  // A set wired through its switches lists no rank under any stop: each
  // pipe names the switch that opens its pallet (Pinerolo). There, a rank
  // whose pipes have one is played.
  if (played.empty())
    for (const auto& [rankId, rank] : model.ranks)
      if (std::any_of(rank.pipes.begin(), rank.pipes.end(),
                      [](const Pipe& p) { return p.palletSwitchId != 0; }))
        played.insert(rankId);
  std::map<std::string, std::vector<Id>> groups;
  for (const auto& [rankId, rank] : model.ranks) {
    if (rank.generated) continue;
    const std::string p = perspectiveOf(rank.name);
    if (!p.empty()) groups[p].push_back(rankId);
  }
  const auto unplayed = [&](const std::vector<Id>& ranks) {
    return std::none_of(ranks.begin(), ranks.end(), [&](Id r) { return played.count(r) != 0; });
  };
  for (auto it = groups.begin(); it != groups.end();)
    it = it->second.size() < floor || unplayed(it->second) ? groups.erase(it) : std::next(it);
  if (groups.size() < 2) groups.clear();
  for (auto& [name, ids] : groups) std::sort(ids.begin(), ids.end());
  if (!groups.empty()) return groups;
  return windchestsOf(model);
}

std::map<std::string, std::vector<Id>> windchestsOf(const OrganModel& model) {
  std::map<std::string, std::vector<Id>> groups;
  for (const auto& [rankId, name] : model.rankWindchests)
    if (model.ranks.count(rankId) != 0) groups[name].push_back(rankId);
  if (groups.size() < 2) groups.clear();
  for (auto& [name, ids] : groups) std::sort(ids.begin(), ids.end());
  return groups;
}

bool groupedByWindchest(const OrganModel& model) {
  if (model.rankWindchests.empty()) return false;
  const auto groups = perspectivesOf(model);
  return !groups.empty() && groups == windchestsOf(model);
}

std::map<Id, std::string> perspectiveByRank(const OrganModel& model) {
  std::map<Id, std::string> by;
  for (const auto& [name, ranks] : perspectivesOf(model))
    for (Id id : ranks) by[id] = name;
  return by;
}

}  // namespace mp
