#include "Offers.h"

#include "../mp_audio/OrganExtension.h"
#include "../mp_composite/blend/Choose.h"

#include <algorithm>
#include <set>
#include <sstream>

namespace mp::editor {

namespace {

std::vector<std::string> wordsOf(const std::string& text) {
  std::vector<std::string> out;
  std::istringstream in(composite::plainLetters(text));
  for (std::string w; in >> w;) out.push_back(w);
  return out;
}

}  // namespace

OfferedStop offered(std::string name, std::string division, std::vector<NewStop::Part> ranks, const std::vector<std::string>& rankNames) {
  OfferedStop s;
  s.family = composite::familyOf(name);
  s.footage = composite::footageIn(name);
  s.letters = name + " " + division;
  for (const auto& r : rankNames) {
    if (s.family == "other") s.family = composite::familyOf(r);
    if (s.footage.empty() && s.family != "mixture") s.footage = composite::footageIn(r);
    s.letters += " " + r;
  }
  s.letters = composite::plainLetters(s.letters);
  s.name = std::move(name);
  s.division = std::move(division);
  s.ranks = std::move(ranks);
  return s;
}

std::vector<Pick> matching(const std::vector<Shelf>& shelves, const Wanted& wanted) {
  const auto words = wordsOf(wanted.words);
  std::vector<Pick> first, then;
  for (size_t i = 0; i < shelves.size(); ++i) {
    if (wanted.shelf >= 0 && static_cast<size_t>(wanted.shelf) != i) continue;
    const std::string organ = composite::plainLetters(shelves[i].name);
    for (size_t k = 0; k < shelves[i].stops.size(); ++k) {
      const OfferedStop& s = shelves[i].stops[k];
      if (!wanted.family.empty() && s.family != wanted.family) continue;
      if (!wanted.footage.empty() && s.footage != wanted.footage) continue;
      const auto all = [&](const std::string& in) { return std::all_of(words.begin(), words.end(), [&](const std::string& w) { return in.find(w) != std::string::npos; }); };
      const Pick at{static_cast<int>(i), static_cast<int>(k)};
      if (all(composite::plainLetters(s.name))) first.push_back(at);
      else if (all(s.letters + " " + organ)) then.push_back(at);
    }
  }
  first.insert(first.end(), then.begin(), then.end());
  return first;
}

std::vector<std::string> footagesIn(const std::vector<Shelf>& shelves) {
  std::set<std::string> all;
  for (const auto& shelf : shelves)
    for (const auto& s : shelf.stops)
      if (composite::feet(s.footage) > 0.0) all.insert(s.footage);
  std::vector<std::string> out(all.begin(), all.end());
  std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) { return composite::feet(a) > composite::feet(b); });
  return out;
}

Shelf ownShelf(const EditSession& session) {
  Shelf out;
  out.name = session.look()->organName;
  std::vector<std::pair<Id, Id>> order;  // by division, then by number
  for (const auto& [id, stop] : session.look()->stops) order.emplace_back(stop.divisionId, id);
  std::sort(order.begin(), order.end());
  for (const auto& [division, id] : order) {
    const Stop& stop = session.look()->stops.at(id);
    std::vector<NewStop::Part> ranks;
    std::vector<std::string> names;
    for (const auto& p : session.parts(id)) {
      NewStop::Part part;
      // The same pipes, not a second set of them.
      if (p.rank.added) part.made = p.made;
      else part.rank = p.rank.n;
      part.source = p.source;
      if (p.shift != 0) part.shift = p.shift;
      ranks.push_back(std::move(part));
      names.push_back(p.name);
    }
    if (ranks.empty()) continue;
    const auto d = session.look()->divisions.find(division);
    out.stops.push_back(offered(stop.name, d != session.look()->divisions.end() ? d->second.name : std::string(), std::move(ranks), names));
  }
  return out;
}

std::vector<Shelf> readyShelves(const std::vector<ReadyPanel>& panels) {
  std::vector<Shelf> out;
  for (const auto& panel : panels) {
    if (out.empty() || out.back().name != panel.organ) {
      out.emplace_back();
      out.back().kind = Shelf::Kind::Ready;
      out.back().name = panel.organ;
    }
    for (const auto& stop : panel.stops) {
      std::vector<NewStop::Part> ranks;
      for (const auto& recipe : stop.ranks) {
        NewStop::Part part;
        part.made.recipe = recipe;
        if (stop.from > 0) part.firstKey = stop.from;
        ranks.push_back(std::move(part));
      }
      out.back().stops.push_back(offered(stop.name, panel.name, std::move(ranks)));
    }
  }
  return out;
}

}  // namespace mp::editor
