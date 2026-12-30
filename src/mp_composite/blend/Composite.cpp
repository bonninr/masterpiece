#include "Composite.h"

#include "Utf8Path.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <utility>
#include <sstream>
#include <map>
#include <set>

namespace composite {

namespace {

constexpr int kMostManuals = 6;
constexpr const char* kColours[] = {"#8a8f98", "#3f7d4e", "#b08a2e", "#3a5f9a", "#7a4a8c", "#a23b36", "#5a8f8f"};
constexpr const char* kManualNames[] = {"Great", "Swell", "Choir", "Solo", "Echo", "Bombarde"};

std::string num(double v) {
  char b[40];
  std::snprintf(b, sizeof b, "%.6g", v);
  return b;
}

// Row fields by name, in the full form.
struct Put {
  Row row;
  Put& operator()(std::string_view name, const std::string& v) {
    row.set(nameId(name), v);
    return *this;
  }
  Put& operator()(std::string_view name, const char* v) { return (*this)(name, std::string(v)); }
  Put& operator()(std::string_view name, long long v) { return (*this)(name, std::to_string(v)); }
  Put& operator()(std::string_view name, int v) { return (*this)(name, std::to_string(v)); }
  Put& operator()(std::string_view name, double v) { return (*this)(name, num(v)); }
  Put& operator()(std::string_view name, bool v) { return (*this)(name, v ? "Y" : "N"); }
};

struct Get {
  const Row& row;
  std::string text(std::string_view name, const char* fallback = "") const {
    const std::string* v = row.find(nameId(name));
    return v != nullptr ? *v : fallback;
  }
  long long integer(std::string_view name, long long fallback = 0) const {
    const std::string* v = row.find(nameId(name));
    if (v == nullptr || v->empty()) return fallback;
    char* end = nullptr;
    const long long n = std::strtoll(v->c_str(), &end, 10);
    return end == v->c_str() ? fallback : n;
  }
  int whole(std::string_view name, int fallback = 0) const { return static_cast<int>(integer(name, fallback)); }
  double number(std::string_view name, double fallback = 0.0) const {
    const std::string* v = row.find(nameId(name));
    if (v == nullptr || v->empty()) return fallback;
    char* end = nullptr;
    const double d = std::strtod(v->c_str(), &end);
    return end == v->c_str() || !std::isfinite(d) ? fallback : d;
  }
  bool flag(std::string_view name, bool fallback = false) const {
    const std::string* v = row.find(nameId(name));
    return v == nullptr || v->empty() ? fallback : v->front() == 'Y';
  }
};

const SourceOrgan* organOf(const SourceShelf& shelf, int source) {
  const auto it = shelf.find(source);
  return it != shelf.end() ? it->second.get() : nullptr;
}

// The part of `r` its division has keys for and its rank has pipes for.
bool clipped(NoteRange& r, const Division& d, const SourceRank& k) {
  int first = std::max(r.first, d.firstNote);
  int last = std::min(r.first + r.notes, d.firstNote + d.keys) - 1;
  if (k.lowestNote >= 0) first = std::max(first, k.lowestNote - r.shift);
  if (k.highestNote >= 0) last = std::min(last, k.highestNote - r.shift);
  if (last < first) return false;
  r = {first, last - first + 1, r.shift};
  return true;
}

// What a rank sounds under a stop: its own name, and its length once the
// place it is played at and its tuning are counted. A composite sounds one
// recording as another by playing it three notes up and tuning it down by as
// much, which leaves its length as it was.
struct Voice {
  std::string name, footage;
  bool operator==(const Voice&) const = default;
};

Voice voiceOf(const SourceRank& k, int shift) {
  Voice v{speakingRankName(k.name), {}};
  std::string says = footageIn(v.name);
  // "Principal 16, 8" names two; the harmonic number tells which it is.
  std::string bare = v.name;
  for (std::string f = says; !f.empty(); f = footageIn(bare)) {
    if (f == k.footage()) says = f;
    std::string less = nameWithoutFootage(bare);
    if (less == bare) break;
    for (const char* joint : {" und", " and", " et", " &", " +"})
      if (const size_t n = std::char_traits<char>::length(joint); less.size() > n && less.compare(less.size() - n, n, joint) == 0) {
        less.resize(less.size() - n);
        break;
      }
    bare = less;
    // "Mixtur 4-5f." keeps its count of ranks: only a length at the end goes.
    if (bare.empty() || (std::isdigit(static_cast<unsigned char>(bare.back())) == 0 && bare.back() != '\'')) break;
  }
  v.name = bare;
  double length = feet(says);
  if (length <= 0.0 && familyOf(bare) != "mixture" && k.harmonicNumber > 0.0) length = 64.0 / k.harmonicNumber;
  if (length <= 0.0) return v;
  // A set recorded at another pitch, or a chest tuned to match one, is still
  // of its length: up to two semitones beside an octave is that octave.
  int semitones = static_cast<int>(std::lround(shift + k.cents / 100.0));
  const int beside = ((semitones % 12) + 12) % 12;
  if (beside <= 2) semitones -= beside;
  else if (beside == 11 || (beside == 10 && semitones < 12)) semitones += 12 - beside;
  const int octaves = static_cast<int>(std::floor(semitones / 12.0));
  double ratio = std::pow(2.0, octaves);
  switch (semitones - 12 * octaves) {  // the partials a mutation plays
    case 4: ratio *= 5.0 / 4.0; break;
    case 7: ratio *= 3.0 / 2.0; break;
    case 10: ratio *= 7.0 / 4.0; break;
    default: break;
  }
  SourceRank at;
  at.harmonicNumber = 64.0 / length * ratio;
  v.footage = at.footage();
  return v;
}

// The different voices of a stop, the longest first; microphone positions of
// one rank are one voice.
std::vector<Voice> voicesOf(const SourceOrgan& organ, const std::vector<RankUse>& ranks) {
  std::vector<Voice> voices;
  for (const RankUse& u : ranks) {
    const SourceRank* k = organ.rank(u.rank);
    if (k == nullptr || u.ranges.empty()) continue;
    int lowest = u.ranges.front().first;
    for (const NoteRange& r : u.ranges) lowest = std::min(lowest, r.first);
    for (const NoteRange& r : u.ranges) {
      if (r.first != lowest) continue;
      Voice v = voiceOf(*k, r.shift);
      if (std::find(voices.begin(), voices.end(), v) == voices.end()) voices.push_back(std::move(v));
    }
  }
  // A mixture breaks back along the keys: it has the voices of one key, the
  // fullest and of those the nearest to the middle.
  if (voices.size() > 2) {
    std::vector<Voice> fullest;
    for (int n = 0; n < 64; ++n) {
      const int key = 60 + (n % 2 == 0 ? n / 2 : -(n + 1) / 2);
      std::vector<Voice> here;
      for (const RankUse& u : ranks)
        if (const SourceRank* k = organ.rank(u.rank); k != nullptr)
          for (const NoteRange& r : u.ranges)
            if (key >= r.first && key < r.first + r.notes)
              if (Voice v = voiceOf(*k, r.shift); std::find(here.begin(), here.end(), v) == here.end()) here.push_back(std::move(v));
      if (here.size() > fullest.size()) fullest = std::move(here);
    }
    if (!fullest.empty()) voices = std::move(fullest);
  }
  std::stable_sort(voices.begin(), voices.end(), [](const Voice& a, const Voice& b) { return feet(a.footage) > feet(b.footage); });
  return voices;
}

// The pitch a stop sounds at: its longest voice's.
std::string footageOfRanks(const SourceOrgan& organ, const std::vector<RankUse>& ranks) {
  const std::vector<Voice> voices = voicesOf(organ, ranks);
  return voices.empty() ? std::string{} : voices.front().footage;
}

// A name for a stop whose definition gives it only a place, "II-7".
std::string nameFromRanks(const SourceOrgan& organ, const std::vector<RankUse>& ranks, std::string& footage) {
  const std::vector<Voice> voices = voicesOf(organ, ranks);
  footage.clear();
  if (voices.empty()) return {};
  const Voice& a = voices.front();
  const auto whole = [](const Voice& v) { return v.footage.empty() ? v.name : v.name + " " + v.footage; };
  // A fifth over a 16' or a 32' makes the ear hear the octave below.
  if (voices.size() <= 3 && feet(a.footage) >= 16.0 && std::fabs(feet(voices[std::min<size_t>(1, voices.size() - 1)].footage) - feet(a.footage) / 1.5) < 0.05) {
    footage = std::to_string(static_cast<int>(std::lround(2.0 * feet(a.footage))));
    return "Resultant " + footage;
  }
  if (voices.size() > 2) return "Mixture " + std::string(voices.size() <= 8 ? roman(static_cast<int>(voices.size())) : "");
  footage = a.footage;
  if (voices.size() == 1) return whole(a);
  const Voice& b = voices.back();
  if (a.name == b.name) return a.name + " " + a.footage + " + " + b.footage;
  return whole(a) + " + " + whole(b);
}

// The stops of a source that are none of its own. A composite leaves places for
// stops to come. Its definition must give each
// a rank, so all of them carry the same one: a set of ranks that four or more
// nameless stops share is no stop. The lowest place keeps it, unless another
// stop already draws those ranks.
std::set<long long> emptyPlaces(const SourceOrgan& organ) {
  using Drawn = std::set<std::pair<long long, int>>;
  std::map<Drawn, std::vector<const SourceStop*>> same;
  std::vector<std::pair<const SourceStop*, Drawn>> all;
  std::set<long long> out;
  for (const SourceStop& s : organ.stops) {
    if (s.unused && isPlaceName(s.name)) {
      out.insert(s.id);
      continue;
    }
    Drawn d;
    for (const SourceStopRank& r : s.ranks) d.insert({r.rankId, r.shift});
    if (d.empty()) continue;
    if (isPlaceName(s.name)) same[d].push_back(&s);
    all.emplace_back(&s, std::move(d));
  }
  for (const auto& [drawn, stops] : same) {
    if (stops.size() < 4) continue;
    const bool elsewhere = std::any_of(all.begin(), all.end(), [&](const auto& other) {
      return other.second.size() > drawn.size() && std::includes(other.second.begin(), other.second.end(), drawn.begin(), drawn.end());
    });
    const auto place = [](const SourceStop* s) {
      size_t at = s->name.size();
      while (at > 0 && std::isdigit(static_cast<unsigned char>(s->name[at - 1]))) --at;
      return std::atoi(s->name.c_str() + at);
    };
    const SourceStop* kept = elsewhere ? nullptr : *std::min_element(stops.begin(), stops.end(), [&](auto* a, auto* b) { return place(a) < place(b); });
    for (const SourceStop* s : stops)
      if (s != kept) out.insert(s->id);
    // And the same ranks octaves down, where they have no pipes.
    for (const auto& [s, other] : all) {
      if (!isPlaceName(s->name) || other.size() != drawn.size()) continue;
      if (std::equal(drawn.begin(), drawn.end(), other.begin(), [](const auto& a, const auto& b) { return a.first == b.first && b.second <= a.second - 12; }))
        out.insert(s->id);
    }
  }
  // A key's action noise, and a copy of a stop that a crescendo pedal draws.
  std::map<std::pair<long long, Drawn>, const SourceStop*> first;
  for (const auto& [s, drawn] : all) {
    std::string low;
    for (const char c : s->name) low += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (low.find("noise") != std::string::npos) out.insert(s->id);
    const auto [it, isNew] = first.insert({{s->divisionId, drawn}, s});
    if (!isNew && low.find("(cresc") != std::string::npos) out.insert(s->id);
  }
  return out;
}

}  // namespace

int Coupler::id() const {
  // from and to are 1 to 7; the pitch's place is 0 to 2, the kind 0 to 3.
  return from * 1000 + to * 100 + static_cast<int>(kind) * 10 + (shift < 0 ? 0 : shift == 0 ? 1 : 2);
}

Composite Composite::make(const std::string& name, int manuals) {
  Composite c;
  c.name = name;
  c.packageId = privatePackageId(name);
  Division pedal;
  pedal.id = 1;
  pedal.name = "Pedal";
  pedal.pedal = true;
  pedal.keys = 32;
  pedal.colour = kColours[0];
  c.divisions.push_back(pedal);
  for (int i = 0; i < std::clamp(manuals, 1, kMostManuals); ++i) c.addManual();
  return c;
}

const SourceRef* Composite::source(int id) const {
  for (const SourceRef& s : sources)
    if (s.id == id) return &s;
  return nullptr;
}
SourceRef* Composite::source(int id) { return const_cast<SourceRef*>(std::as_const(*this).source(id)); }
const Division* Composite::division(int id) const {
  for (const Division& d : divisions)
    if (d.id == id) return &d;
  return nullptr;
}
Division* Composite::division(int id) { return const_cast<Division*>(std::as_const(*this).division(id)); }
const Stop* Composite::stop(int id) const {
  for (const Stop& s : stops)
    if (s.id == id) return &s;
  return nullptr;
}
Stop* Composite::stop(int id) { return const_cast<Stop*>(std::as_const(*this).stop(id)); }

std::vector<const Stop*> Composite::stopsOf(int division) const {
  std::vector<const Stop*> out;
  for (const Stop& s : stops)
    if (s.division == division) out.push_back(&s);
  return out;
}

int Composite::manuals() const {
  int n = 0;
  for (const Division& d : divisions) n += d.pedal ? 0 : 1;
  return n;
}

int Composite::addSource(const SourceOrgan& organ) {
  const std::string& place = organ.archive.empty() ? organ.path : organ.archive;
  for (const SourceRef& s : sources)
    if (s.path == place && s.inside == organ.inside) return s.id;
  SourceRef s;
  s.id = nextSource++;
  s.name = organ.name.empty() ? mp::utf8Of(mp::pathOf(organ.path).stem()) : organ.name;
  s.path = place;
  s.inside = organ.inside;
  s.format = organ.format;
  s.organId = organ.organId;
  sources.push_back(s);
  return s.id;
}

bool Composite::removeSource(int id) {
  if (source(id) == nullptr) return false;
  for (Stop& s : stops) std::erase_if(s.ranks, [&](const RankUse& u) { return u.source == id; });
  std::erase_if(stops, [](const Stop& s) { return s.ranks.empty(); });
  std::erase_if(sources, [&](const SourceRef& s) { return s.id == id; });
  return true;
}

int Composite::addManual(const std::string& name) {
  const int n = manuals();
  if (n >= kMostManuals) return 0;
  Division d;
  d.id = 2 + n;
  d.name = name.empty() ? kManualNames[n] : name;
  d.colour = kColours[d.id - 1];
  divisions.push_back(d);
  return d.id;
}

bool Composite::removeManual(int id) {
  if (divisions.size() <= 2 || divisions.back().id != id) return false;
  std::erase_if(stops, [&](const Stop& s) { return s.division == id; });
  divisions.pop_back();
  std::erase_if(couplerTicks, [&](const auto& t) { return t.first / 1000 == id || t.first / 100 % 10 == id; });
  return true;
}

int Composite::addMade(Stop s) {
  s.id = nextStop++;
  if (s.family.empty()) s.family = familyOf(s.name);
  if (s.footage.empty()) s.footage = footageIn(s.name);
  // After the last stop of its division, so the order on the page is the
  // order stops were added in.
  size_t at = stops.size();
  for (size_t i = stops.size(); i-- > 0;)
    if (stops[i].division == s.division) {
      at = i + 1;
      break;
    }
  const int id = s.id;
  stops.insert(stops.begin() + static_cast<std::ptrdiff_t>(at), std::move(s));
  return id;
}

int Composite::addStop(const SourceShelf& shelf, int source, long long stopId, int to, std::string& error) {
  const SourceOrgan* organ = organOf(shelf, source);
  const Division* d = division(to);
  const SourceStop* from = organ != nullptr ? organ->stop(stopId) : nullptr;
  if (from == nullptr || d == nullptr) {
    error = organ == nullptr ? "the source organ is not open" : from == nullptr ? "no such stop in the source" : "no such division";
    return 0;
  }
  Stop s;
  s.name = from->name;
  s.division = to;
  // A stop of a manual with other lowest keys, or of a pedal played on a
  // manual, keeps its notes: middle C stays middle C.
  for (const SourceStopRank& r : from->ranks) {
    const SourceRank* k = organ->rank(r.rankId);
    if (k == nullptr || k->pipes == 0 || k->noise) continue;
    NoteRange range{r.firstNote, r.notes, r.shift};
    if (!clipped(range, *d, *k)) continue;
    RankUse* same = nullptr;
    for (RankUse& u : s.ranks)
      if (u.rank == r.rankId && u.tremulantRank == r.tremulantRankId) same = &u;
    if (same != nullptr) same->ranges.push_back(range);
    else s.ranks.push_back({source, r.rankId, r.tremulantRankId, {range}, 0.0, 0.0});
  }
  if (s.ranks.empty()) {
    error = "\"" + from->name + "\" sounds no pipe of its own on these keys";
    return 0;
  }
  std::string rest;
  if (isPlaceName(s.name, &rest)) {
    s.name = rest.empty() ? nameFromRanks(*organ, s.ranks, s.footage) : rest;
    if (s.name.empty()) s.name = from->name;
    if (!rest.empty()) s.footage = familyOf(rest) == "mixture" ? std::string{} : footageOfRanks(*organ, s.ranks);
  } else {
    s.name = stopLabel(s.name);
    s.footage = footageIn(s.name);
    if (s.footage.empty() && familyOf(s.name) != "mixture") s.footage = footageOfRanks(*organ, s.ranks);
  }
  if (Division* mine = division(to); !mine->enclosed)
    for (const RankUse& u : s.ranks)
      if (organ->rank(u.rank)->enclosureId != 0) mine->enclosed = true;
  return addMade(std::move(s));
}

std::vector<int> Composite::addDivision(const SourceShelf& shelf, int source, long long from, int to) {
  std::vector<int> made;
  const SourceOrgan* organ = organOf(shelf, source);
  if (organ == nullptr) return made;
  std::string ignored;
  const std::set<long long> empty = emptyPlaces(*organ);
  for (const SourceStop& s : organ->stops)
    if (s.divisionId == from && !s.ranks.empty() && empty.count(s.id) == 0)
      if (const int id = addStop(shelf, source, s.id, to, ignored); id != 0) made.push_back(id);
  return made;
}

std::vector<int> Composite::addOrgan(const SourceShelf& shelf, int source) {
  std::vector<int> made;
  const SourceOrgan* organ = organOf(shelf, source);
  if (organ == nullptr) return made;
  int manual = 1;
  const std::set<long long> empty = emptyPlaces(*organ);
  for (const SourceDivision& d : organ->divisions) {
    const bool sounds = std::any_of(organ->stops.begin(), organ->stops.end(), [&](const SourceStop& s) {
      return s.divisionId == d.id && !s.ranks.empty() && empty.count(s.id) == 0;
    });
    if (!sounds) continue;
    int to = 1;
    if (!d.pedal) {
      if (manual > manuals()) addManual(d.name);
      to = 1 + std::min(manual, manuals());
      ++manual;
    }
    for (const int id : addDivision(shelf, source, d.id, to)) made.push_back(id);
  }
  return made;
}

int Composite::addRank(const SourceShelf& shelf, int source, long long rankId, int to, std::string& error) {
  const SourceOrgan* organ = organOf(shelf, source);
  const Division* d = division(to);
  const SourceRank* k = organ != nullptr ? organ->rank(rankId) : nullptr;
  if (k == nullptr || d == nullptr) {
    error = k == nullptr ? "no such rank in the source" : "no such division";
    return 0;
  }
  NoteRange range{d->firstNote, d->keys, 0};
  if (k->pipes == 0 || !clipped(range, *d, *k)) {
    error = "\"" + k->name + "\" has no pipe on these keys";
    return 0;
  }
  Stop s;
  s.name = speakingRankName(k->name);
  s.division = to;
  s.footage = footageIn(k->name).empty() ? k->footage() : footageIn(k->name);
  s.ranks.push_back({source, rankId, 0, {range}, 0.0, 0.0});
  return addMade(std::move(s));
}

bool Composite::addRankTo(const SourceShelf& shelf, int stopId, int source, long long rankId, std::string& error) {
  Stop* s = stop(stopId);
  const SourceOrgan* organ = organOf(shelf, source);
  const SourceRank* k = organ != nullptr ? organ->rank(rankId) : nullptr;
  const Division* d = s != nullptr ? division(s->division) : nullptr;
  if (d == nullptr || k == nullptr) {
    error = "no such stop or rank";
    return false;
  }
  NoteRange range{d->firstNote, d->keys, 0};
  if (k->pipes == 0 || !clipped(range, *d, *k)) {
    error = "\"" + k->name + "\" has no pipe on these keys";
    return false;
  }
  s->ranks.push_back({source, rankId, 0, {range}, 0.0, 0.0});
  return true;
}

int Composite::deriveStop(const SourceShelf& shelf, int stopId, int semitones, const std::string& name, std::string& error) {
  const Stop* from = stop(stopId);
  const Division* d = from != nullptr ? division(from->division) : nullptr;
  if (d == nullptr) {
    error = "no such stop";
    return 0;
  }
  Stop s = *from;
  s.cellX = s.cellY = -1;
  s.ranks.clear();
  for (RankUse u : from->ranks) {
    const SourceOrgan* organ = organOf(shelf, u.source);
    const SourceRank* k = organ != nullptr ? organ->rank(u.rank) : nullptr;
    if (k == nullptr) continue;
    std::vector<NoteRange> ranges;
    // The rank reaches keys its own stop left out: the pitch moved, not the
    // stop's compass.
    for (size_t i = 0; i < u.ranges.size(); ++i) {
      NoteRange r = u.ranges[i];
      r.shift += semitones;
      if (i == 0) r.notes += r.first - d->firstNote, r.first = d->firstNote;
      if (i + 1 == u.ranges.size()) r.notes = d->firstNote + d->keys - r.first;
      if (clipped(r, *d, *k)) ranges.push_back(r);
    }
    if (ranges.empty()) continue;
    u.ranges = std::move(ranges);
    s.ranks.push_back(std::move(u));
  }
  if (s.ranks.empty()) {
    error = "no pipe of \"" + from->name + "\" reaches that pitch";
    return 0;
  }
  if (const double f = feet(from->footage); f > 0.0) {
    SourceRank at;
    at.harmonicNumber = 64.0 / f * std::pow(2.0, semitones / 12.0);
    s.footage = at.footage();
  }
  s.name = !name.empty()          ? name
           : s.footage.empty()    ? from->name
                                  : nameWithoutFootage(from->name) + " " + s.footage + "'";
  return addMade(std::move(s));
}

int Composite::addMixture(const SourceShelf& shelf, int source, long long rankId, int to, const std::string& name,
                          const std::vector<Break>& breaks, std::string& error) {
  const SourceOrgan* organ = organOf(shelf, source);
  const SourceRank* k = organ != nullptr ? organ->rank(rankId) : nullptr;
  const Division* d = division(to);
  if (k == nullptr || d == nullptr || breaks.empty() || k->pipes == 0) {
    error = "a mixture needs a rank, a division and one break at least";
    return 0;
  }
  Stop s;
  s.name = name;
  s.division = to;
  s.family = "mixture";
  size_t rows = 0;
  for (const Break& b : breaks) rows = std::max(rows, b.semitones.size());
  for (size_t row = 0; row < rows; ++row) {
    RankUse u{source, rankId, 0, {}, 0.0, 0.0};
    for (size_t b = 0; b < breaks.size(); ++b) {
      if (row >= breaks[b].semitones.size()) continue;
      const int last = b + 1 < breaks.size() ? breaks[b + 1].fromKey - 1 : d->firstNote + d->keys - 1;
      for (int key = std::max(breaks[b].fromKey, d->firstNote); key <= last; ++key) {
        int shift = breaks[b].semitones[row];
        while (k->highestNote >= 0 && key + shift > k->highestNote) shift -= 12;
        if (key + shift < k->lowestNote) continue;
        if (!u.ranges.empty() && u.ranges.back().shift == shift &&
            u.ranges.back().first + u.ranges.back().notes == key)
          ++u.ranges.back().notes;
        else
          u.ranges.push_back({key, 1, shift});
      }
    }
    if (!u.ranges.empty()) s.ranks.push_back(std::move(u));
  }
  if (s.ranks.empty()) {
    error = "no pipe of \"" + k->name + "\" reaches these pitches";
    return 0;
  }
  return addMade(std::move(s));
}

bool Composite::removeStop(int id) {
  return std::erase_if(stops, [&](const Stop& s) { return s.id == id; }) > 0;
}

bool Composite::moveStop(int id, int to, int position) {
  if (division(to) == nullptr) return false;
  const auto it = std::find_if(stops.begin(), stops.end(), [&](const Stop& s) { return s.id == id; });
  if (it == stops.end()) return false;
  Stop s = std::move(*it);
  stops.erase(it);
  if (s.division != to) s.cellX = s.cellY = -1;
  s.division = to;
  size_t at = stops.size();
  int seen = 0;
  for (size_t i = 0; i < stops.size(); ++i) {
    if (stops[i].division != to) continue;
    if (position >= 0 && seen == position) {
      at = i;
      break;
    }
    ++seen;
    at = i + 1;
  }
  stops.insert(stops.begin() + static_cast<std::ptrdiff_t>(at), std::move(s));
  return true;
}

std::vector<Coupler> Composite::couplers() const {
  std::vector<Coupler> out;
  const auto label = [&](const Division& d) { return std::string(d.pedal ? "P" : roman(d.id - 1)); };
  const auto add = [&](Coupler::Kind kind, const Division& from, const Division& to, int shift, std::string name) {
    Coupler c{kind, from.id, to.id, shift, false, std::move(name)};
    const auto it = couplerTicks.find(c.id());
    c.on = it != couplerTicks.end() ? it->second : kind == Coupler::Kind::Plain && shift == 0;
    out.push_back(std::move(c));
  };
  const auto pitch = [](int shift) { return shift < 0 ? " 16" : shift > 0 ? " 4" : " 8"; };
  using K = Coupler::Kind;
  for (const Division& from : divisions)
    for (const Division& to : divisions) {
      if (from.pedal && !to.pedal)
        for (const int s : {0, 12}) add(K::Plain, from, to, s, label(to) + "/P" + pitch(s));
      if (!from.pedal && !to.pedal && from.id != to.id)
        for (const int s : {-12, 0, 12}) add(K::Plain, from, to, s, label(to) + "/" + label(from) + pitch(s));
      if (from.id == to.id) {
        if (from.pedal) {
          add(K::Plain, from, to, 12, "P/P 4");
        } else {
          for (const int s : {-12, 12}) add(K::Plain, from, to, s, label(to) + "/" + label(from) + pitch(s));
          add(K::UnisonOff, from, to, 0, label(from) + " unison off");
        }
      }
    }
  if (division(1) != nullptr && division(2) != nullptr) add(K::Bass, *division(2), *division(1), 0, "Bass P/I");
  if (division(2) != nullptr && division(3) != nullptr) add(K::Melody, *division(2), *division(3), 0, "Melody II/I");
  return out;
}

void Composite::tick(CouplerGroup group, bool on) {
  for (const Coupler& c : couplers()) {
    using K = Coupler::Kind;
    bool in = false;
    switch (group) {
      case CouplerGroup::All16: in = c.kind == K::Plain && c.shift < 0; break;
      case CouplerGroup::All4: in = c.kind == K::Plain && c.shift > 0; break;
      case CouplerGroup::All8: in = c.kind == K::Plain && c.shift == 0; break;
      case CouplerGroup::ToPedal: in = c.kind == K::Plain && c.from == 1 && c.to != 1; break;
      case CouplerGroup::BetweenManuals: in = c.kind == K::Plain && c.from != 1 && c.from != c.to; break;
      case CouplerGroup::UnisonOff: in = c.kind == K::UnisonOff; break;
      case CouplerGroup::BassMelody: in = c.kind == K::Bass || c.kind == K::Melody; break;
    }
    if (in) tick(c, on);
  }
}

Position SourceRef::position(const std::string& of) const {
  for (const Position& p : positions)
    if (p.name == of) return p;
  return {of, true, 0.0, 0};
}

Position& SourceRef::setPosition(const std::string& of) {
  for (Position& p : positions)
    if (p.name == of) return p;
  positions.push_back({of, true, 0.0, 0});
  return positions.back();
}

const SoundGroup* Composite::group(int id) const {
  for (const SoundGroup& g : groups)
    if (g.id == id) return &g;
  return nullptr;
}
SoundGroup* Composite::group(int id) { return const_cast<SoundGroup*>(std::as_const(*this).group(id)); }

int Composite::addGroup(const std::string& called) {
  int id = 1;
  for (const SoundGroup& g : groups) id = std::max(id, g.id + 1);
  groups.push_back({id, called.empty() ? "Group " + std::to_string(id) : called, 0.0, 0});
  return id;
}

bool Composite::removeGroup(int id) {
  if (group(id) == nullptr) return false;
  std::erase_if(groups, [&](const SoundGroup& g) { return g.id == id; });
  for (SourceRef& s : sources)
    for (Position& p : s.positions)
      if (p.group == id) p.group = 0;
  // A rank made for it goes with it, but for a stop's last one.
  for (Stop& s : stops)
    for (size_t i = s.ranks.size(); i-- > 0;) {
      RankUse& u = s.ranks[i];
      if (u.group != id) continue;
      const bool twin = u.copied && std::any_of(s.ranks.begin(), s.ranks.end(), [&](const RankUse& o) {
        return &o != &u && o.source == u.source && o.rank == u.rank;
      });
      if (twin) s.ranks.erase(s.ranks.begin() + static_cast<std::ptrdiff_t>(i));
      else u.group = 0, u.copied = false;
    }
  return true;
}

int Composite::groupOf(const SourceShelf& shelf, const RankUse& u) const {
  if (group(u.group) != nullptr) return u.group;
  const SourceRef* s = source(u.source);
  const SourceOrgan* organ = organOf(shelf, u.source);
  const SourceRank* k = organ != nullptr ? organ->rank(u.rank) : nullptr;
  if (s == nullptr || k == nullptr || s->positions.empty()) return 0;
  const int g = s->position(Positions(*organ).of(*k)).group;
  return group(g) != nullptr ? g : 0;
}

bool Composite::rankTo(int from, int index, int to, bool copy) {
  Stop *a = stop(from), *b = stop(to);
  if (a == nullptr || b == nullptr || a == b || index < 0 || index >= static_cast<int>(a->ranks.size())) return false;
  if (!copy && a->ranks.size() < 2) return false;
  b->ranks.push_back(a->ranks[static_cast<size_t>(index)]);
  if (!copy) a->ranks.erase(a->ranks.begin() + index);
  return true;
}

Sound Composite::soundOf(const SourceShelf& shelf, const Stop& s, const RankUse& u) const {
  Sound all = sound;
  if (const SourceRef* r = source(u.source)) all.add(r->sound);
  if (const SoundGroup* g = group(groupOf(shelf, u))) all.add(g->sound);
  if (const Division* d = division(s.division)) all.add(d->sound);
  all.add(s.sound);
  all.add(u.sound);
  return all;
}

int Composite::makePerspective(const SourceShelf& shelf, const std::string& called, int from, double levelDb, const Sound& sound) {
  std::vector<std::pair<Stop*, RankUse>> made;
  for (Stop& s : stops)
    for (const RankUse& u : s.ranks)
      if (sounds(shelf, u) && (from == 0 || groupOf(shelf, u) == from)) made.emplace_back(&s, u);
  if (made.empty()) return 0;
  const int id = addGroup(called);
  group(id)->levelDb = levelDb;
  group(id)->sound = sound;
  for (auto& [s, u] : made) {
    u.group = id;
    u.copied = true;
    s->ranks.push_back(std::move(u));
  }
  return id;
}

bool Composite::groupByPosition(const SourceShelf& shelf) {
  bool any = false;
  for (SourceRef& s : sources) {
    const SourceOrgan* organ = organOf(shelf, s.id);
    if (organ == nullptr) continue;
    for (const auto& [position, count] : organ->perspectives()) {
      std::string called = position;
      if (called.front() >= 'a' && called.front() <= 'z') called.front() = static_cast<char>(called.front() - 32);
      int id = 0;
      for (const SoundGroup& g : groups)
        if (g.name == called) id = g.id;
      if (id == 0) id = addGroup(called);
      if (s.position(position).group == id) continue;
      s.setPosition(position).group = id;
      any = true;
    }
  }
  return any;
}

int Composite::importPosition(const SourceShelf& shelf, int from, const std::string& position, int& added) {
  added = 0;
  const SourceOrgan* organ = organOf(shelf, from);
  if (organ == nullptr || source(from) == nullptr) return 0;
  const Positions known(*organ);
  const auto there = [&](const RankUse& u) {
    const SourceRank* k = u.source == from ? organ->rank(u.rank) : nullptr;
    return k != nullptr && known.of(*k) == position;
  };
  if (std::none_of(organ->ranks.begin(), organ->ranks.end(), [&](const SourceRank& k) { return !k.noise && k.pipes > 0 && known.of(k) == position; })) return 0;
  std::string called = position.empty() ? std::string("Other") : position;
  if (called.front() >= 'a' && called.front() <= 'z') called.front() = static_cast<char>(called.front() - 32);
  called = source(from)->name + ", " + called;
  int id = 0;
  for (const SoundGroup& g : groups)
    if (g.name == called) id = g.id;
  const bool fresh = id == 0;
  if (fresh) id = addGroup(called);
  source(from)->setPosition(position).on = true;
  const int before = manuals();
  const std::vector<int> made = addOrgan(shelf, from);
  std::vector<int> spare;
  for (const int n : made) {
    Stop& s = *stop(n);
    // The same stop, in the composite from another position already.
    // Stops share ranks, so the one of its name comes first.
    Stop* old = nullptr;
    for (Stop& o : stops)
      if ((old == nullptr || (old->name != s.name && o.name == s.name)) && std::find(made.begin(), made.end(), o.id) == made.end() &&
          std::any_of(o.ranks.begin(), o.ranks.end(), [&](const RankUse& u) {
            return u.source == from && std::any_of(s.ranks.begin(), s.ranks.end(), [&](const RankUse& v) { return v.rank == u.rank; });
          }))
        old = &o;
    std::erase_if(s.ranks, [&](const RankUse& u) {
      return !there(u) || (old != nullptr && std::any_of(old->ranks.begin(), old->ranks.end(), [&](const RankUse& v) { return v.source == from && v.rank == u.rank; }));
    });
    if (old != nullptr) {
      old->ranks.insert(old->ranks.end(), s.ranks.begin(), s.ranks.end());
      s.ranks.clear();
    }
    if (s.ranks.empty()) spare.push_back(n);
    else ++added;
  }
  std::erase_if(stops, [&](const Stop& s) { return std::find(spare.begin(), spare.end(), s.id) != spare.end(); });
  bool any = false;
  for (Stop& s : stops)
    for (RankUse& u : s.ranks)
      if (there(u) && !u.copied) u.off = false, u.group = id, any = true;
  // Manuals made for stops that did not stay.
  while (manuals() > before) {
    const int last = divisions.back().id;
    if (std::any_of(stops.begin(), stops.end(), [&](const Stop& s) { return s.division == last; }) || !removeManual(last)) break;
  }
  if (any) return id;
  if (fresh) removeGroup(id);
  return 0;
}

bool Composite::sounds(const SourceShelf& shelf, const RankUse& u) const {
  if (u.off) return false;
  const SourceRef* s = source(u.source);
  if (s == nullptr || std::none_of(s->positions.begin(), s->positions.end(), [](const Position& p) { return !p.on; })) return true;
  const SourceOrgan* organ = organOf(shelf, u.source);
  const SourceRank* k = organ != nullptr ? organ->rank(u.rank) : nullptr;
  return k == nullptr || s->position(Positions(*organ).of(*k)).on;
}

bool Composite::usePosition(const SourceShelf& shelf, const std::vector<int>& stopIds, const std::string& position, bool on) {
  bool any = false;
  std::map<int, Positions> known;
  for (const int id : stopIds) {
    Stop* s = stop(id);
    if (s == nullptr) continue;
    const auto there = [&](const RankUse& u) {
      const SourceOrgan* organ = organOf(shelf, u.source);
      const SourceRank* k = organ != nullptr ? organ->rank(u.rank) : nullptr;
      if (k == nullptr) return false;
      return known.try_emplace(u.source, *organ).first->second.of(*k) == position;
    };
    // All of them from there: the stop would fall silent.
    if (!on && std::all_of(s->ranks.begin(), s->ranks.end(), [&](const RankUse& u) { return u.off || there(u); })) continue;
    for (RankUse& u : s->ranks)
      if (u.off == on && there(u)) u.off = !on, any = true;
  }
  return any;
}

bool Composite::evenNames() {
  bool any = false;
  for (Stop& s : stops)
    if (std::string even = evenName(s.name); even != s.name) s.name = std::move(even), any = true;
  return any;
}

std::string Composite::toText() const {
  HwDocument doc;
  doc.rootAttributes = {{"FileFormat", "MasterpieceComposite"}, {"FileFormatVersion", "1.00"}};
  const auto rows = [&](const char* table) -> std::vector<Row>& { return doc.tableOrAdd(table).rows; };
  rows("Composite").push_back(Put{}("Name", name)("PackageID", packageId)("NextStopID", nextStop)("NextSourceID", nextSource)(
      "GeneralTremulant", generalTremulant)("GeneralSwell", generalSwell)("WindAsRecorded", windAsRecorded)("Sound", sound.text()).row);
  if (tuning != Tuning{}) {
    Put p;
    p("Temperament", tuning.temperament)("PitchHz", tuning.pitchHz)("EachPitch", tuning.eachPitch);
    std::string cents;
    for (const double v : tuning.offsets) {
      char text[24];
      std::snprintf(text, sizeof text, "%s%.4f", cents.empty() ? "" : " ", v);
      cents += text;
    }
    if (!cents.empty()) p("Offsets", cents);
    rows("Tuning").push_back(p.row);
  }
  rows("Pistons").push_back(Put{}("Generals", pistons.generals)("Divisionals", pistons.divisionals)("Cancel", pistons.cancel)(
      "Set", pistons.set)("Sequencer", pistons.sequencer)("Reversibles", pistons.reversibles)("Tutti", pistons.tutti)(
      "Crescendo", pistons.crescendo)("OnConsole", pistons.drawn).row);
  rows("Console").push_back(Put{}("Width", console.width)("Height", console.height)("Style", console.style)(
      "CouplerStyle", console.couplers)("ControlSize", console.size)("Keyboards", console.keyboards)(
      "PedalLeft", console.pedalLeft)("Order", console.order)("Tint", console.tint).row);
  for (const SourceRef& s : sources) {
    Put p;
    p("SourceID", s.id)("Name", s.name)("Path", s.path)("Inside", s.inside)("Format", s.format)("OrganID", s.organId)(
        "LevelDb", s.levelDb)("Cents", s.cents);
    if (s.pitchHz > 0.0) p("PitchHz", s.pitchHz);
    if (s.samplePitch) p("SamplePitch", s.samplePitch);
    if (!s.sound.plain()) p("Sound", s.sound.text());
    rows("Source").push_back(p.row);
    for (const Position& at : s.positions)
      rows("Position").push_back(Put{}("SourceID", s.id)("Name", at.name)("On", at.on)("LevelDb", at.levelDb)("GroupID", at.group).row);
  }
  for (const SourceRef& s : sources)
    for (const UnpackedFolder& f : s.folders)
      rows("SourceFolder").push_back(Put{}("SourceID", s.id)("Name", f.name)("Archive", f.archive).row);
  for (const Division& d : divisions)
    rows("Division").push_back(Put{}("DivisionID", d.id)("Name", d.name)("Pedal", d.pedal)("FirstNote", d.firstNote)(
        "Keys", d.keys)("Enclosed", d.enclosed)("EncloseAll", d.encloseAll)("Tremulant", d.tremulant)("LevelDb", d.levelDb)(
        "Cents", d.cents)("Colour", d.colour)("Sound", d.sound.text()).row);
  for (const Stop& s : stops) {
    Put p;
    p("StopID", s.id)("Name", s.name)("DivisionID", s.division)("Family", s.family)("Footage", s.footage);
    if (s.levelDb != 0.0) p("LevelDb", s.levelDb);
    if (s.cents != 0.0) p("Cents", s.cents);
    if (!s.sound.plain()) p("Sound", s.sound.text());
    if (s.cellX >= 0) p("CellX", s.cellX)("CellY", s.cellY);
    rows("Stop").push_back(p.row);
    int order = 0;
    for (const RankUse& u : s.ranks) {
      std::string ranges;
      for (const NoteRange& r : u.ranges)
        ranges += (ranges.empty() ? "" : " ") + std::to_string(r.first) + ":" + std::to_string(r.notes) + ":" + std::to_string(r.shift);
      Put q;
      q("StopID", s.id)("Order", order++)("SourceID", u.source)("RankID", u.rank)("Ranges", ranges);
      if (u.tremulantRank != 0) q("TremulantRankID", u.tremulantRank);
      if (u.levelDb != 0.0) q("LevelDb", u.levelDb);
      if (u.cents != 0.0) q("Cents", u.cents);
      if (u.off) q("Off", true);
      if (u.group != 0) q("GroupID", u.group);
      if (u.copied) q("Copied", true);
      if (!u.sound.plain()) q("Sound", u.sound.text());
      std::string trims, pipeSounds;
      for (const auto& [note, t] : u.pipes) {
        char text[64];
        std::snprintf(text, sizeof text, "%s%d:%.2f:%.2f", trims.empty() ? "" : " ", note, t.levelDb, t.cents);
        trims += text;
        if (!t.sound.plain()) pipeSounds += std::to_string(note) + "{" + t.sound.text() + "}";
      }
      if (!pipeSounds.empty()) q("PipeSounds", pipeSounds);
      if (!trims.empty()) q("Pipes", trims);
      rows("RankUse").push_back(q.row);
    }
  }
  for (const SoundGroup& g : groups)
    rows("SoundGroup").push_back(Put{}("GroupID", g.id)("Name", g.name)("LevelDb", g.levelDb)("Output", g.output)("Sound", g.sound.text()).row);
  for (const auto& [id, on] : couplerTicks) rows("CouplerTick").push_back(Put{}("CouplerID", id)("Drawn", on).row);
  for (const auto& [key, id] : rankIds) rows("OutputRank").push_back(Put{}("Key", key)("RankID", id).row);
  return doc.toText();
}

bool Composite::fromText(const std::string& text, Composite& out, std::string& error) {
  HwDocument doc;
  if (!HwDocument::readText(text, doc, error)) return false;
  const bool ours = std::any_of(doc.rootAttributes.begin(), doc.rootAttributes.end(), [](const auto& a) {
    return a.first == "FileFormat" && (a.second == "MasterpieceComposite" || a.second == "MasterMix");
  });
  const Table* head = doc.table("Composite");
  if (!ours || head == nullptr || head->rows.empty()) {
    error = "not a composite organ";
    return false;
  }
  Composite c;
  const auto each = [&](const char* table, const auto& take) {
    if (const Table* t = doc.table(table))
      for (const Row& r : t->rows) take(Get{r});
  };
  each("Composite", [&](const Get& g) {
    c.name = g.text("Name");
    c.packageId = g.whole("PackageID", privatePackageId(c.name));
    c.nextStop = g.whole("NextStopID", 1);
    c.nextSource = g.whole("NextSourceID", 1);
    c.generalTremulant = g.flag("GeneralTremulant", true);
    c.generalSwell = g.flag("GeneralSwell");
    c.windAsRecorded = g.flag("WindAsRecorded");
    c.sound = Sound::read(g.text("Sound"));
  });
  each("Tuning", [&](const Get& g) {
    c.tuning.temperament = g.text("Temperament");
    c.tuning.pitchHz = g.number("PitchHz");
    if (c.tuning.pitchHz < 200.0 || c.tuning.pitchHz > 900.0) c.tuning.pitchHz = 0.0;
    c.tuning.eachPitch = g.flag("EachPitch");
    std::istringstream cents(g.text("Offsets"));
    for (double v = 0.0; cents >> v;) c.tuning.offsets.push_back(v);
    if (c.tuning.offsets.size() != 12) c.tuning.offsets.clear();
  });
  each("Pistons", [&](const Get& g) {
    c.pistons.generals = std::clamp(g.whole("Generals", 40), 0, 100);
    c.pistons.divisionals = std::clamp(g.whole("Divisionals", 8), 0, 20);
    c.pistons.cancel = g.flag("Cancel", true);
    c.pistons.set = g.flag("Set", true);
    c.pistons.sequencer = g.flag("Sequencer", true);
    c.pistons.reversibles = g.flag("Reversibles", true);
    c.pistons.tutti = g.flag("Tutti");
    c.pistons.crescendo = g.flag("Crescendo");
    c.pistons.drawn = g.flag("OnConsole");
  });
  each("Console", [&](const Get& g) {
    c.console.width = std::clamp(g.whole("Width", 1920), 640, 7680);
    c.console.height = std::clamp(g.whole("Height", 1080), 400, 4320);
    c.console.style = g.text("Style", "tab");
    c.console.couplers = g.text("CouplerStyle", "tablet");
    for (std::string* s : {&c.console.style, &c.console.couplers})
      if (*s == "drawknob") *s = "ivory";
    c.console.size = std::clamp(g.whole("ControlSize"), 0, 200);
    c.console.keyboards = g.flag("Keyboards", true);
    c.console.pedalLeft = g.flag("PedalLeft", true);
    c.console.order = g.text("Order", "source");
    c.console.tint = g.text("Tint", "division");
  });
  each("Source", [&](const Get& g) {
    c.sources.push_back({g.whole("SourceID"), g.text("Name"), g.text("Path"), g.text("Inside"), g.text("Format"),
                         g.integer("OrganID"), g.number("LevelDb"), g.number("Cents"), g.number("PitchHz"),
                         g.flag("SamplePitch"), {}, Sound::read(g.text("Sound")), {}});
  });
  each("SoundGroup", [&](const Get& g) {
    if (const int id = g.whole("GroupID"); id > 0 && c.group(id) == nullptr)
      c.groups.push_back({id, g.text("Name"), g.number("LevelDb"), std::clamp(g.whole("Output"), 0, 32), Sound::read(g.text("Sound"))});
  });
  each("Position", [&](const Get& g) {
    SourceRef* s = c.source(g.whole("SourceID"));
    if (s == nullptr) return;
    Position& p = s->setPosition(g.text("Name"));
    p.on = g.flag("On", true);
    p.levelDb = g.number("LevelDb");
    p.group = c.group(g.whole("GroupID")) != nullptr ? g.whole("GroupID") : 0;
  });
  each("SourceFolder", [&](const Get& g) {
    if (SourceRef* s = c.source(g.whole("SourceID")); s != nullptr) s->folders.push_back({g.text("Name"), g.text("Archive")});
  });
  each("Division", [&](const Get& g) {
    Division d;
    d.id = g.whole("DivisionID");
    d.name = g.text("Name");
    d.pedal = g.flag("Pedal");
    d.firstNote = std::clamp(g.whole("FirstNote", 36), 0, 127);
    d.keys = std::clamp(g.whole("Keys", 61), 1, 128 - d.firstNote);
    d.enclosed = g.flag("Enclosed");
    d.encloseAll = g.flag("EncloseAll");
    d.tremulant = g.flag("Tremulant", true);
    d.levelDb = g.number("LevelDb");
    d.cents = g.number("Cents");
    d.colour = g.text("Colour", "#8a8f98");
    d.sound = Sound::read(g.text("Sound"));
    if (d.id >= 1 && d.id <= 1 + kMostManuals && c.division(d.id) == nullptr) c.divisions.push_back(d);
  });
  each("Stop", [&](const Get& g) {
    Stop s;
    s.id = g.whole("StopID");
    s.name = g.text("Name");
    s.division = g.whole("DivisionID");
    s.levelDb = g.number("LevelDb");
    s.cents = g.number("Cents");
    s.family = g.text("Family", "other");
    s.sound = Sound::read(g.text("Sound"));
    s.footage = g.text("Footage");
    s.cellX = g.whole("CellX", -1);
    s.cellY = g.whole("CellY", -1);
    if (s.id > 0 && c.stop(s.id) == nullptr && c.division(s.division) != nullptr) c.stops.push_back(s);
  });
  each("RankUse", [&](const Get& g) {
    Stop* s = c.stop(g.whole("StopID"));
    if (s == nullptr) return;
    RankUse u;
    u.source = g.whole("SourceID");
    u.rank = g.integer("RankID");
    u.tremulantRank = g.integer("TremulantRankID");
    u.levelDb = g.number("LevelDb");
    u.cents = g.number("Cents");
    u.off = g.flag("Off");
    u.sound = Sound::read(g.text("Sound"));
    u.group = c.group(g.whole("GroupID")) != nullptr ? g.whole("GroupID") : 0;
    u.copied = u.group != 0 && g.flag("Copied");
    const std::string trims = g.text("Pipes");
    for (size_t at = 0; at < trims.size();) {
      int note = 0, used = 0;
      PipeTrim t;
      if (std::sscanf(trims.c_str() + at, "%d:%lf:%lf%n", &note, &t.levelDb, &t.cents, &used) != 3 || used <= 0) break;
      if (note >= 0 && note < 128) u.pipes[note] = t;
      at += static_cast<size_t>(used);
      while (at < trims.size() && trims[at] == ' ') ++at;
    }
    const std::string pipeSounds = g.text("PipeSounds");
    for (size_t at = 0; at < pipeSounds.size();) {
      const size_t open = pipeSounds.find('{', at), close = pipeSounds.find('}', at);
      if (open == std::string::npos || close == std::string::npos || close < open) break;
      const int note = std::atoi(pipeSounds.c_str() + at);
      if (note >= 0 && note < 128) u.pipes[note].sound = Sound::read(pipeSounds.substr(open + 1, close - open - 1));
      at = close + 1;
    }
    const std::string ranges = g.text("Ranges");
    for (size_t at = 0; at < ranges.size();) {
      NoteRange r;
      int used = 0;
      if (std::sscanf(ranges.c_str() + at, "%d:%d:%d%n", &r.first, &r.notes, &r.shift, &used) != 3 || used <= 0) break;
      if (r.notes > 0) u.ranges.push_back(r);
      at += static_cast<size_t>(used);
      while (at < ranges.size() && ranges[at] == ' ') ++at;
    }
    if (!u.ranges.empty()) s->ranks.push_back(std::move(u));
  });
  each("CouplerTick", [&](const Get& g) { c.couplerTicks[g.whole("CouplerID")] = g.flag("Drawn"); });
  each("OutputRank", [&](const Get& g) { c.rankIds[g.text("Key")] = g.whole("RankID"); });
  if (c.division(1) == nullptr || c.division(2) == nullptr) {
    error = "the composite has no pedal or no manual";
    return false;
  }
  for (const Stop& s : c.stops) c.nextStop = std::max(c.nextStop, s.id + 1);
  for (const SourceRef& s : c.sources) c.nextSource = std::max(c.nextSource, s.id + 1);
  out = std::move(c);
  return true;
}

bool Composite::save(const std::string& path, std::string& error) const {
  // Written whole beside it, then put in its place: a write that stops half
  // way leaves the last good file.
  const std::filesystem::path to = mp::pathOf(path), part = mp::pathOf(path + ".part");
  {
    std::ofstream f(part, std::ios::binary | std::ios::trunc);
    const std::string text = toText();
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
    f.flush();
    if (!f) {
      error = "cannot write " + path;
      return false;
    }
  }
  std::error_code ec;
  std::filesystem::rename(part, to, ec);
  if (ec) {
    error = "cannot write " + path + ": " + ec.message();
    return false;
  }
  return true;
}

bool Composite::load(const std::string& path, Composite& out, std::string& error) {
  std::ifstream f(mp::pathOf(path), std::ios::binary);
  if (!f) {
    error = "cannot open " + path;
    return false;
  }
  const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  return fromText(text, out, error);
}

void History::remember(const Composite& before) {
  back_.push_back(before);
  if (back_.size() > 100) back_.erase(back_.begin());
  forward_.clear();
}

bool History::undo(Composite& now) {
  if (back_.empty()) return false;
  forward_.push_back(std::move(now));
  now = std::move(back_.back());
  back_.pop_back();
  return true;
}

bool History::redo(Composite& now) {
  if (forward_.empty()) return false;
  back_.push_back(std::move(now));
  now = std::move(forward_.back());
  forward_.pop_back();
  return true;
}

void History::clear() {
  back_.clear();
  forward_.clear();
}

}  // namespace composite
