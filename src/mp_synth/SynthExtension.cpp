#include "SynthExtension.h"

#include "OrganEar.h"
#include "Recipes.h"

#include "../mp_audio/MasterpieceProcessor.h"
#include "../mp_core/OrganEdits.h"

#include <algorithm>

namespace mp::synth {
namespace {

// The ranks as they are heard, with what the editor has changed since the
// organ was loaded.
Ranks heardOf(const MasterpieceProcessor& processor) {
  Ranks out;
  out.louder = [&processor](Id rank) { return processor.editedGainDb(rank); };
  return out;
}

StopsSound soundFrom(const OrganSound& s) {
  // A church that is not heard has no length.
  return {s.pipes, s.organDb, s.told, s.reverb > 0.0f ? static_cast<double>(s.reverbSeconds) : 0.0};
}

}  // namespace

void SynthExtension::organOpening(const OrganModel& model) {
  const std::lock_guard<std::mutex> lock(mutex_);
  addRanks(model);
  const auto* file = model.edited != nullptr ? &model.edited->edits : nullptr;
  setRoom(file != nullptr ? file->reverbSeconds : std::nullopt, file != nullptr ? file->reverbWidth : std::nullopt);
  source_.setRanks(voiced_);
}

void SynthExtension::setRoom(std::optional<double> reverbSeconds, std::optional<double> width) {
  source_.setReverbSeconds(reverbSeconds.value_or(kReverbSeconds));
  source_.setWidth(static_cast<float>(width.value_or(kWidth)));
}

void SynthExtension::addRanks(const OrganModel& model) {
  voiced_.clear();
  fileRanks_.clear();
  for (const auto& [id, rank] : model.ranks) {
    if (!rank.generated || rank.recipe.empty()) continue;
    const RecipeRank voiced = rankOf(rank.recipe);
    if (!StopTypes::get().known(voiced.rank.type)) {
      juce::Logger::writeToLog("load: " + juce::String::fromUTF8(rank.name.c_str()) + " is silent: no pipes are known as " + juce::String::fromUTF8(voiced.rank.type.c_str()));
      continue;
    }
    FileRank& own = fileRanks_[id];
    own.recipe = rank.recipe;
    Id last = 0;
    for (const auto& pipe : rank.pipes) {
      // One run of numbers after another.
      if (own.pipes.empty() || pipe.pipeId != last + 1) voiced_.push_back({pipe.pipeId, {}});
      last = pipe.pipeId;
      own.pipes.push_back({voiced_.size() - 1, voiced_.back().pipes.size(), pipe.midiNote});
      voiced_.back().pipes.push_back(voicedPipe(voiced, pipe.midiNote));
    }
  }
}

void SynthExtension::hear(const std::vector<std::pair<Id, Recipe>>& ranks) {
  const std::lock_guard<std::mutex> lock(mutex_);
  bool any = false;
  for (const auto& [id, recipe] : ranks) {
    const auto own = fileRanks_.find(id);
    if (own == fileRanks_.end() || own->second.recipe == recipe) continue;
    own->second.recipe = recipe;
    const RecipeRank voiced = rankOf(recipe);
    for (const auto& at : own->second.pipes) voiced_[at.rank].pipes[at.pipe] = voicedPipe(voiced, at.key);
    any = true;
  }
  if (any) source_.revoice(voiced_);
}

void SynthExtension::hearRoom(std::optional<double> reverbSeconds, std::optional<double> width) {
  const std::lock_guard<std::mutex> lock(mutex_);
  setRoom(reverbSeconds, width);
}

std::vector<ReadyPanel> SynthExtension::readyPanels() const { return recipePanels(); }
std::vector<RecipeField> SynthExtension::fields() const { return recipeFields(); }

PipeTone SynthExtension::toneOf(const Recipe& recipe, int key) const {
  const RecipeRank made = rankOf(recipe);
  PipeParams p;
  float db = 0.0f;
  if (key < 0 || key > 127 || !StopTypes::get().pipe(made.rank.type, made.rank.feetAt(key), key, made.style, made.rank.voicing, p, db)) return {};
  return {p.f0, {p.hDb.begin(), p.hDb.begin() + std::clamp(p.harmonics, 0, kMaxHarmonics)}};
}

RecipeGround SynthExtension::groundIn(const MasterpieceProcessor& processor, Id division) const {
  const OrganSound own = listenTo(processor.organModel(), processor.sampleLibrary(), division, heardOf(processor));
  RecipeGround out;
  // Fewer pipes than these say little.
  if (own.pipes >= 3) out.gainDb = std::clamp(std::round(2.0 * static_cast<double>(own.organDb)) / 2.0, -40.0, 40.0);
  if (own.reverb > 0.0f) {
    out.keys["Reverb"] = std::to_string(juce::roundToInt(own.reverb * 100.0f));
    out.reverbSeconds = std::clamp(std::round(10.0 * static_cast<double>(own.reverbSeconds)) / 10.0, 0.5, 12.0);
  }
  if (own.stereo > 0) out.width = std::round(100.0 * static_cast<double>(own.width)) / 100.0;
  return out;
}

StopsSound SynthExtension::soundOf(const MasterpieceProcessor& processor, const std::set<Id>& ranks) const {
  if (ranks.empty()) return {};
  Ranks which = heardOf(processor);
  which.only = ranks;
  return soundFrom(listenTo(processor.organModel(), processor.sampleLibrary(), 0, which));
}

StopsSound SynthExtension::soundBeside(const MasterpieceProcessor& processor, const std::set<Id>& ranks, Id division) const {
  const auto& model = processor.organModel();
  Ranks which = heardOf(processor);
  which.but = ranks;
  const auto recorded = soundFrom(listenTo(model, processor.sampleLibrary(), division, which));
  if (recorded.pipes > 0) return recorded;
  // Synthetic stops alone: how loud they are, their recipes say.
  const std::lock_guard<std::mutex> lock(mutex_);
  for (const Id of : {division, Id{0}}) {
    std::vector<double> levels;
    bool church = false;
    for (const auto& [id, stop] : model.stops) {
      if (of != 0 && stop.divisionId != of) continue;
      for (const auto& e : stop.ranks) {
        const auto rank = fileRanks_.count(e.rankId) != 0 ? model.ranks.find(e.rankId) : model.ranks.end();
        if (rank == model.ranks.end() || rank->second.pipes.empty() || !which.takes(e.rankId)) continue;
        const RecipeRank made = rankOf(rank->second.recipe);
        levels.push_back(rank->second.pipes.front().layers.front().gainDb + static_cast<double>(made.rank.voicing.levelDb) + which.louder(e.rankId));
        church = church || made.reverb > 0.0f;
      }
    }
    if (levels.empty()) continue;
    std::nth_element(levels.begin(), levels.begin() + static_cast<std::ptrdiff_t>(levels.size() / 2), levels.end());
    const int count = 4 * static_cast<int>(levels.size());
    return {count, levels[levels.size() / 2], count, church ? source_.reverbSeconds() : 0.0};
  }
  return {};
}

}  // namespace mp::synth
