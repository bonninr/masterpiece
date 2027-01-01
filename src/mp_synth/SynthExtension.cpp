#include "SynthExtension.h"

#include "Knob.h"
#include "OrganEar.h"
#include "Recipes.h"
#include "SynthView.h"

#include "../mp_audio/MasterpieceProcessor.h"
#include "../mp_core/OrganEdits.h"

#include <algorithm>

namespace mp::synth {
namespace {

const StopSpec* stopOf(const PanelSpec& panel, int id) {
  for (const auto& s : panel.stops)
    if (s.id == id) return &s;
  return nullptr;
}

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

void SynthExtension::organOpening(OrganModel& model, const juce::File& own) {
  const std::lock_guard<std::mutex> lock(mutex_);
  file_ = own;
  if (!set_.read(own))
    juce::Logger::writeToLog("load: the synthetic panels of this organ could not be read: " + own.getFullPathName());
  opened_ = set_;
  placed_ = addPanels(set_, model);
  voiced_ = voicedRanks(set_, placed_);
  addFileRanks(model);
  const auto* file = model.edited != nullptr ? &model.edited->edits : nullptr;
  source_.setReverbSeconds(file != nullptr ? file->reverbSeconds.value_or(set_.reverbSeconds) : set_.reverbSeconds);
  source_.setWidth(static_cast<float>(file != nullptr ? file->reverbWidth.value_or(set_.width) : set_.width));
  source_.setRanks(voiced_);
  opening_.fetch_add(1, std::memory_order_acq_rel);
  if (set_.panels.empty()) return;
  size_t stops = 0;
  for (const auto& p : set_.panels)
    if (placed_.count(p.id) != 0) stops += p.stops.size();
  juce::Logger::writeToLog("load: " + juce::String(static_cast<int>(placed_.size())) + " of " +
                           juce::String(static_cast<int>(set_.panels.size())) + " synthetic panel(s), " +
                           juce::String(static_cast<int>(stops)) + " stop(s)");
}

void SynthExtension::addFileRanks(const OrganModel& model) {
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
  source_.setReverbSeconds(reverbSeconds.value_or(set_.reverbSeconds));
  source_.setWidth(static_cast<float>(width.value_or(set_.width)));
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

juce::Image SynthExtension::picture(const std::string& name) {
  for (const bool reed : {false, true})
    for (const bool lit : {false, true})
      if (name == knobPictureName(reed, lit)) return knobPicture(reed, lit, kKnobPx);
  return {};
}

juce::String SynthExtension::title() const { return TRANS("Synthetic stops"); }

PanelSet SynthExtension::panels() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return set_;
}

std::map<int, Placed> SynthExtension::placed() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return placed_;
}

juce::File SynthExtension::file() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return file_;
}

bool SynthExtension::hear(uint32_t opening, const PanelSet& edited) {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (opening != opening_.load(std::memory_order_relaxed)) return false;
  set_ = edited;
  source_.setWidth(set_.width);
  // The stops and ranks of the open organ, each with its voicing of now. Only
  // the ranks that changed are worked out again.
  bool any = false;
  size_t at = 0;
  for (auto& panel : opened_.panels) {
    const auto where = placed_.find(panel.id);
    if (where == placed_.end()) continue;
    bool all = false;
    if (const PanelSpec* now = set_.find(panel.id); now != nullptr) {
      all = panel.levelDb != now->levelDb || panel.style != now->style || panel.reverb != now->reverb || panel.organDb != now->organDb;
      panel.levelDb = now->levelDb;
      panel.style = now->style;
      panel.reverb = now->reverb;
      panel.organDb = now->organDb;
    }
    for (auto& stop : panel.stops) {
      const PanelSpec* now = set_.find(panel.id);
      const StopSpec* like = now != nullptr ? stopOf(*now, stop.id) : nullptr;
      const int from = std::max(where->second.lowest, stop.from);
      if (from > where->second.highest) continue;
      for (size_t r = 0; r < stop.ranks.size(); ++r, ++at) {
        RankSpec& rank = stop.ranks[r];
        bool changed = all;
        if (like != nullptr && r < like->ranks.size() &&
            (rank.type != like->ranks[r].type || !(rank.voicing == like->ranks[r].voicing))) {
          rank.type = like->ranks[r].type;
          rank.voicing = like->ranks[r].voicing;
          changed = true;
        }
        if (!changed || at >= voiced_.size()) continue;
        any = true;
        auto& pipes = voiced_[at].pipes;
        for (size_t i = 0; i < pipes.size(); ++i)
          pipes[i] = voicedPipe(panel, rank, from + static_cast<int>(i));
      }
    }
  }
  if (any) source_.revoice(voiced_);
  return true;
}

void SynthExtension::setReverbSeconds(uint32_t opening, float seconds) {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (opening == opening_.load(std::memory_order_relaxed)) source_.setReverbSeconds(seconds);
}

bool SynthExtension::save(uint32_t opening, const PanelSet& edited) const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return opening == opening_.load(std::memory_order_relaxed) && file_ != juce::File() && edited.write(file_);
}

bool SynthExtension::needsOpening(const PanelSet& edited) const {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (edited.panels.size() != opened_.panels.size()) return true;
  for (size_t p = 0; p < edited.panels.size(); ++p) {
    const PanelSpec &a = edited.panels[p], &b = opened_.panels[p];
    if (a.id != b.id || a.name != b.name || a.division != b.division || a.stops.size() != b.stops.size()) return true;
    for (size_t s = 0; s < a.stops.size(); ++s) {
      const StopSpec &c = a.stops[s], &d = b.stops[s];
      if (c.id != d.id || c.name != d.name || c.from != d.from || c.ranks.size() != d.ranks.size()) return true;
      for (size_t r = 0; r < c.ranks.size(); ++r)
        if (c.ranks[r].feet != d.ranks[r].feet || c.ranks[r].breaks != d.ranks[r].breaks) return true;
    }
  }
  return false;
}

std::unique_ptr<juce::Component> SynthExtension::makeView(MasterpieceProcessor& processor, std::function<void()> reopen) {
  return std::make_unique<SynthView>(*this, processor, std::move(reopen));
}

}  // namespace mp::synth
