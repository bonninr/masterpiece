#include "SynthExtension.h"

#include "Knob.h"
#include "SynthView.h"

namespace mp::synth {
namespace {

const StopSpec* stopOf(const PanelSpec& panel, int id) {
  for (const auto& s : panel.stops)
    if (s.id == id) return &s;
  return nullptr;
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
  source_.setReverbSeconds(set_.reverbSeconds);
  source_.setWidth(set_.width);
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
