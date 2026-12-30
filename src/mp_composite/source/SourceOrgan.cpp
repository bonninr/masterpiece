#include "SourceOrgan.h"

#include "GrandOrgueImport.h"
#include "Perspectives.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <deque>
#include <fstream>
#include <iterator>
#include <sstream>
#include <unordered_map>

namespace composite {

namespace {

bool endsWithNoCase(const std::string& s, const char* suffix) {
  const std::string suf(suffix);
  if (s.size() < suf.size()) return false;
  return std::equal(suf.rbegin(), suf.rend(), s.rbegin(), [](char a, char b) {
    return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
  });
}

std::string jsonText(const std::string& s) {
  std::string out = "\"";
  for (const char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) out += ' ';
        else out += c;
    }
  }
  return out + "\"";
}

std::string lowered(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string trimmed(const std::string& s) {
  const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
  return a == std::string::npos ? std::string{} : s.substr(a, b - a + 1);
}

std::string utf8FromLatin1(const std::string& s) {
  std::string out;
  for (const char c : s) {
    const auto u = static_cast<unsigned char>(c);
    if (u < 0x80) out += c;
    else out += static_cast<char>(0xC0 | (u >> 6)), out += static_cast<char>(0x80 | (u & 0x3F));
  }
  return out;
}

// A switch every stop needs, or one that only sounds the action.
bool isWindOrNoise(const std::string& text) {
  const std::string low = lowered(text);
  return low.find("wind") != std::string::npos || low.find("blower") != std::string::npos || low.find("noise") != std::string::npos;
}

}  // namespace

long long packageInPath(const std::string& path, std::string* rest) {
  // Components, with either slash; "." and ".." carry no name.
  size_t at = 0;
  bool afterPackages = false;
  while (at < path.size()) {
    size_t end = path.find_first_of("/\\", at);
    if (end == std::string::npos) end = path.size();
    const std::string part = path.substr(at, end - at);
    const size_t next = std::min(path.size(), end + 1);
    if (part == "." || part == ".." || part.empty()) {
      at = next;
      continue;
    }
    const bool digits = part.size() == 6 && std::all_of(part.begin(), part.end(), [](char c) {
      return std::isdigit(static_cast<unsigned char>(c)) != 0;
    });
    if (digits) {
      if (rest != nullptr) *rest = path.substr(next);
      return std::stoll(part);
    }
    // The folder of packages may come first; a file's own folders may not.
    if (!afterPackages && endsWithNoCase(part, "OrganInstallationPackages")) {
      afterPackages = true;
      at = next;
      continue;
    }
    return 0;
  }
  return 0;
}

std::string SourceRank::footage() const {
  if (harmonicNumber <= 0.0) return {};
  const double feet = 64.0 / harmonicNumber;
  const double whole = std::floor(feet + 1e-6);
  const double part = feet - whole;
  if (part < 0.02) return std::to_string(static_cast<int>(whole));
  for (const int den : {2, 3, 5, 7, 9, 11, 13, 4, 8, 16})
    for (int num = 1; num < den; ++num)
      if (std::fabs(part - static_cast<double>(num) / den) < 0.012)
        return (whole > 0 ? std::to_string(static_cast<int>(whole)) + " " : std::string()) +
               std::to_string(num) + "/" + std::to_string(den);
  std::ostringstream s;
  s.precision(3);
  s << feet;
  return s.str();
}

bool SourceOrgan::open(const std::string& path, SourceOrgan& out, std::string& error) {
  out = SourceOrgan{};
  out.path = path;
  if (mp::isGrandOrgueDefinition(path)) {
    const mp::GrandOrgueImportReport report = mp::convertGrandOrgue(path);
    if (!report.ok) {
      error = report.error;
      return false;
    }
    out.notes = report.notes;
    if (!HwDocument::readText(report.xml, out.doc, error)) return false;
    out.format = "GrandOrgue";
    out.readDrawstops();
  } else {
    if (!HwDocument::readFile(path, out.doc, error)) return false;
    bool compact = false;
    for (const Table& t : out.doc.tables)
      if (!t.rows.empty() && t.rows.front().compact) {
        compact = true;
        break;
      }
    out.format = compact ? "Hauptwerk, compact" : "Hauptwerk";
  }
  for (const std::string& n : out.doc.notes) out.notes.push_back(n);
  out.catalogue();
  return true;
}

const SourceRank* SourceOrgan::rank(long long id) const {
  const auto it = rankAt_.find(id);
  return it == rankAt_.end() ? nullptr : &ranks[it->second];
}

void SourceOrgan::catalogue() {
  divisions.clear();
  stops.clear();
  ranks.clear();
  packages.clear();
  rankAt_.clear();
  samples = 0;
  encryptedSamples = 0;

  if (const Table* t = doc.table("_General"); t != nullptr && !t->rows.empty()) {
    name = column("_General", "Identification_Name").text(t->rows.front());
    organId = column("_General", "Identification_UniqueOrganID").integer(t->rows.front());
  }

  std::map<long long, size_t> packageAt;
  const auto package = [&](long long id) -> SourcePackage& {
    const auto it = packageAt.find(id);
    if (it != packageAt.end()) return packages[it->second];
    packageAt[id] = packages.size();
    packages.push_back({id, {}, {}, 0});
    return packages.back();
  };
  if (const Table* t = doc.table("RequiredInstallationPackage")) {
    const Column id = column(t->type, "InstallationPackageID"), nm = column(t->type, "Name"),
                 who = column(t->type, "SupplierName");
    for (const Row& r : t->rows) {
      SourcePackage& p = package(id.integer(r));
      p.name = nm.text(r);
      p.supplier = who.text(r);
    }
  }

  if (const Table* t = doc.table("Division")) {
    const Column id = column(t->type, "DivisionID"), nm = column(t->type, "Name");
    for (const Row& r : t->rows) divisions.push_back({id.integer(r), nm.text(r)});
  }

  if (const Table* t = doc.table("Rank")) {
    const Column id = column(t->type, "RankID"), nm = column(t->type, "Name");
    ranks.reserve(t->rows.size());
    for (const Row& r : t->rows) {
      SourceRank k;
      k.id = id.integer(r);
      k.name = nm.text(r);
      k.perspective = mp::perspectiveOf(k.name);
      rankAt_[k.id] = ranks.size();
      ranks.push_back(std::move(k));
    }
  }

  // Sample -> its package. A converted GrandOrgue composite states the
  // package in the path.
  std::unordered_map<long long, long long> samplePackage;
  if (const Table* t = doc.table("Sample")) {
    const Column id = column(t->type, "SampleID"), pkg = column(t->type, "InstallationPackageID"),
                 file = column(t->type, "SampleFilename");
    samplePackage.reserve(t->rows.size());
    for (const Row& r : t->rows) {
      long long p = pkg.integer(r);
      const std::string f = file.text(r);
      if (p == 0) p = packageInPath(f);
      samplePackage[id.integer(r)] = p;
      ++package(p).samples;
      ++samples;
      if (endsWithNoCase(f, ".hbw") || endsWithNoCase(f, ".hbx")) ++encryptedSamples;
    }
  }

  std::unordered_map<long long, size_t> pipeRank;   // pipe -> index of its rank
  if (const Table* t = doc.table("Pipe_SoundEngine01")) {
    const Column id = column(t->type, "PipeID"), rk = column(t->type, "RankID"),
                 note = column(t->type, "NormalMIDINoteNumber"),
                 harm = column(t->type, "Pitch_Tempered_RankBasePitch64ftHarmonicNum");
    const Column scheme = column(t->type, "Pitch_Tempered_BaseTuningSchemeCode"),
                 deviation = column(t->type, "Pitch_Tempered_BaseTuningDeviation");
    std::vector<int> untuned(ranks.size(), 0);
    pipeRank.reserve(t->rows.size());
    for (const Row& r : t->rows) {
      const auto it = rankAt_.find(rk.integer(r));
      if (it == rankAt_.end()) continue;
      SourceRank& k = ranks[it->second];
      pipeRank[id.integer(r)] = it->second;
      ++k.pipes;
      if (scheme.integer(r, 1) == 4) ++untuned[it->second];
      // A compact row leaves out the default note, 60.
      const int n = static_cast<int>(note.integer(r, r.compact ? 60 : -1));
      if (n >= 0) {
        k.lowestNote = k.lowestNote < 0 ? n : std::min(k.lowestNote, n);
        k.highestNote = std::max(k.highestNote, n);
      }
      if (k.harmonicNumber <= 0.0) k.harmonicNumber = harm.number(r, 0.0);
      if (k.pipes == 1) k.cents = deviation.number(r, 0.0);
    }
    for (size_t i = 0; i < ranks.size(); ++i) ranks[i].noise = ranks[i].pipes > 0 && untuned[i] == ranks[i].pipes;
  }
  if (const Table* t = doc.table("MasterpieceNoiseEffect")) {
    const Column rk = column(t->type, "RankID");
    for (const Row& r : t->rows) {
      const auto it = rankAt_.find(rk.integer(r));
      if (it != rankAt_.end()) ranks[it->second].noise = true;
    }
  }

  std::unordered_map<long long, size_t> layerRank;  // layer -> index of its rank
  if (const Table* t = doc.table("Pipe_SoundEngine01_Layer")) {
    const Column id = column(t->type, "LayerID"), pipe = column(t->type, "PipeID");
    std::unordered_map<long long, int> perPipe;
    layerRank.reserve(t->rows.size());
    for (const Row& r : t->rows) {
      const auto it = pipeRank.find(pipe.integer(r));
      if (it == pipeRank.end()) continue;
      layerRank[id.integer(r)] = it->second;
      ranks[it->second].layers = std::max(ranks[it->second].layers, ++perPipe[pipe.integer(r)]);
    }
  }
  const auto uses = [&](const char* tableName, bool attack) {
    const Table* t = doc.table(tableName);
    if (t == nullptr) return;
    const Column layer = column(t->type, "LayerID"), sample = column(t->type, "SampleID");
    for (const Row& r : t->rows) {
      const auto it = layerRank.find(layer.integer(r));
      if (it == layerRank.end()) continue;
      SourceRank& k = ranks[it->second];
      ++(attack ? k.attacks : k.releases);
      const auto p = samplePackage.find(sample.integer(r));
      if (p != samplePackage.end()) k.packages.insert(p->second);
    }
  };
  uses("Pipe_SoundEngine01_AttackSample", true);
  uses("Pipe_SoundEngine01_ReleaseSample", false);

  // A pipe moved by a tremulant, and whether the set recorded the movement: a
  // waveform that names no sample is a sine.
  std::set<long long> recorded;
  std::unordered_map<long long, long long> waveformTremulant;
  if (const Table* t = doc.table("TremulantWaveform")) {
    const Column id = column(t->type, "TremulantWaveformID"), trem = column(t->type, "TremulantID"),
                 sample = column(t->type, "PitchAndFundamentalWaveformSampleID");
    for (const Row& r : t->rows) {
      waveformTremulant[id.integer(r)] = trem.integer(r);
      if (sample.integer(r) != 0) recorded.insert(id.integer(r));
    }
  }
  if (const Table* t = doc.table("TremulantWaveformPipe")) {
    const Column pipe = column(t->type, "PipeID"), wave = column(t->type, "TremulantWaveformID");
    for (const Row& r : t->rows) {
      const auto it = pipeRank.find(pipe.integer(r));
      if (it == pipeRank.end()) continue;
      const auto w = waveformTremulant.find(wave.integer(r));
      if (w == waveformTremulant.end()) continue;
      SourceRank& k = ranks[it->second];
      if (k.tremulantId == 0) k.tremulantId = w->second;
      if (recorded.count(w->first) != 0) k.sampledTremulant = true;
    }
  }
  if (const Table* t = doc.table("EnclosurePipe")) {
    const Column pipe = column(t->type, "PipeID"), box = column(t->type, "EnclosureID");
    for (const Row& r : t->rows) {
      const auto it = pipeRank.find(pipe.integer(r));
      if (it != pipeRank.end() && ranks[it->second].enclosureId == 0) ranks[it->second].enclosureId = box.integer(r);
    }
  }

  std::map<long long, size_t> stopAt;
  std::unordered_map<long long, long long> hintRank;  // stop -> the rank its row names
  if (const Table* t = doc.table("Stop")) {
    const Column id = column(t->type, "StopID"), nm = column(t->type, "Name"),
                 div = column(t->type, "DivisionID"), sw = column(t->type, "ControllingSwitchID"),
                 hint = column(t->type, "Hint_PrimaryAssociatedRankID");
    for (const Row& r : t->rows) {
      SourceStop s;
      s.id = id.integer(r);
      s.name = nm.text(r);
      s.divisionId = div.integer(r);
      s.switchId = sw.integer(r);
      if (const long long h = hint.integer(r); h != 0) hintRank[s.id] = h;
      stopAt[s.id] = stops.size();
      stops.push_back(std::move(s));
    }
  }
  if (const Table* t = doc.table("StopRank")) {
    const Column stop = column(t->type, "StopID"), rk = column(t->type, "RankID"),
                 first = column(t->type, "MIDINoteNumOfFirstMappedDivisionInputNode"),
                 count = column(t->type, "NumberOfMappedDivisionInputNodes"),
                 shift = column(t->type, "MIDINoteNumIncrementFromDivisionToRank"),
                 type = column(t->type, "ActionTypeCode"), effect = column(t->type, "ActionEffectCode"),
                 other = column(t->type, "AlternateRankID");
    for (const Row& r : t->rows) {
      const auto it = stopAt.find(stop.integer(r));
      if (it == stopAt.end()) continue;
      SourceStop& s = stops[it->second];
      const long long id = rk.integer(r);
      // A row that sounds once as a key or the stop moves is a noise.
      if (type.integer(r, 1) != 1 || effect.integer(r, 1) != 1) {
        ++s.noiseRows;
        continue;
      }
      if (rankAt_.count(id) == 0) continue;
      SourceStopRank e{id, static_cast<int>(first.integer(r, 36)), static_cast<int>(count.integer(r, 61)),
                       static_cast<int>(shift.integer(r)), other.integer(r)};
      if (e.notes <= 0) continue;
      if (e.tremulantRankId != 0 && (rankAt_.count(e.tremulantRankId) == 0 || e.tremulantRankId == id))
        e.tremulantRankId = 0;
      // Rows written key by key are one run.
      bool joined = false;
      for (SourceStopRank& x : s.ranks)
        if (x.rankId == e.rankId && x.shift == e.shift && x.tremulantRankId == e.tremulantRankId &&
            x.firstNote + x.notes == e.firstNote) {
          x.notes += e.notes;
          joined = true;
          break;
        }
      if (!joined) s.ranks.push_back(e);
    }
  }
  findWiredStops();

  // Each division's keys: its keyboard's, or the reach of its stops.
  if (const Table* t = doc.table("Keyboard")) {
    const Column div = column(t->type, "Hint_PrimaryAssociatedDivisionID"),
                 keys = column(t->type, "KeyGen_NumberOfKeys"),
                 first = column(t->type, "KeyGen_MIDINoteNumberOfFirstKey");
    for (const Row& r : t->rows)
      for (SourceDivision& d : divisions)
        if (d.id == div.integer(r) && keys.integer(r, 61) > 0) {
          d.keys = static_cast<int>(keys.integer(r, 61));
          d.firstNote = static_cast<int>(first.integer(r, 36));
        }
  }
  for (SourceDivision& d : divisions) {
    std::string low = d.name;
    for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    // "1. P\xc3\xa9dale": without its number and accent.
    if (const size_t at = low.find("p\xc3\xa9" "d"); at != std::string::npos) low.replace(at, 4, "ped");
    low.erase(0, std::min(low.find_first_not_of("0123456789. "), low.size()));
    d.pedal = low.rfind("ped", 0) == 0 || low.find(" ped") != std::string::npos ||
              (d.keys > 0 && d.keys <= 32 && low.find("man") == std::string::npos);
  }

  // A stop with no rank of its own takes the one its row names.
  for (SourceStop& s : stops) {
    if (!s.ranks.empty()) continue;
    const auto h = hintRank.find(s.id);
    if (h == hintRank.end()) continue;
    const SourceRank* k = rank(h->second);
    if (k == nullptr || k->pipes == 0 || k->noise) continue;
    int first = 36, keys = 61;
    for (const SourceDivision& d : divisions)
      if (d.id == s.divisionId) first = d.firstNote, keys = d.keys;
    s.ranks.push_back({k->id, first, keys, 0, 0});
  }
  joinDrawstops();
  std::sort(packages.begin(), packages.end(),
            [](const SourcePackage& a, const SourcePackage& b) { return a.id < b.id; });
}

// What the console of a GrandOrgue file writes on its drawstops. A composite
// calls its stops "I-9", and has the name on the switch that works them.
void SourceOrgan::readDrawstops() {
  drawstops_.clear();
  std::ifstream in(mp::pathOf(path), std::ios::binary);
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const bool utf8 = text.rfind("\xEF\xBB\xBF", 0) == 0;
  std::map<std::string, std::map<std::string, std::string>> sections;
  std::istringstream lines(utf8 ? text.substr(3) : text);
  std::map<std::string, std::string>* at = nullptr;
  for (std::string line; std::getline(lines, line);) {
    line = trimmed(line);
    if (line.empty() || line[0] == ';') continue;
    if (line[0] == '[') {
      const std::string name = lowered(trimmed(line.substr(1, line.find(']') == std::string::npos ? std::string::npos : line.find(']') - 1)));
      at = name.rfind("switch", 0) == 0 || name.rfind("panel", 0) == 0 ? &sections[name] : nullptr;
      continue;
    }
    const size_t eq = line.find('=');
    if (at != nullptr && eq != std::string::npos) (*at)[lowered(trimmed(line.substr(0, eq)))] = trimmed(line.substr(eq + 1));
  }
  std::set<int> onPanels;
  for (const auto& [name, keys] : sections)
    if (name.rfind("panel", 0) == 0)
      if (const auto type = keys.find("type"), n = keys.find("switch"); type != keys.end() && n != keys.end() && lowered(type->second) == "switch")
        onPanels.insert(std::atoi(n->second.c_str()));
  const Table* objects = doc.table("MasterpieceGrandOrgueObject");
  if (objects == nullptr) return;
  const Column section = column(objects->type, "Section"), kind = column(objects->type, "Kind"), id = column(objects->type, "ObjectID");
  for (const Row& r : objects->rows) {
    const std::string name = lowered(section.text(r));
    if (kind.integer(r) != 1 || name.rfind("switch", 0) != 0) continue;
    const auto found = sections.find(name);
    if (found == sections.end()) continue;
    const auto value = [&](const char* key) {
      const auto it = found->second.find(key);
      return it == found->second.end() ? std::string{} : it->second;
    };
    if (isWindOrNoise(value("name")) || isWindOrNoise(value("displabeltext"))) continue;
    Drawstop d;
    d.label = utf8 ? value("displabeltext") : utf8FromLatin1(value("displabeltext"));
    d.shown = lowered(value("displayed")) == "y" || onPanels.count(std::atoi(name.c_str() + 6)) != 0;
    drawstops_[id.integer(r)] = std::move(d);
  }
}

// One drawstop of a GrandOrgue file can work several of its stops: a mixture
// has a section for each run of keys. They are one stop here, under the name
// the console gives it.
void SourceOrgan::joinDrawstops() {
  if (format != "GrandOrgue") return;
  std::unordered_map<long long, std::vector<long long>> into;
  if (const Table* links = doc.table("SwitchLinkage")) {
    const Column src = column(links->type, "SourceSwitchID"), dst = column(links->type, "DestSwitchID"),
                 cond = column(links->type, "ConditionSwitchID");
    for (const Row& r : links->rows)
      for (const long long from : {src.integer(r), cond.integer(r)})
        if (from != 0 && from != dst.integer(r)) into[dst.integer(r)].push_back(from);
  }
  const auto named = std::count_if(drawstops_.begin(), drawstops_.end(), [](const auto& d) { return d.second.shown && !d.second.label.empty(); });
  std::map<std::pair<long long, long long>, size_t> first;  // division, switch
  std::vector<SourceStop> joined;
  for (SourceStop& s : stops) {
    if (s.switchId == 0) {
      joined.push_back(std::move(s));
      continue;
    }
    if (const auto [it, isNew] = first.insert({{s.divisionId, s.switchId}, joined.size()}); !isNew) {
      SourceStop& one = joined[it->second];
      // A pipe two sections name sounds once.
      for (const SourceStopRank& r : s.ranks) {
        const bool there = std::any_of(one.ranks.begin(), one.ranks.end(), [&](const SourceStopRank& x) {
          return x.rankId == r.rankId && x.shift == r.shift && x.tremulantRankId == r.tremulantRankId && x.firstNote <= r.firstNote &&
                 x.firstNote + x.notes >= r.firstNote + r.notes;
        });
        if (!there) one.ranks.push_back(r);
      }
      one.noiseRows += s.noiseRows;
      one.wired = one.wired || s.wired;
      continue;
    }
    // The drawstops it hangs on.
    std::set<long long> seen{s.switchId}, shown;
    bool hidden = false;
    for (std::deque<long long> up{s.switchId}; !up.empty(); up.pop_front()) {
      const auto from = into.find(up.front());
      if (const auto d = drawstops_.find(up.front()); d != drawstops_.end()) {
        if (d->second.shown) {
          shown.insert(d->first);
          continue;
        }
        if (from == into.end()) hidden = true;
      }
      if (from == into.end()) continue;
      for (const long long next : from->second)
        if (seen.insert(next).second) up.push_back(next);
    }
    if (shown.size() == 1 && !drawstops_.at(*shown.begin()).label.empty()) s.name = drawstops_.at(*shown.begin()).label;
    // Only a file that shows and names its drawstops says which are not there.
    s.unused = named >= 4 && shown.empty() && hidden;
    joined.push_back(std::move(s));
  }
  stops = std::move(joined);
}

// Many sets play their pipes through the switch network: a key and a stop
// together open a pipe's pallet, and no StopRank row says which rank the stop
// draws. The stop's switch is followed down the links to the pallets it takes
// part in, then each key of its division down to the same pallets; the
// difference between the pipe's note and the key's is the shift.
void SourceOrgan::findWiredStops() {
  const Table* links = doc.table("SwitchLinkage");
  const Table* pipes = doc.table("Pipe_SoundEngine01");
  if (links == nullptr || pipes == nullptr) return;
  struct PalletPipe {
    long long rank;
    int note;
  };
  std::unordered_map<long long, std::vector<PalletPipe>> pallets;
  {
    const Column rk = column(pipes->type, "RankID"), sw = column(pipes->type, "ControllingPalletSwitchID"),
                 note = column(pipes->type, "NormalMIDINoteNumber");
    for (const Row& r : pipes->rows)
      if (const long long p = sw.integer(r); p != 0) {
        const SourceRank* k = rank(rk.integer(r));
        if (k != nullptr && !k->noise) pallets[p].push_back({k->id, static_cast<int>(note.integer(r, 60))});
      }
  }
  if (pallets.empty()) return;

  std::unordered_map<long long, std::vector<long long>> bySource, byEither;
  {
    const Column src = column(links->type, "SourceSwitchID"), dst = column(links->type, "DestSwitchID"),
                 cond = column(links->type, "ConditionSwitchID");
    for (const Row& r : links->rows) {
      const long long s = src.integer(r), d = dst.integer(r), c = cond.integer(r);
      if (d == 0 || s == d) continue;
      if (s != 0) bySource[s].push_back(d), byEither[s].push_back(d);
      if (c != 0 && c != d) byEither[c].push_back(d);
    }
  }
  // Keys: each division's inputs, and the keyboards' own switches.
  std::unordered_map<long long, int> noteOf;
  std::map<long long, std::vector<long long>> inputs;
  if (const Table* t = doc.table("DivisionInput")) {
    const Column div = column(t->type, "DivisionID"), sw = column(t->type, "SwitchID"),
                 note = column(t->type, "NormalMIDINoteNumber");
    for (const Row& r : t->rows) {
      noteOf[sw.integer(r)] = static_cast<int>(note.integer(r, 60));
      inputs[div.integer(r)].push_back(sw.integer(r));
    }
  }
  if (const Table* t = doc.table("KeyboardKey")) {
    std::map<long long, long long> divisionOf;
    if (const Table* k = doc.table("Keyboard")) {
      const Column id = column(k->type, "KeyboardID"), div = column(k->type, "Hint_PrimaryAssociatedDivisionID");
      for (const Row& r : k->rows) divisionOf[id.integer(r)] = div.integer(r);
    }
    const Column kb = column(t->type, "KeyboardID"), sw = column(t->type, "SwitchID"),
                 note = column(t->type, "NormalMIDINoteNumber");
    std::map<long long, std::vector<long long>> keysOf;
    for (const Row& r : t->rows) {
      noteOf[sw.integer(r)] = static_cast<int>(note.integer(r, 60));
      if (const auto d = divisionOf.find(kb.integer(r)); d != divisionOf.end() && d->second != 0)
        keysOf[d->second].push_back(sw.integer(r));
    }
    for (auto& [division, keys] : keysOf)
      if (inputs.count(division) == 0) inputs[division] = std::move(keys);
  }

  // Each key's pallets, once per division: key -> pallets down its own links,
  // not through another key.
  std::map<long long, std::vector<std::pair<int, std::vector<long long>>>> palletsOfKey;
  for (const auto& [division, keys] : inputs) {
    auto& list = palletsOfKey[division];
    for (const long long key : keys) {
      std::vector<long long> down{key}, found;
      std::set<long long> seen{key};
      while (!down.empty()) {
        const long long at = down.back();
        down.pop_back();
        if (pallets.count(at) != 0) found.push_back(at);
        if (at != key && noteOf.count(at) != 0) continue;
        if (const auto it = bySource.find(at); it != bySource.end())
          for (const long long next : it->second)
            if (seen.insert(next).second) down.push_back(next);
      }
      if (!found.empty()) list.emplace_back(noteOf[key], std::move(found));
    }
  }

  for (SourceStop& s : stops) {
    if (!s.ranks.empty() || s.switchId == 0) continue;
    std::set<long long> reached{s.switchId};
    std::vector<long long> down{s.switchId};
    while (!down.empty()) {
      const long long at = down.back();
      down.pop_back();
      if (at != s.switchId && noteOf.count(at) != 0) continue;
      if (const auto it = byEither.find(at); it != byEither.end())
        for (const long long next : it->second)
          if (reached.insert(next).second) down.push_back(next);
    }
    const auto keys = palletsOfKey.find(s.divisionId);
    if (keys == palletsOfKey.end()) continue;
    // Rank -> key -> the shift nearest to none.
    std::map<long long, std::map<int, int>> shifts;
    for (const auto& [note, list] : keys->second)
      for (const long long p : list) {
        if (reached.count(p) == 0) continue;
        for (const PalletPipe& pipe : pallets[p]) {
          const int shift = pipe.note - note;
          auto& at = shifts[pipe.rank];
          const auto it = at.find(note);
          if (it == at.end() || std::abs(shift) < std::abs(it->second)) at[note] = shift;
        }
      }
    for (const auto& [rankId, notes] : shifts) {
      SourceStopRank run{rankId, 0, 0, 0, 0};
      for (const auto& [note, shift] : notes) {
        if (run.notes > 0 && shift == run.shift && note == run.firstNote + run.notes) {
          ++run.notes;
          continue;
        }
        if (run.notes > 0) s.ranks.push_back(run);
        run = {rankId, note, 1, shift, 0};
      }
      if (run.notes > 0) s.ranks.push_back(run);
      s.wired = true;
    }
  }
}

const SourceStop* SourceOrgan::stop(long long id) const {
  for (const SourceStop& s : stops)
    if (s.id == id) return &s;
  return nullptr;
}

std::map<std::string, int> SourceOrgan::perspectives() const {
  std::map<std::string, int> out;
  int all = 0;
  for (const SourceRank& k : ranks) {
    if (k.pipes == 0 || k.noise) continue;
    ++all;
    if (!k.perspective.empty()) ++out[k.perspective];
  }
  // A bracket on a few ranks ("Cornet (5 rgs)") is no position.
  for (auto it = out.begin(); it != out.end();) it = it->second * 10 < all ? out.erase(it) : std::next(it);
  if (out.size() < 2) out.clear();
  return out;
}

std::string SourceOrgan::root() const {
  const std::filesystem::path folder = mp::pathOf(path).parent_path();
  std::string name = mp::utf8Of(folder.filename());
  for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return mp::utf8Of(name == "organdefinitions" ? folder.parent_path() : folder);
}

std::string SourceOrgan::asText() const {
  std::ostringstream o;
  o << name << "  (" << format << ", organ " << organId << ")\n";
  o << divisions.size() << " divisions, " << stops.size() << " stops, " << ranks.size() << " ranks, " << samples
    << " samples";
  if (encryptedSamples > 0) o << ", " << encryptedSamples << " encrypted";
  o << "\n\nPackages\n";
  for (const SourcePackage& p : packages)
    o << "  " << p.id << "  " << p.samples << " samples  " << p.name << (p.supplier.empty() ? "" : "  [" + p.supplier + "]")
      << "\n";
  std::set<long long> used;
  for (const SourceDivision& d : divisions) {
    o << "\n" << (d.name.empty() ? "Division " + std::to_string(d.id) : d.name) << "\n";
    for (const SourceStop& s : stops) {
      if (s.divisionId != d.id) continue;
      o << "  " << s.name;
      std::set<long long> seen;
      for (const SourceStopRank& sr : s.ranks) {
        if (!seen.insert(sr.rankId).second) continue;
        used.insert(sr.rankId);
        const SourceRank* k = rank(sr.rankId);
        if (k == nullptr) continue;
        o << "\n      rank " << k->id << "  " << k->name << "  " << k->pipes << " pipes";
        if (k->lowestNote >= 0) o << " from " << k->lowestNote;
        if (!k->footage().empty()) o << "  " << k->footage() << "'";
        o << "  " << k->attacks << "+" << k->releases << " samples";
        if (k->sampledTremulant) o << "  tremulant sampled";
        if (sr.tremulantRankId != 0) o << "  tremulant rank " << sr.tremulantRankId;
        if (k->enclosureId != 0) o << "  enclosed";
        if (sr.shift != 0) o << "  shift " << sr.shift;
      }
      o << "\n";
    }
  }
  bool header = false;
  for (const SourceRank& k : ranks) {
    if (used.count(k.id) != 0) continue;
    if (!header) o << "\nRanks no stop plays\n";
    header = true;
    o << "  rank " << k.id << "  " << k.name << "  " << k.pipes << " pipes\n";
  }
  for (const std::string& n : notes) o << "note: " << n << "\n";
  return o.str();
}

std::string SourceOrgan::asJson() const {
  std::ostringstream o;
  o << "{\"name\":" << jsonText(name) << ",\"format\":" << jsonText(format) << ",\"organId\":" << organId
    << ",\"samples\":" << samples << ",\"encryptedSamples\":" << encryptedSamples << ",\"packages\":[";
  for (size_t i = 0; i < packages.size(); ++i)
    o << (i ? "," : "") << "{\"id\":" << packages[i].id << ",\"name\":" << jsonText(packages[i].name)
      << ",\"supplier\":" << jsonText(packages[i].supplier) << ",\"samples\":" << packages[i].samples << "}";
  o << "],\"divisions\":[";
  for (size_t i = 0; i < divisions.size(); ++i)
    o << (i ? "," : "") << "{\"id\":" << divisions[i].id << ",\"name\":" << jsonText(divisions[i].name) << "}";
  o << "],\"stops\":[";
  for (size_t i = 0; i < stops.size(); ++i) {
    o << (i ? "," : "") << "{\"id\":" << stops[i].id << ",\"name\":" << jsonText(stops[i].name)
      << ",\"division\":" << stops[i].divisionId << ",\"ranks\":[";
    for (size_t j = 0; j < stops[i].ranks.size(); ++j) {
      const SourceStopRank& sr = stops[i].ranks[j];
      o << (j ? "," : "") << "{\"rank\":" << sr.rankId << ",\"firstNote\":" << sr.firstNote << ",\"notes\":"
        << sr.notes << ",\"shift\":" << sr.shift << "}";
    }
    o << "]}";
  }
  o << "],\"ranks\":[";
  for (size_t i = 0; i < ranks.size(); ++i) {
    const SourceRank& k = ranks[i];
    o << (i ? "," : "") << "{\"id\":" << k.id << ",\"name\":" << jsonText(k.name) << ",\"pipes\":" << k.pipes
      << ",\"lowestNote\":" << k.lowestNote << ",\"highestNote\":" << k.highestNote << ",\"layers\":" << k.layers
      << ",\"attacks\":" << k.attacks << ",\"releases\":" << k.releases << ",\"footage\":"
      << jsonText(k.footage()) << ",\"sampledTremulant\":" << (k.sampledTremulant ? "true" : "false")
      << ",\"packages\":[";
    size_t n = 0;
    for (const long long p : k.packages) o << (n++ ? "," : "") << p;
    o << "]}";
  }
  o << "]}\n";
  return o.str();
}

}  // namespace composite
