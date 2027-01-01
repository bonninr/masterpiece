#include "OrganEar.h"

#include "../mp_audio/SampleLibrary.h"
#include "../mp_control/Registration.h"
#include "../mp_sampler/SplitRice.h"
#include "PipeVoice.h"
#include "StopTypes.h"
#include "SynthSource.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <utility>
#include <vector>

namespace mp::synth {
namespace {

// Frames of a sample in memory, one channel after another in each. Fewer than
// asked for at its end.
int64_t readFrames(const SampleBuffer& b, int64_t from, int64_t count, std::vector<float>& out, std::vector<int32_t>& counts) {
  const int channels = std::max(1, b.numChannels);
  count = std::min(count, b.numFrames - from);
  if (from < 0 || count <= 0) return 0;
  out.resize(static_cast<size_t>(count * channels));
  if (b.coded != nullptr) {
    counts.resize(out.size());
    if (!decodeSplitRiceFrames(*b.coded, static_cast<uint64_t>(from), static_cast<uint64_t>(count), counts.data())) return 0;
    for (size_t i = 0; i < out.size(); ++i) out[i] = static_cast<float>(counts[i]) * b.pcmScale;
    return count;
  }
  for (int64_t f = 0; f < count; ++f)
    for (int c = 0; c < channels; ++c) out[static_cast<size_t>(f * channels + c)] = b.sample(from + f, c);
  return count;
}

// The mean power of one channel, in dB.
double powerDb(const float* x, size_t n) {
  double sum = 0.0;
  for (size_t i = 0; i < n; ++i) sum += static_cast<double>(x[i]) * x[i];
  return 10.0 * std::log10(std::max(1.0e-14, sum / static_cast<double>(std::max<size_t>(1, n))));
}

template <class T>
T median(std::vector<T> v) {
  if (v.empty()) return T{};
  std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end());
  return v[v.size() / 2];
}

// The recorded ranks a stop plays, one for each perspective it was recorded
// in.
std::vector<const mp::Rank*> ranksOf(const OrganModel& model, const mp::Stop& stop, const Ranks& which) {
  std::set<Id> ids(stop.palletRanks.begin(), stop.palletRanks.end());
  for (const auto& e : stop.ranks)
    if (!e.isActionNoise()) ids.insert(e.rankId);
  std::vector<const mp::Rank*> out;
  for (const Id id : ids) {
    if (!which.takes(id)) continue;
    const auto r = model.ranks.find(id);
    if (r == model.ranks.end()) continue;
    const mp::Rank& rank = r->second;
    if (!rank.generated && !rank.isNoise && !rank.noiseEffect && !rank.percussive) out.push_back(&rank);
  }
  return out;
}

// An octave's share of a tone at `hz`, as the filter below has it.
double octaveShare(int band, double hz, double rate) {
  if (hz >= 0.5 * rate) return 0.0;
  constexpr double kPi = 3.141592653589793;
  const double r = std::tan(kPi * hz / rate) / std::tan(kPi * octaveHz(band) / rate);
  const double side = r / 1.4142135623730951;
  return side * side / ((1.0 - r * r) * (1.0 - r * r) + side * side);
}

// The power a sound has in an octave: a band-pass an octave wide.
double octavePower(const std::vector<float>& x, int channels, int band, double rate) {
  const double w = std::tan(3.141592653589793 * octaveHz(band) / rate), side = w / 1.4142135623730951, n = 1.0 / (1.0 + side + w * w);
  const double b0 = side * n, a1 = 2.0 * (w * w - 1.0) * n, a2 = (1.0 - side + w * w) * n;
  double sum = 0.0;
  size_t count = 0;
  for (int c = 0; c < channels; ++c) {
    double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
    const size_t frames = x.size() / static_cast<size_t>(channels);
    for (size_t f = 0; f < frames; ++f) {
      const double in = x[f * static_cast<size_t>(channels) + static_cast<size_t>(c)];
      const double y = b0 * (in - x2) - a1 * y1 - a2 * y2;
      x2 = x1;
      x1 = in;
      y2 = y1;
      y1 = y;
      // Its beginning is the filter's, not the pipe's.
      if (f >= frames / 4) {
        sum += y * y;
        ++count;
      }
    }
  }
  return sum / static_cast<double>(std::max<size_t>(1, count));
}

// One pipe of the organ, as it stands in its samples.
struct Heard {
  double held = 0.0;  // power of one channel
  double left = 0.0, right = 0.0, both = 0.0;  // in stereo: the sides' powers and their product
  std::array<double, kOctaves> bands{};
  bool tells = false;
  std::vector<double> fall;  // power every 20 ms after the key, for a held note of 1
};

// Adds a pipe's fall to those of others, at its power.
void addFall(std::vector<double>& sum, const std::vector<double>& fall, double power) {
  if (sum.size() < fall.size()) sum.resize(fall.size(), 0.0);
  for (size_t i = 0; i < fall.size(); ++i) sum[i] += power * fall[i];
}
std::vector<float> fallDb(const std::vector<double>& sum, double power) {
  std::vector<float> out;
  for (const double p : sum) out.push_back(static_cast<float>(10.0 * std::log10(std::max(1.0e-14, p / power))));
  return out;
}

struct Ear {
  Ear(const SampleProvider& samples, bool octaves) : samples_(samples), octaves_(octaves) {}

  bool hear(const mp::Pipe& pipe, Heard& out) {
    for (const auto& layer : pipe.layers) {
      if (layer.attacks.empty()) continue;
      const SampleBuffer* a = samples_(layer.attacks.front().sample.sampleId);
      if (a == nullptr || !a->here() || a->sampleRate <= 0.0) continue;
      // The loop of the held note, or the last of what is in memory of a note
      // whose rest is on the disk.
      constexpr int64_t kHeld = 16384;
      int64_t from = a->loopStart, n = std::min(a->loopEnd - a->loopStart, kHeld);
      if (!a->loops()) {
        if (!a->streams()) continue;
        n = std::min(kHeld, a->numFrames / 2);
        from = a->numFrames - n;
      }
      n = readFrames(*a, from, n, x_, counts_);
      if (n < 512) continue;
      const double held = powerDb(x_.data(), x_.size());
      if (held < -90.0) continue;
      out.held = std::pow(10.0, (held + layer.gainDb) / 10.0);
      if (a->numChannels == 2)
        for (size_t i = 0; i + 1 < x_.size(); i += 2) {
          const double l = x_[i], r = x_[i + 1], scale = std::pow(10.0, layer.gainDb / 10.0) / static_cast<double>(x_.size() / 2);
          out.left += scale * l * l;
          out.right += scale * r * r;
          out.both += scale * l * r;
        }
      for (int b = 0; octaves_ && b < kOctaves; ++b)
        out.bands[static_cast<size_t>(b)] =
            octaveHz(b) < 0.45 * a->sampleRate
                ? octavePower(x_, std::max(1, a->numChannels), b, a->sampleRate) * std::pow(10.0, layer.gainDb / 10.0)
                : 0.0;
      listenToRelease(layer, held, out);
      return true;
    }
    return false;
  }

private:
  void listenToRelease(const PipeLayer& layer, double held, Heard& out) {
    // The release of a note held long.
    const ReleaseSample* row = nullptr;
    for (const auto& r : layer.releases)
      if (!r.empty && (row == nullptr || r.holdTimeMsHigh > row->holdTimeMsHigh)) row = &r;
    if (row == nullptr) return;
    const SampleBuffer* b = samples_(row->sample.sampleId);
    if (b == nullptr || !b->here() || b->sampleRate <= 0.0) return;
    out.tells = true;
    const bool inside = row->loadStartValue > 0 || row->loadStartType > 0;
    int64_t at = !inside ? 0 : b->releaseCue > 0 ? b->releaseCue : b->loopEnd > 0 && b->loopEnd < b->numFrames ? b->loopEnd : 0;
    // Four seconds, in steps of 20 ms.
    const auto window = static_cast<int64_t>(b->sampleRate * 0.02);
    for (; at + window <= b->numFrames && out.fall.size() < 200; at += window) {
      if (readFrames(*b, at, window, x_, counts_) < window) break;
      out.fall.push_back(std::pow(10.0, (powerDb(x_.data(), x_.size()) - held) / 10.0));
    }
  }

  SampleProvider samples_;
  bool octaves_;
  std::vector<float> x_;
  std::vector<int32_t> counts_;
};

}  // namespace

std::vector<HeardPipe> hearPipes(const OrganModel& model, const SampleLibrary& samples, const mp::Stop& stop, const std::vector<int>& keys,
                                 bool octaves, const Ranks& which) {
  Ear ear(samples.provider(), octaves);
  std::vector<HeardPipe> out;
  // Some sets number every rank as an 8' one, and only the stop's name tells
  // its length. A stop that borrows its pipes from another key keeps the
  // rank's.
  const double named = stopFootage(stop.name);
  const auto feetOf = [&](const mp::Rank& rank, const mp::Pipe& pipe) {
    const bool borrowed = std::any_of(stop.ranks.begin(), stop.ranks.end(),
                                      [&](const StopRankEntry& e) { return e.rankId == rank.rankId && e.midiIncrement != 0; });
    return named > 0.0 && !borrowed && pipe.basePitch64ftHarmonicNum == 8 ? named : 64.0 / pipe.basePitch64ftHarmonicNum;
  };
  const auto ranks = ranksOf(model, stop, which);
  for (const int key : keys) {
    HeardPipe p;
    p.stop = stop.stopId;
    p.key = key;
    double power = 0.0, loudest = 0.0, falling = 0.0, left = 0.0, right = 0.0, both = 0.0;
    std::array<double, kOctaves> bands{};
    std::vector<double> fall;
    for (const mp::Rank* rank : ranks)
      for (const auto& pipe : rank->pipes) {
        if (pipe.midiNote != key || pipe.basePitch64ftHarmonicNum <= 0) continue;
        Heard h;
        if (!ear.hear(pipe, h)) break;
        const double louder = which.louder ? std::pow(10.0, which.louder(rank->rankId) / 10.0) : 1.0;
        h.held *= louder;
        power += h.held;
        left += h.left * louder;
        right += h.right * louder;
        both += h.both * louder;
        for (size_t b = 0; b < bands.size(); ++b) bands[b] += h.bands[b] * louder;
        if (h.tells) {
          addFall(fall, h.fall, h.held);
          falling += h.held;
        }
        if (h.held > loudest) {
          loudest = h.held;
          p.feet = feetOf(*rank, pipe);
        }
        break;
      }
    if (!(power > 0.0)) continue;
    p.levelDb = 10.0 * std::log10(power);
    p.stereo = left > 0.0 && right > 0.0;
    if (p.stereo) p.likeness = both / std::sqrt(left * right);
    for (size_t b = 0; b < bands.size(); ++b) p.bandsDb[b] = 10.0 * std::log10(std::max(1.0e-14, bands[b]));
    p.tells = falling > 0.0;
    if (p.tells) {
      p.fallDb = fallDb(fall, falling);
      double share = 0.0, seconds = 0.0;
      p.room = roomOf(p.fallDb, 0.02, 0.0, share, seconds);
    }
    out.push_back(p);
  }
  return out;
}

std::string typeNamed(const std::string& stopName) {
  // The kinds under their names in other languages, as far as these begin
  // alike. The longest word found in a stop's name decides.
  static constexpr std::pair<const char*, const char*> kWords[] = {
      {"princip", "Principal"},     {"prinzip", "Principal"},     {"pryncyp", "Principal"},      {"praestant", "Principal"},
      {"octav", "Principal"},       {"oktav", "Principal"},       {"oktaw", "Principal"},        {"octaaf", "Principal"},
      {"ottav", "Principal"},       {"fifteenth", "Doublette"},   {"twelfth", "Quinte"},         {"quint", "Quinte"},
      {"kwint", "Quinte"},          {"violon", "Contrebasse"},    {"kontraba", "Contrebasse"},   {"contraba", "Contrebasse"},
      {"gedack", "Bourdon"},        {"gedakt", "Bourdon"},        {"gedact", "Bourdon"},         {"gedeckt", "Bourdon"},
      {"gedekt", "Bourdon"},        {"holpijp", "Bourdon"},       {"bordun", "Bourdon"},         {"bordon", "Bourdon"},
      {"subba", "Subbass"},         {"untersatz", "Subbass"},     {"rohr", "Rohrfl\xC3\xB6te"},  {"roer", "Rohrfl\xC3\xB6te"},
      {"rorfl", "Rohrfl\xC3\xB6te"}, {"flot", "Fl\xC3\xBBte"},      {"flojt", "Fl\xC3\xBBte"},     {"fluit", "Fl\xC3\xBBte"},
      {"flet", "Fl\xC3\xBBte"},      {"flaut", "Flauto"},          {"nachthorn", "Cor de nuit"},  {"quintad", "Quintaton"},
      {"quintat", "Quintaton"},     {"nasat", "Nasard"},          {"nasaa", "Nasard"},           {"nazard", "Nasard"},
      {"terz", "Tierce"},           {"ters", "Tierce"},           {"tercj", "Tierce"},           {"gamb", "Gambe"},
      {"viola", "Gambe"},           {"violonc", "Violoncelle"},   {"salicet", "Salicional"},     {"celest", "Voix c\xC3\xA9leste"},
      {"trompet", "Trompette"},     {"trumpet", "Trompette"},     {"tromba", "Trompette"},       {"trabka", "Trompette"},
      {"clarion", "Clairon"},       {"posaun", "Posaune"},        {"bazuin", "Posaune"},         {"basun", "Posaune"},
      {"puzon", "Posaune"},         {"trombon", "Posaune"},       {"fagot", "Basson"},           {"bassoon", "Basson"},
      {"dulcian", "Dulzian"},       {"hautbo", "Hautbois"},       {"hobo", "Oboe"},              {"krum", "Cromorne"},
      {"krom", "Cromorne"},         {"clarinet", "Clarinette"},   {"klarinet", "Clarinette"},    {"schalm", "Schalmei"},
      {"skalm", "Schalmei"},        {"szalm", "Schalmei"},          {"vox humana", "Voix humaine"}, {"horn", "Trompette harmonique"},
      {"stopdiapason", "Stopped Diapason"}, {"stop diapason", "Stopped Diapason"}, {"stopt diapason", "Stopped Diapason"}};
  const StopFamily family = classifyStop(stopName);
  if (family == StopFamily::Effect) return {};
  const std::string name = normaliseStopName(stopName);
  std::string best;
  size_t length = 0;
  for (const auto& type : StopTypes::get().names()) {
    const std::string t = normaliseStopName(type);
    if (t.size() > length && name.find(t) != std::string::npos) {
      best = type;
      length = t.size();
    }
  }
  for (const auto& [word, type] : kWords)
    if (std::strlen(word) > length && name.find(word) != std::string::npos) {
      best = type;
      length = std::strlen(word);
    }
  if (!best.empty()) return best;
  switch (family) {
    case StopFamily::Principal: return "Principal";
    case StopFamily::Flute: return "Rohrflöte";
    case StopFamily::String: return "Salicional";
    case StopFamily::Reed: return "Trompette";
    default: return {};
  }
}

std::array<double, kOctaves> octavesOf(const PipeParams& p) {
  std::array<double, kOctaves> out{};
  double all = 0.0;
  std::array<double, kOctaves> power{};
  for (int i = 0; i < p.harmonics; ++i) {
    const double hz = p.f0 * (i + 1), a = std::pow(10.0, p.hDb[static_cast<size_t>(i)] / 10.0);
    if (hz >= 20000.0) break;
    all += a;
    for (int b = 0; b < kOctaves; ++b) power[static_cast<size_t>(b)] += a * octaveShare(b, hz, 48000.0);
  }
  for (size_t b = 0; b < out.size(); ++b) out[b] = 10.0 * std::log10(std::max(1.0e-14, power[b] / std::max(1.0e-14, all)));
  return out;
}

bool roomOf(const std::vector<float>& levelsDb, double step, double heldDb, double& share, double& seconds) {
  // The pipe itself has stopped after an eighth of a second; what falls from
  // there on, straight in dB, is the room. The end of a release is noise, or
  // a fade the editor made: the line is drawn above both.
  const auto first = static_cast<size_t>(std::lround(0.12 / step));
  if (levelsDb.size() < first + 10) return false;
  const float floor = *std::min_element(levelsDb.begin(), levelsDb.end()) + 12.0f;
  const float from = levelsDb[first], to = std::max(floor, from - 30.0f);
  double n = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
  for (size_t i = first; i < levelsDb.size() && levelsDb[i] > to; ++i) {
    const double t = (static_cast<double>(i) + 0.5) * step, y = levelsDb[i];
    n += 1;
    sx += t;
    sy += y;
    sxx += t * t;
    sxy += t * y;
  }
  if (n < 6) return false;
  const double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);
  if (!(slope < -4.0)) return false;
  seconds = -60.0 / slope;
  share = std::clamp(std::pow(10.0, ((sy - slope * sx) / n - heldDb) / 10.0), 0.0, 0.9);
  return true;
}

OrganSound listenTo(const OrganModel& model, const SampleLibrary& samples, Id division, const Ranks& which) {
  const std::vector<int> keys{48, 55, 60, 67};
  struct Known {
    const mp::Stop* stop;
    std::string type;
    float louderDb;  // than one pipe a key
  };
  const bool some = !which.only.empty();
  // Stops of one pipe a key, by the kind their name tells. Where too few names
  // tell one, those of an 8' stop between a principal and a flute.
  const auto stopsOf = [&](Id of, bool named) {
    std::vector<Known> out;
    for (const auto& [id, stop] : model.stops) {
      if (of != 0 && stop.divisionId != of) continue;
      const auto ranks = ranksOf(model, stop, which);
      if (ranks.empty()) continue;
      const StopFamily family = classifyStop(stop.name);
      // Of the ranks that are named, whatever there is.
      const bool mixture = family == StopFamily::Mixture;
      if (family == StopFamily::Effect || (mixture && !some)) continue;
      std::string type = typeNamed(stop.name);
      if (type.empty() == named) continue;
      const auto sounds = [&](const mp::Rank* r) {
        return std::any_of(r->pipes.begin(), r->pipes.end(), [&](const mp::Pipe& p) {
          if (some) return p.basePitch64ftHarmonicNum > 0 && std::find(keys.begin(), keys.end(), p.midiNote) != keys.end();
          return p.midiNote == 60 && (named ? p.basePitch64ftHarmonicNum > 0 : p.basePitch64ftHarmonicNum == 8);
        });
      };
      // A mixture is recorded with its three or four ranks at once.
      if (std::any_of(ranks.begin(), ranks.end(), sounds)) out.push_back({&stop, std::move(type), mixture ? 6.0f : 0.0f});
    }
    return out;
  };
  std::vector<Known> stops;
  for (const bool named : {true, false})
    for (const Id of : {division, Id{0}})
      if (stops.size() < (some ? 1u : 2u))
        if (auto more = stopsOf(of, named); more.size() > stops.size()) stops = std::move(more);
  // A dozen of a big organ's stops, from the first to the last.
  constexpr size_t kMost = 12;
  if (stops.size() > kMost) {
    std::vector<Known> few;
    for (size_t i = 0; i < kMost; ++i) few.push_back(std::move(stops[i * stops.size() / kMost]));
    stops = std::move(few);
  }

  // The falls add up as they do when all of it sounds, each stop at the same
  // power: a single tone in a room falls by leaps.
  std::vector<float> levels, likeness;
  std::vector<double> all;
  int told = 0, rooms = 0;
  double stopsTold = 0.0;
  for (const Known& k : stops) {
    std::vector<double> fall;
    double power = 0.0;
    for (const HeardPipe& p : hearPipes(model, samples, *k.stop, keys, false, which)) {
      PipeParams made;
      float typeDb = -3.0f;
      if (!k.type.empty()) StopTypes::get().pipe(k.type, p.feet, p.key, "", {}, made, typeDb);
      levels.push_back(static_cast<float>(p.levelDb - kPipeDb - typeDb - k.louderDb));
      if (p.stereo) likeness.push_back(static_cast<float>(p.likeness));
      if (!p.tells) continue;
      ++told;
      rooms += p.room ? 1 : 0;
      const double held = std::pow(10.0, p.levelDb / 10.0);
      std::vector<double> one;
      for (const float db : p.fallDb) one.push_back(std::pow(10.0, db / 10.0));
      addFall(fall, one, held);
      power += held;
    }
    if (!(power > 0.0)) continue;
    addFall(all, fall, 1.0 / power);
    stopsTold += 1.0;
  }
  OrganSound out;
  out.pipes = static_cast<int>(levels.size());
  out.organDb = median(levels);
  out.told = told;
  out.rooms = rooms;
  // Where most pipes stop with no room behind them, there is none.
  double share = 0.0, seconds = 0.0;
  if (told > 0 && 2 * rooms >= told && roomOf(fallDb(all, stopsTold), 0.02, 0.0, share, seconds)) {
    out.reverbSeconds = static_cast<float>(seconds);
    // Below half a second it is the pipe; from one second on, a room.
    out.reverb = std::clamp((out.reverbSeconds - 0.6f) / 0.4f, 0.0f, 1.0f) * static_cast<float>(share);
  }
  out.stereo = static_cast<int>(likeness.size());
  if (out.stereo > 0) out.width = std::clamp((1.0f - median(likeness)) / SynthSource::kWidest, 0.0f, 1.0f);
  return out;
}

}  // namespace mp::synth
