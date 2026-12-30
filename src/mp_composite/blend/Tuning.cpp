#include "Tuning.h"

#include "PathCase.h"
#include "Temperament.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace composite {

namespace {

double between(double hz, double other) { return hz > 0.0 && other > 0.0 ? 1200.0 * std::log2(hz / other) : 0.0; }

// A pipe's pitch in equal temperament from A at `a`.
double nominal(double a, int note, double harmonic) { return a * std::pow(2.0, (note - 69) / 12.0) * harmonic / 8.0; }

bool octaveRank(double harmonic) {
  const int h = static_cast<int>(harmonic);
  return h > 0 && h == harmonic && (h & (h - 1)) == 0;
}

int pitchClass(int note) { return ((note % 12) + 12) % 12; }

double middle(std::vector<double>& v) {
  const auto m = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
  std::nth_element(v.begin(), m, v.end());
  return *m;
}

Offsets fromA(const std::vector<double>& cents) {
  Offsets o{};
  for (size_t i = 0; i < 12 && i < cents.size(); ++i) o[i] = cents[i] - (cents.size() > 9 ? cents[9] : 0.0);
  return o;
}

// The note written in a WAV or WavPack file's smpl chunk, with its fraction;
// negative where there is none.
double noteInFile(const std::filesystem::path& file) {
  std::ifstream f(file, std::ios::binary);
  const auto u32 = [](const char* b) {
    uint32_t v = 0;
    for (int i = 3; i >= 0; --i) v = v << 8 | static_cast<unsigned char>(b[i]);
    return v;
  };
  char head[12], fields[20];
  if (!f.read(head, 12) || std::string(head, 4) != "RIFF") return -1.0;
  for (std::streamoff at = 12; f.seekg(at) && f.read(head, 8);) {
    const uint32_t size = u32(head + 4);
    if (std::string(head, 4) == "smpl")
      return f.read(fields, 20) ? u32(fields + 12) + u32(fields + 16) / 4294967296.0 : -1.0;
    at += 8 + static_cast<std::streamoff>(size) + (size & 1);
  }
  return -1.0;
}

// Its A pipes of octave ranks: the pitch in the file, against the one the
// definition gives the sample, with the layer's own correction. An organ made
// of several others corrects each of them this way and says it nowhere else.
double unseenPitch(const SourceOrgan& organ) {
  const Table *pipes = organ.doc.table("Pipe_SoundEngine01"), *layers = organ.doc.table("Pipe_SoundEngine01_Layer"),
              *attacks = organ.doc.table("Pipe_SoundEngine01_AttackSample"), *samples = organ.doc.table("Sample");
  if (pipes == nullptr || layers == nullptr || attacks == nullptr || samples == nullptr) return 0.0;
  const Column pipeId = column(pipes->type, "PipeID"), rank = column(pipes->type, "RankID"),
               note = column(pipes->type, "NormalMIDINoteNumber"),
               harmonic = column(pipes->type, "Pitch_Tempered_RankBasePitch64ftHarmonicNum"),
               scheme = column(pipes->type, "Pitch_Tempered_BaseTuningSchemeCode"),
               layerId = column(layers->type, "LayerID"), layerPipe = column(layers->type, "PipeID"),
               detune = column(layers->type, "PitchLvl_DetuningPercentSemitones"),
               attackLayer = column(attacks->type, "LayerID"), attackSample = column(attacks->type, "SampleID"),
               sampleId = column(samples->type, "SampleID"), package = column(samples->type, "InstallationPackageID"),
               name = column(samples->type, "SampleFilename"), method = column(samples->type, "Pitch_SpecificationMethodCode"),
               sampleNote = column(samples->type, "Pitch_NormalMIDINoteNumber"),
               sampleHarmonic = column(samples->type, "Pitch_RankBasePitch64ftHarmonicNum");
  std::set<long long> wantedPipes;
  std::map<long long, int> ofRank;
  for (const Row& r : pipes->rows) {
    const SourceRank* k = organ.rank(rank.integer(r));
    if (k == nullptr || k->noise || isCeleste(k->name) || scheme.integer(r, 1) == 4) continue;
    if (!octaveRank(harmonic.number(r, 8.0)) || pitchClass(static_cast<int>(note.integer(r, 60))) != 9) continue;
    if (ofRank[k->id]++ < 3) wantedPipes.insert(pipeId.integer(r));
  }
  std::map<long long, double> byLayer;  // the first layer of each pipe
  for (const Row& r : layers->rows)
    if (wantedPipes.erase(layerPipe.integer(r)) != 0) byLayer[layerId.integer(r)] = detune.number(r, 0.0);
  std::multimap<long long, double> bySample;
  for (const Row& r : attacks->rows)
    if (const auto it = byLayer.find(attackLayer.integer(r)); it != byLayer.end()) {
      bySample.emplace(attackSample.integer(r), it->second);
      byLayer.erase(it);
    }
  const std::filesystem::path root = mp::pathOf(organ.root()) / "OrganInstallationPackages";
  std::vector<double> cents;
  for (const Row& r : samples->rows) {
    const auto [from, to] = bySample.equal_range(sampleId.integer(r));
    // Told by a frequency or by the file: the player knows it already.
    if (from == to || method.integer(r, 1) != 3) continue;
    std::string file = name.text(r), folder = std::to_string(package.integer(r));
    std::replace(file.begin(), file.end(), '\\', '/');
    if (folder.size() < 6) folder.insert(0, 6 - folder.size(), '0');
    const double written = noteInFile(mp::resolvePathIgnoringCase(root / folder / mp::pathOf(file)));
    if (written < 1.0) continue;
    const double told = sampleNote.number(r, 60.0) + 12.0 * std::log2(std::max(1.0, sampleHarmonic.number(r, 8.0)) / 8.0);
    for (auto it = from; it != to; ++it) {
      // A file may name another octave than its pipe's.
      const double c = std::remainder(100.0 * (written - told) + it->second, 1200.0);
      if (std::abs(c) < 90.0) cents.push_back(c);
    }
  }
  if (cents.size() < 6) return 0.0;
  const double m = middle(cents);
  const auto close = std::count_if(cents.begin(), cents.end(), [m](double c) { return std::abs(c - m) < 12.0; });
  // One pitch for the whole organ, or nothing to go by.
  return std::abs(m) >= 1.5 && close * 2 > static_cast<std::ptrdiff_t>(cents.size()) ? m : 0.0;
}

}  // namespace

OwnTuning ownTuning(const SourceOrgan& organ) {
  OwnTuning t;
  if (const Table* g = organ.doc.table("_General"); g != nullptr && !g->rows.empty()) {
    const double hz = column("_General", "AudioEngine_BasePitchHz").number(g->rows.front(), 0.0);
    // The conversion writes 440 for every GrandOrgue organ: no word of its own.
    if (hz >= 200.0 && hz <= 900.0 && organ.format != "GrandOrgue") t.pitchHz = hz, t.stated = true;
  }
  if (const Table* g = organ.doc.table("Temperament"); g != nullptr && !g->rows.empty()) {
    static const char* const kNotes[] = {"C", "Csharp", "D", "Dsharp", "E", "F", "Fsharp", "G", "Gsharp", "A", "Asharp", "B"};
    const Row& r = g->rows.front();
    t.temperament = column("Temperament", "Name").text(r);
    for (size_t i = 0; i < 12; ++i) {
      const Column c = column("Temperament", std::string("CentsOffset") + kNotes[i]);
      if (c.text(r).empty()) continue;
      t.offsets[i] = c.number(r, 0.0);
      t.tempered = true;
    }
    if (const mp::Temperament* known = t.tempered ? nullptr : mp::findTemperament(t.temperament); known != nullptr) {
      std::copy_n(known->centsOffset12.begin(), 12, t.offsets.begin());
      t.tempered = true;
    }
  }
  if (!t.stated && organ.format != "GrandOrgue") t.unseen = unseenPitch(organ);
  if (t.unseen != 0.0) t.pitchHz = std::round(4400.0 * std::pow(2.0, t.unseen / 1200.0)) / 10.0;
  const Table* pipes = organ.doc.table("Pipe_SoundEngine01");
  if (pipes == nullptr) return t;
  const Column rank = column(pipes->type, "RankID"), note = column(pipes->type, "NormalMIDINoteNumber"),
               harmonic = column(pipes->type, "Pitch_Tempered_RankBasePitch64ftHarmonicNum"),
               scheme = column(pipes->type, "Pitch_Tempered_BaseTuningSchemeCode"),
               original = column(pipes->type, "Pitch_OriginalOrgan_PitchHz");
  std::array<std::vector<double>, 12> found;
  for (const Row& r : pipes->rows) {
    const double hz = original.number(r, 0.0), h = harmonic.number(r, 8.0);
    if (!(hz > 0.0) || !octaveRank(h) || scheme.integer(r, 1) == 4) continue;
    if (const SourceRank* k = organ.rank(rank.integer(r)); k == nullptr || k->noise || isCeleste(k->name)) continue;
    const int n = static_cast<int>(note.integer(r, 60));
    const double cents = between(hz, nominal(440.0, n, h));
    if (std::abs(cents) < 150.0) found[static_cast<size_t>(pitchClass(n))].push_back(cents);
  }
  if (std::any_of(found.begin(), found.end(), [](const auto& v) { return v.size() < 3; })) return t;
  const double a = middle(found[9]);
  for (size_t i = 0; i < 12; ++i) t.recorded[i] = middle(found[i]) - a;
  t.measured = true;
  if (!t.stated && t.unseen == 0.0) t.pitchHz = std::round(4400.0 * std::pow(2.0, a / 1200.0)) / 10.0;
  return t;
}

std::vector<std::string> temperamentNames() {
  std::vector<std::string> names;
  for (const mp::Temperament& t : mp::temperamentLibrary()) names.push_back(t.name);
  return names;
}

bool readTemperament(const std::string& path, Tuning& out, std::string& error) {
  std::ifstream f(mp::pathOf(path), std::ios::binary);
  std::stringstream text;
  text << f.rdbuf();
  if (!f) {
    error = "cannot read " + path;
    return false;
  }
  mp::Temperament t;
  if (!(text.str().find('<') != std::string::npos ? mp::parseHauptwerkTemperament(text.str(), t, error)
                                                  : mp::parseScala(text.str(), t, error)))
    return false;
  out.temperament = t.name.empty() ? "From a file" : t.name;
  out.offsets = t.centsOffset12;
  return true;
}

bool isCeleste(const std::string& name) {
  std::string s;
  for (const char c : name) s += static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
  for (const char* word : {"celeste", "c\xc3\xa9leste", "coelest", "c\xc5\x93leste", "unda maris", "ondamaris", "onda maris", "vox angelica",
                           "schwebung", "piffaro", "bifara", "biffara", "fiffaro", "voce umana", "bebung"})
    if (s.find(word) != std::string::npos) return true;
  return false;
}

Tuner::Tuner(const Composite& c, const std::map<int, const SourceOrgan*>& organs) {
  for (const auto& [id, organ] : organs) {
    Source s;
    s.own = ownTuning(*organ);
    s.relative = organ->format == "GrandOrgue";
    if (const SourceRef* ref = c.source(id)) s.fromSamples = s.relative && ref->samplePitch, s.stated = ref->pitchHz;
    sources_[id] = std::move(s);
  }
  each_ = c.tuning.eachPitch;
  pitch_ = c.tuning.pitchHz > 0.0 ? c.tuning.pitchHz : sources_.empty() ? 440.0 : recordedAt(sources_.begin()->first);
  name_ = c.tuning.temperament;
  recorded_ = name_ == Tuning::kRecorded;
  if (name_.empty() || recorded_) return;
  if (c.tuning.offsets.size() == 12) offsets_ = fromA(c.tuning.offsets), common_ = true;
  else if (const mp::Temperament* t = mp::findTemperament(name_)) offsets_ = fromA(t->centsOffset12), common_ = true;
}

double Tuner::recordedAt(int source) const {
  const auto it = sources_.find(source);
  if (it == sources_.end()) return 440.0;
  return it->second.stated > 0.0 ? it->second.stated : it->second.own.pitchHz > 0.0 ? it->second.own.pitchHz : 440.0;
}

bool Tuner::pitchKnown(int source) const {
  const auto it = sources_.find(source);
  return it != sources_.end() && (it->second.stated > 0.0 || it->second.own.pitchHz > 0.0);
}

bool Tuner::fromSamples(int source) const {
  const auto it = sources_.find(source);
  return it != sources_.end() && it->second.fromSamples;
}

double Tuner::cents(int source, const Pipe& p) const {
  const auto it = sources_.find(source);
  if (it == sources_.end()) return p.cents;
  const Source& s = it->second;
  const size_t at = static_cast<size_t>(pitchClass(p.note));
  // From the composite's A to the source's own, where each keeps its own.
  // The player takes the pipes for lower than they sound by what it cannot see.
  const double own = (each_ ? between(recordedAt(source), pitch_) : 0.0) - s.own.unseen;
  if (s.relative) {
    if (s.fromSamples && !p.celeste) return own;
    // The engine takes the recording for A = 440 and moves it to the
    // composite's A: from there to where it should stand.
    const double as440 = p.cents - between(pitch_, 440.0) + (each_ ? 0.0 : between(pitch_, recordedAt(source)));
    return s.fromSamples && common_ ? as440 - offsets_[at] : as440;
  }
  if (recorded_ && p.originalHz > 0.0) {
    const double there = between(p.originalHz, nominal(recordedAt(source), p.note, p.harmonic));
    if (std::abs(there) < 200.0) return there + own;
  }
  return p.cents + own + (!common_ && !recorded_ && s.own.tempered ? s.own.offsets[at] : 0.0);
}

}  // namespace composite
