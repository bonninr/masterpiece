#include "OwnScale.h"

#include "OrganEdits.h"

#include <algorithm>
#include <cmath>

namespace mp {
namespace {

int harmonicOf(const Pipe& p) { return p.basePitch64ftHarmonicNum > 0 ? p.basePitch64ftHarmonicNum : 8; }

// The pipes that tell: of the organ's own ranks, at the octave or a whole
// number of octaves from it.
template <class F>
void eachTelling(const OrganModel& organ, F f) {
  std::vector<const Rank*> ranks;
  for (const auto& [id, r] : organ.ranks)
    if (!r.isNoise && !r.noiseEffect && !r.generated && !r.percussive && !isEditId(id) && !isCeleste(r.name)) ranks.push_back(&r);
  std::sort(ranks.begin(), ranks.end(), [](const Rank* a, const Rank* b) { return a->rankId < b->rankId; });
  for (const Rank* r : ranks)
    for (const auto& p : r->pipes)
      if (const int h = harmonicOf(p); p.midiNote >= 0 && p.borrowedFromPipeId == 0 && (h & (h - 1)) == 0) f(p);
}

const SampleRef* sampleOf(const Pipe& p) {
  return p.layers.empty() || p.layers.front().attacks.empty() ? nullptr : &p.layers.front().attacks.front().sample;
}

}  // namespace

double plainPitchHz(const Pipe& p) { return 440.0 * std::exp2((p.midiNote - 69) / 12.0) * harmonicOf(p) / 8.0; }

bool isCeleste(const std::string& name) {
  std::string s;
  for (const char c : name) s += static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
  for (const char* word : {"celeste", "c\xc3\xa9leste", "coelest", "c\xc5\x93leste", "unda maris", "ondamaris", "onda maris", "vox angelica",
                           "schwebung", "piffaro", "bifara", "biffara", "fiffaro", "voce umana", "bebung"})
    if (s.find(word) != std::string::npos) return true;
  return false;
}

std::optional<ScaleCents> scaleOf(const OrganModel& organ, const std::function<double(const Pipe&)>& hzOf) {
  std::array<std::vector<double>, 12> found;
  size_t asked = 0, told = 0;
  eachTelling(organ, [&](const Pipe& p) {
    const double hz = hzOf(p);
    if (!(hz > 0.0)) return;
    ++asked;
    // A file may name another octave than its pipe's. An organ at 392 Hz is
    // 200 cents down.
    const double cents = std::remainder(1200.0 * std::log2(hz / plainPitchHz(p)), 1200.0);
    if (std::abs(cents) > 250.0) return;
    ++told;
    found[static_cast<size_t>(p.midiNote % 12)].push_back(cents);
  });
  if (3 * told < 2 * asked) return std::nullopt;
  ScaleCents out{};
  for (size_t i = 0; i < out.size(); ++i) {
    auto& v = found[i];
    if (v.size() < 3) return std::nullopt;
    const auto middle = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
    std::nth_element(v.begin(), middle, v.end());
    out[i] = *middle;
  }
  return out;
}

std::vector<Id> someOfEachNote(const OrganModel& organ) {
  std::array<std::vector<Id>, 12> all;
  eachTelling(organ, [&](const Pipe& p) {
    const SampleRef* s = sampleOf(p);
    if (s == nullptr || s->encrypted || p.midiNote < 36 || p.midiNote > 84) return;
    auto& of = all[static_cast<size_t>(p.midiNote % 12)];
    if (std::find(of.begin(), of.end(), s->sampleId) == of.end()) of.push_back(s->sampleId);
  });
  // Six of each, from the first rank to the last.
  constexpr size_t kEnough = 6;
  std::vector<Id> out;
  for (const auto& of : all)
    for (size_t i = 0; i < std::min(kEnough, of.size()); ++i) out.push_back(of[of.size() <= kEnough ? i : i * of.size() / kEnough]);
  return out;
}

std::optional<ScaleCents> scaleInFiles(const OrganModel& organ, const std::unordered_map<Id, double>& notes) {
  if (notes.empty()) return std::nullopt;
  return scaleOf(organ, [&notes](const Pipe& p) {
    const SampleRef* s = sampleOf(p);
    const auto it = s != nullptr ? notes.find(s->sampleId) : notes.end();
    // It sounds where the definition moves it from there.
    return it != notes.end() && it->second > 0.0 ? 440.0 * std::exp2((it->second - 69.0) / 12.0 + p.baseTuningDeviationCents / 1200.0) : 0.0;
  });
}

}  // namespace mp
