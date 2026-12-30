#include "Choose.h"

#include <algorithm>
#include <sstream>

namespace composite {

std::string plainLetters(const std::string& text) {
  // C3 80 to C3 BF, two letters where one is not enough.
  static const char* const kLatin[64] = {"a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i",
                                         "d", "n", "o", "o", "o", "o", "o", "x", "o", "u", "u", "u", "u", "y", "th", "ss",
                                         "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i",
                                         "d", "n", "o", "o", "o", "o", "o", "/", "o", "u", "u", "u", "u", "y", "th", "y"};
  std::string out;
  for (size_t i = 0; i < text.size(); ++i) {
    const auto c = static_cast<unsigned char>(text[i]);
    const auto next = static_cast<unsigned char>(i + 1 < text.size() ? text[i + 1] : 0);
    if (c == 0xC3 && next >= 0x80 && next <= 0xBF) out += kLatin[next - 0x80], ++i;
    else out += c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : text[i];
  }
  return out;
}

namespace {

std::string footageOf(const SourceOrgan& o, const SourceStop& s) {
  std::string f = footageIn(s.name);
  if (f.empty() && familyOf(s.name) != "mixture")
    for (const SourceStopRank& r : s.ranks)
      if (const SourceRank* k = o.rank(r.rankId); k != nullptr && f.empty()) f = k->footage();
  return f;
}

std::string familyIn(const SourceOrgan& o, const SourceStop& s) {
  std::string f = familyOf(s.name);
  if (f == "other")
    for (const SourceStopRank& r : s.ranks)
      if (const SourceRank* k = o.rank(r.rankId); k != nullptr && f == "other") f = familyOf(speakingRankName(k->name));
  return f;
}

}  // namespace

std::vector<Found> matching(const Composite& c, const SourceShelf& shelf, const Filter& f) {
  std::vector<std::string> words;
  std::istringstream in(plainLetters(f.words));
  for (std::string w; in >> w;) words.push_back(w);
  std::set<std::pair<int, long long>> played;
  if (f.unused)
    for (const Stop& s : c.stops)
      for (const RankUse& u : s.ranks) played.insert({u.source, u.rank});

  std::vector<Found> all;
  for (const SourceRef& ref : c.sources) {
    const auto at = shelf.find(ref.id);
    if (at == shelf.end() || at->second == nullptr || (!f.sources.empty() && f.sources.count(ref.id) == 0)) continue;
    const SourceOrgan& o = *at->second;
    const Positions positions(o);
    const auto speaks = [&](const std::string& names) {
      const std::string plain = plainLetters(names);
      return std::all_of(words.begin(), words.end(), [&](const std::string& w) { return plain.find(w) != std::string::npos; });
    };
    // What is asked of the ranks holds when one of them answers.
    const auto ranksFit = [&](const std::vector<long long>& ranks, bool swapped) {
      bool position = f.position.empty(), tremulant = !f.recordedTremulant || swapped, box = !f.enclosed, free = !f.unused;
      for (const long long id : ranks) {
        const SourceRank* k = o.rank(id);
        if (k == nullptr) continue;
        position = position || positions.of(*k) == f.position;
        tremulant = tremulant || k->sampledTremulant;
        box = box || k->enclosureId != 0;
        free = free || played.count({ref.id, id}) == 0;
      }
      return position && tremulant && box && free;
    };
    std::set<long long> under;
    for (const SourceStop& s : o.stops)
      for (const SourceStopRank& r : s.ranks) under.insert({r.rankId, r.tremulantRankId});
    for (const SourceDivision& d : o.divisions) {
      if ((f.keys == Filter::Keys::Pedal && !d.pedal) || (f.keys == Filter::Keys::Manuals && d.pedal)) continue;
      for (const SourceStop& s : o.stops) {
        if (s.divisionId != d.id || s.ranks.empty()) continue;
        Found found{ref.id, d.id, s.id, {}};
        std::string names = ref.name + " " + d.name + " " + s.name;
        bool swapped = false;
        for (const SourceStopRank& r : s.ranks) {
          swapped = swapped || r.tremulantRankId != 0;
          if (std::find(found.ranks.begin(), found.ranks.end(), r.rankId) != found.ranks.end()) continue;
          found.ranks.push_back(r.rankId);
          if (const SourceRank* k = o.rank(r.rankId)) names += " " + k->name;
        }
        if (!speaks(names)) continue;
        if (!f.family.empty() && familyIn(o, s) != f.family) continue;
        if (!f.footage.empty() && (f.footage == "mixture" ? familyIn(o, s) != "mixture" : footageOf(o, s) != f.footage)) continue;
        if (!ranksFit(found.ranks, swapped)) continue;
        all.push_back(std::move(found));
      }
    }
    if (f.keys != Filter::Keys::Any) continue;
    for (const SourceRank& k : o.ranks) {
      if (k.noise || k.pipes == 0 || under.count(k.id) != 0) continue;
      const std::string name = speakingRankName(k.name);
      if (!speaks(ref.name + " " + k.name) || (!f.family.empty() && familyOf(name) != f.family)) continue;
      if (!f.footage.empty() && (f.footage == "mixture" ? familyOf(name) != "mixture" : k.footage() != f.footage)) continue;
      if (ranksFit({k.id}, false)) all.push_back({ref.id, 0, 0, {k.id}});
    }
  }
  return all;
}

std::vector<std::string> footagesIn(const SourceShelf& shelf) {
  std::set<std::string> all;
  for (const auto& [id, o] : shelf)
    if (o != nullptr)
      for (const SourceStop& s : o->stops)
        if (const std::string f = footageOf(*o, s); feet(f) > 0.0) all.insert(f);
  std::vector<std::string> out(all.begin(), all.end());
  std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) { return feet(a) > feet(b); });
  return out;
}

std::vector<std::string> positionsIn(const SourceShelf& shelf) {
  std::set<std::string> all;
  for (const auto& [id, o] : shelf)
    if (o != nullptr)
      for (const auto& [name, count] : o->perspectives()) all.insert(name);
  return {all.begin(), all.end()};
}

}  // namespace composite
