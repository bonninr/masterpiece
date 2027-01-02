#include "Mobile.h"
#include "Styles.h"
#include "OrganSettings.h"
#include "LaunchJob.h"
#include "MidiEventDialog.h"
#include "MixerStrip.h"
#include "TextRoom.h"
#include "../mp_core/LoadPlan.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <vector>
#include <unordered_set>

namespace mp::ui {

namespace {

const juce::Colour kBackground{0xff1b1e24};
const juce::Colour kText{0xffe6e9ef};
const juce::Colour kTextDim{0xff7d8594};
constexpr int kRowH = 24;

juce::String megabytes(int64_t bytes) {
  const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
  if (mb >= 1024.0) return juce::String(mb / 1024.0, 1) + " GB";
  return juce::String(juce::roundToInt(mb)) + " MB";
}

}  // namespace

// ------------------------------------------------------------ StopsLoadPanel

StopsLoadPanel::StopsLoadPanel(MasterpieceProcessor& p, std::function<void()> reload)
    : proc_(p), reload_(std::move(reload)) {
  for (auto* b : {&all_, &none_, &drawn_}) addAndMakeVisible(*b);
  all_.onClick = [this] { choose({}); };
  // None and "drawn now" are about the stops a player registers with; the
  // noises and effects keep whatever they are set to, and so do the couplers
  // and the stops with no pipes, whose ticks are greyed.
  const auto chosenHere = [](const Row& r) { return !r.effect && r.toggle->isEnabled(); };
  none_.onClick = [this, chosenHere] {
    std::set<Id> out;
    for (const auto& r : rows_)
      if (chosenHere(r) || !r.toggle->getToggleState()) out.insert(r.stopId);
    choose(std::move(out));
  };
  drawn_.setTooltip(TRANS("Load only the stops drawn on the console at this moment"));
  drawn_.onClick = [this, chosenHere] {
    std::set<Id> out;
    for (const auto& r : rows_)
      if (chosenHere(r) ? !proc_.shownStopOut(r.stopId) : !r.toggle->getToggleState())
        out.insert(r.stopId);
    choose(std::move(out));
  };

  addAndMakeVisible(filter_);
  filter_.setTextToShowWhenEmpty(TRANS("Filter, for example: Rear, tremmed, Pedal"), kTextDim);
  filter_.setTooltip(TRANS("Shows only the perspectives, stops and ranks whose name holds this text"));
  filter_.onTextChange = [this] { applyFilter(); };
  for (auto* b : {&onlyShown_, &loadShown_, &leaveShown_, &monoShown_, &stereoShown_}) addAndMakeVisible(*b);
  monoShown_.onClick = [this] { setShownMono(true); };
  stereoShown_.onClick = [this] { setShownMono(false); };
  monoShown_.setTooltip(TRANS("Hold every rank in the list as it is filtered now in mono"));
  stereoShown_.setTooltip(TRANS("Hold every rank in the list as it is filtered now in stereo, as recorded"));
  onlyShown_.onClick = [this] { setShownRanks(true, true); };
  loadShown_.onClick = [this] { setShownRanks(true); };
  leaveShown_.onClick = [this] { setShownRanks(false); };
  onlyShown_.setTooltip(TRANS("Load the ranks in the list as it is filtered now, and leave out every other rank"));
  loadShown_.setTooltip(TRANS("Load every rank in the list as it is filtered now, as well as the ranks already chosen"));
  leaveShown_.setTooltip(TRANS("Leave out every rank in the list as it is filtered now"));

  addAndMakeVisible(viewport_);
  viewport_.setViewedComponent(&list_, false);
  viewport_.setScrollBarsShown(true, false);

  addAndMakeVisible(total_);
  total_.setColour(juce::Label::textColourId, kText);
  total_.setTooltip(TRANS("Estimated from the sample files, at the settings in Settings > Sample loading. The choices "
                          "here are saved for this organ and take effect when it is loaded again."));
  addAndMakeVisible(reloadNow_);
  reloadNow_.onClick = [this] {
    if (reload_) reload_();
  };

  build();
  startEstimate();
  startTimerHz(2);
}

StopsLoadPanel::~StopsLoadPanel() {
  stopTimer();
  alive_->store(false);
}

void StopsLoadPanel::build() {
  rows_.clear();
  headings_.clear();
  perspectives_.clear();
  perspectivesHeading_.reset();
  ranks_.clear();
  ranksHeading_.reset();
  list_.removeAllChildren();

  // Perspectives first, when the set has them: on a set recorded from three
  // or four places they are what decides whether it fits.
  const auto groups = proc_.perspectives();
  if (!groups.empty()) {
    perspectivesHeading_ = std::make_unique<juce::Label>();
    // A GrandOrgue set's windchest groups stand in for perspectives (#136).
    const bool chests = groupedByWindchest(proc_.organModel());
    perspectivesHeading_->setText(chests ? TRANS("Windchest groups") : TRANS("Perspectives"), juce::dontSendNotification);
    perspectivesHeading_->setFont(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
    perspectivesHeading_->setColour(juce::Label::textColourId, juce::Colours::orange);
    list_.addAndMakeVisible(*perspectivesHeading_);
    for (const auto& [name, ranks] : groups) {
      PerspectiveRow row;
      row.name = name;
      row.ranks.assign(ranks.begin(), ranks.end());
      juce::String label(juce::CharPointer_UTF8(name.c_str()));
      label = label.substring(0, 1).toUpperCase() + label.substring(1) + "  " +
              TRANS("(%1 ranks)").replace("%1", juce::String(static_cast<int>(ranks.size())));
      row.toggle = std::make_unique<juce::ToggleButton>(label);
      row.toggle->setToggleState(proc_.excludedPerspectives().count(name) == 0,
                                 juce::dontSendNotification);
      row.toggle->setTooltip(TRANS("Every rank recorded from this position. Left out, it costs "
                                   "no memory; the stops still play from the other positions."));
      row.toggle->onClick = [this, clicked = row.toggle.get()] {
        // At least one position stays: without any, the organ is silent.
        if (perspectivesOut().size() == perspectives_.size())
          clicked->setToggleState(true, juce::dontSendNotification);
        proc_.setExcludedPerspectives(perspectivesOut());
        refreshFigures();
      };
      row.size = std::make_unique<juce::Label>();
      row.size->setJustificationType(juce::Justification::centredRight);
      row.size->setColour(juce::Label::textColourId, kTextDim);
      row.size->setTooltip(TRANS("The memory these ranks take once loaded, at the settings in Settings > Sample loading. "
                                 "A compressed or 16-bit sample file takes more room in memory than on disk."));
      row.samples = proc_.samplesOfRanks(ranks);
      list_.addAndMakeVisible(*row.toggle);
      list_.addAndMakeVisible(*row.size);
      perspectives_.push_back(std::move(row));
    }
  }

  const auto& excluded = proc_.excludedStops();
  const auto& divisions = proc_.organModel().divisions;
  auto heading = [&](const juce::String& text) {
    Heading h;
    h.beforeRow = static_cast<int>(rows_.size());
    h.label = std::make_unique<juce::Label>();
    h.label->setText(text, juce::dontSendNotification);
    h.label->setFont(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
    h.label->setColour(juce::Label::textColourId, juce::Colours::orange);
    h.label->setTooltip(TRANS("Click to select or clear every stop in this division"));
    h.label->setMouseCursor(juce::MouseCursor::PointingHandCursor);
    h.label->addMouseListener(this, false);
    list_.addAndMakeVisible(*h.label);
    headings_.push_back(std::move(h));
  };
  // The drawstops first, by division; then what the set keeps in stops
  // nobody draws -- key-action noises, coupler and tremulant effects.
  std::vector<MasterpieceProcessor::StopEntry> drawnStops, effects;
  for (const auto& s : proc_.stopList())
    (proc_.stopDrawn(s.stopId) ? drawnStops : effects).push_back(s);
  std::vector<std::pair<const MasterpieceProcessor::StopEntry*, bool>> order;
  for (const auto& s : drawnStops) order.push_back({&s, false});
  for (const auto& s : effects) order.push_back({&s, true});

  Id lastDivision = -1;
  bool inEffects = false;
  for (const auto& [entry, effect] : order) {
    const auto& s = *entry;
    if (effect && !inEffects) {
      heading(TRANS("Effects and noises"));
      inEffects = true;
    } else if (!effect && s.divisionId != lastDivision) {
      const auto it = divisions.find(s.divisionId);
      heading(it != divisions.end() && !it->second.name.empty()
                  ? juce::String(it->second.name)
                  : TRANS("Division %1").replace("%1", juce::String(s.divisionId)));
      lastDivision = s.divisionId;
    }
    Row row;
    row.stopId = s.stopId;
    row.effect = effect;
    row.toggle = std::make_unique<juce::ToggleButton>(juce::String(s.name));
    // A coupler or a tremulant has no samples to leave out.
    row.toggle->setToggleState(s.control || excluded.count(s.stopId) == 0, juce::dontSendNotification);
    row.toggle->setEnabled(s.playable && !s.control);
    if (!s.playable) row.toggle->setTooltip(TRANS("This stop's ranks ship no pipes in this sample set"));
    row.toggle->addMouseListener(this, false);
    row.toggle->addKeyListener(this);
    row.toggle->onClick = [this, clicked = row.toggle.get(), index = static_cast<int>(rows_.size())] {
      // Released over the stop the drag began on: the drag decided.
      if (dragging_) {
        clicked->setToggleState(dragState_, juce::dontSendNotification);
      } else if (juce::ModifierKeys::currentModifiers.isShiftDown() && lastStop_ >= 0) {
        // Shift-click: every stop shown from the one clicked before to this
        // one takes this one's new state.
        const bool state = clicked->getToggleState();
        for (int i = std::min(lastStop_, index); i <= std::max(lastStop_, index); ++i) {
          auto& t = *rows_[static_cast<size_t>(i)].toggle;
          if (t.isEnabled() && t.isVisible()) t.setToggleState(state, juce::dontSendNotification);
        }
      }
      lastStop_ = index;
      applyStopTicks();
    };
    row.size = std::make_unique<juce::Label>();
    row.size->setJustificationType(juce::Justification::centredRight);
    row.size->setColour(juce::Label::textColourId, kTextDim);
    row.size->setTooltip(TRANS("The memory this stop's ranks take once loaded, at the settings on the Loading "
                               "tab. A rank that several stops play counts in each of them, and once in the total."));
    row.samples = proc_.samplesOfStop(s.stopId);
    list_.addAndMakeVisible(*row.toggle);
    list_.addAndMakeVisible(*row.size);
    rows_.push_back(std::move(row));
  }

  // Every rank last, by name, each saying which stops play it.
  const auto& model = proc_.organModel();
  std::unordered_map<Id, juce::StringArray> stopsOfRank;
  std::unordered_map<Id, std::vector<Id>> stopIdsOfRank;
  for (const auto& [stopId, stop] : model.stops)
    for (const Id rankId : stop.everyRank()) {
      stopsOfRank[rankId].addIfNotAlreadyThere(juce::String(stop.name));
      stopIdsOfRank[rankId].push_back(stopId);
    }
  std::vector<std::pair<juce::String, Id>> byName;
  for (const auto& [rankId, rank] : model.ranks)
    byName.push_back({juce::String(juce::CharPointer_UTF8(rank.name.c_str())), rankId});
  std::sort(byName.begin(), byName.end(), [](const auto& a, const auto& b) {
    return a.first.compareNatural(b.first) < 0;
  });
  if (!byName.empty()) {
    ranksHeading_ = std::make_unique<juce::Label>();
    ranksHeading_->setText(TRANS("Ranks"), juce::dontSendNotification);
    ranksHeading_->setFont(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
    ranksHeading_->setColour(juce::Label::textColourId, juce::Colours::orange);
    list_.addAndMakeVisible(*ranksHeading_);
  }
  const auto& ranksOutNow = proc_.excludedRanks();
  const auto& monoNow = proc_.monoRanks();
  for (const auto& [name, rankId] : byName) {
    RankRow row;
    row.rankId = rankId;
    row.own = ranksOutNow.count(rankId) == 0;
    if (const auto it = stopIdsOfRank.find(rankId); it != stopIdsOfRank.end()) row.stops = it->second;
    for (const Id stopId : row.stops)
      if (const auto d = divisions.find(model.stops.at(stopId).divisionId); d != divisions.end())
        row.divisions.addIfNotAlreadyThere(juce::String(d->second.name));
    row.toggle = std::make_unique<juce::ToggleButton>(name.isEmpty() ? TRANS("Rank %1").replace("%1", juce::String(rankId)) : name);
    row.toggle->setToggleState(row.own, juce::dontSendNotification);
    const auto users = stopsOfRank.find(rankId);
    const juce::String playedBy =
        users == stopsOfRank.end()
            ? juce::String(TRANS("Played by no stop: a noise, or wired to a key directly"))
            : TRANS("Played by %1").replace("%1", users->second.joinIntoString(", "));
    row.toggle->setTooltip(playedBy);
    row.toggle->getProperties().set("playedBy", playedBy);
    row.toggle->addMouseListener(this, false);
    row.toggle->onClick = [this, index = static_cast<int>(ranks_.size())] {
      auto& here = ranks_[static_cast<size_t>(index)];
      if (dragging_) {
        // Released over the rank the drag began on: the drag decided.
        here.toggle->setToggleState(dragState_, juce::dontSendNotification);
      } else if (juce::ModifierKeys::currentModifiers.isShiftDown() && lastRank_ >= 0) {
        // Shift-click: every rank shown from the one clicked before to this
        // one takes this one's new state (#565).
        const bool state = here.toggle->getToggleState();
        for (int i = std::min(lastRank_, index); i <= std::max(lastRank_, index); ++i) {
          auto& r = ranks_[static_cast<size_t>(i)];
          // A greyed rank's own choice waits for its stop or its perspective.
          if (!r.toggle->isVisible() || !r.toggle->isEnabled()) continue;
          r.toggle->setToggleState(state, juce::dontSendNotification);
          r.own = state;
        }
      }
      here.own = here.toggle->getToggleState();
      lastRank_ = index;
      proc_.setExcludedRanks(ranksOut());
      refreshFigures();
    };
    row.size = std::make_unique<juce::Label>();
    row.size->setJustificationType(juce::Justification::centredRight);
    row.size->setColour(juce::Label::textColourId, kTextDim);
    row.size->setTooltip(TRANS("The memory this rank takes once loaded, at the settings in Settings > Sample loading. "
                               "A sample file that several pipes play counts once."));
    row.samples = proc_.samplesOfRanks({rankId});
    row.mono = std::make_unique<juce::ToggleButton>(TRANS("Mono"));
    row.mono->setToggleState(monoNow.count(rankId) != 0, juce::dontSendNotification);
    row.mono->setTitle(row.toggle->getButtonText() + ", " + TRANS("Mono"));
    row.mono->setTooltip(TRANS("Holds this rank in mono: about half the memory, and the sound in the middle. A sample "
                               "file that a stereo rank also plays stays stereo."));
    row.mono->onClick = [this] { applyMono(); };
    list_.addAndMakeVisible(*row.toggle);
    list_.addAndMakeVisible(*row.mono);
    list_.addAndMakeVisible(*row.size);
    ranks_.push_back(std::move(row));
  }
  findMonoSamples(monoNow);
  applyFilter();
  refreshFigures();
}

bool StopsLoadPanel::shown(const juce::String& name) const {
  const auto text = filter_.getText().trim();
  return text.isEmpty() || name.containsIgnoreCase(text);
}

void StopsLoadPanel::applyFilter() {
  const bool filtering = filter_.getText().trim().isNotEmpty();
  for (auto& p : perspectives_) {
    const bool on = shown(p.toggle->getButtonText());
    p.toggle->setVisible(on);
    p.size->setVisible(on);
  }
  for (auto& r : rows_) {
    const bool on = shown(r.toggle->getButtonText());
    r.toggle->setVisible(on);
    r.size->setVisible(on);
  }
  bool anyRank = false;
  for (auto& r : ranks_) {
    // By its division too: "Pedal" finds the pedal's ranks whatever they are called.
    const bool on = shown(r.toggle->getButtonText()) ||
                    std::any_of(r.divisions.begin(), r.divisions.end(), [this](const auto& d) { return shown(d); });
    r.toggle->setVisible(on);
    r.mono->setVisible(on);
    r.size->setVisible(on);
    anyRank = anyRank || on;
  }
  // Division headings mean nothing in a filtered list; the Ranks one still does.
  for (auto& h : headings_) h.label->setVisible(!filtering);
  if (perspectivesHeading_ != nullptr) perspectivesHeading_->setVisible(!filtering);
  if (ranksHeading_ != nullptr) ranksHeading_->setVisible(anyRank);
  // Only, unfiltered, would be every rank: the same as Load shown.
  onlyShown_.setEnabled(anyRank && filtering);
  loadShown_.setEnabled(anyRank);
  leaveShown_.setEnabled(anyRank);
  monoShown_.setEnabled(anyRank);
  stereoShown_.setEnabled(anyRank);
  resized();
}

void StopsLoadPanel::setShownRanks(bool load, bool onlyThese) {
  std::set<Id> out = ranksOut();
  for (auto& r : ranks_) {
    const bool shownNow = r.toggle->isVisible();
    if (!shownNow && !onlyThese) continue;
    r.own = shownNow ? load : false;
    if (r.own) out.erase(r.rankId);
    else out.insert(r.rankId);
  }
  proc_.setExcludedRanks(std::move(out));
  refreshFigures();
}

void StopsLoadPanel::setShownMono(bool mono) {
  for (auto& r : ranks_)
    if (r.toggle->isVisible()) r.mono->setToggleState(mono, juce::dontSendNotification);
  applyMono();
}

std::set<Id> StopsLoadPanel::ranksMono() const {
  std::set<Id> mono;
  for (const auto& r : ranks_)
    if (r.mono->getToggleState()) mono.insert(r.rankId);
  return mono;
}

void StopsLoadPanel::findMonoSamples(std::set<Id> ranks) {
  estimatedPedal_ = proc_.monoPedal();
  if (estimatedPedal_) ranks.merge(MasterpieceProcessor::pedalAndNoiseRanks(proc_.organModel()));
  monoSamples_ = SampleLibrary::monoSamplesOf(proc_.organModel(), ranks);
}

void StopsLoadPanel::applyMono() {
  auto ranks = ranksMono();
  findMonoSamples(ranks);
  proc_.setMonoRanks(std::move(ranks));
  refreshFigures();
}

std::set<Id> StopsLoadPanel::ranksOut() const {
  std::set<Id> out;
  for (const auto& r : ranks_)
    if (!r.own) out.insert(r.rankId);
  return out;
}

std::set<std::string> StopsLoadPanel::perspectivesOut() const {
  std::set<std::string> out;
  for (const auto& p : perspectives_)
    if (!p.toggle->getToggleState()) out.insert(p.name);
  return out;
}

void StopsLoadPanel::applyStopTicks() {
  std::set<Id> out;
  for (const auto& r : rows_)
    if (!r.toggle->getToggleState()) out.insert(r.stopId);
  proc_.setExcludedStops(std::move(out));
  refreshFigures();
}

void StopsLoadPanel::mouseDown(const juce::MouseEvent& e) {
  dragging_ = false;
  for (const auto& r : rows_)
    if (e.eventComponent == r.toggle.get()) dragState_ = !r.toggle->getToggleState();
  for (const auto& r : ranks_)
    if (e.eventComponent == r.toggle.get()) dragState_ = !r.toggle->getToggleState();
}

void StopsLoadPanel::mouseDrag(const juce::MouseEvent& e) {
  // A drag stays in the list it began in: stops, or ranks (#565).
  juce::ToggleButton* source = nullptr;
  bool onRanks = false;
  for (auto& r : rows_)
    if (e.eventComponent == r.toggle.get()) source = r.toggle.get();
  for (auto& r : ranks_)
    if (e.eventComponent == r.toggle.get()) {
      source = r.toggle.get();
      onRanks = true;
    }
  // A finger on a list longer than its window scrolls it.
  if (source == nullptr || !source->isEnabled() || fingerScrolls(e)) return;
  // A press that has moved a few pixels is a drag; the row it began on takes
  // the new state with the rest.
  if (!dragging_) {
    if (e.getDistanceFromDragStart() < 4) return;
    dragging_ = true;
    source->setToggleState(dragState_, juce::dontSendNotification);
  }
  const auto at = e.getEventRelativeTo(&list_).getPosition();
  if (onRanks) {
    for (auto& r : ranks_)
      if (r.toggle->isVisible() && r.toggle->isEnabled() &&
          (r.toggle.get() == source || r.toggle->getBounds().contains(at))) {
        r.toggle->setToggleState(dragState_, juce::dontSendNotification);
        r.own = dragState_;
      }
    proc_.setExcludedRanks(ranksOut());
    refreshFigures();
    return;
  }
  for (auto& r : rows_)
    if (r.toggle->isEnabled() && r.toggle->isVisible() && r.toggle->getBounds().contains(at))
      r.toggle->setToggleState(dragState_, juce::dontSendNotification);
  applyStopTicks();
}

bool StopsLoadPanel::keyPressed(const juce::KeyPress& key, juce::Component* origin) {
  int at = -1;
  for (size_t i = 0; i < rows_.size(); ++i)
    if (rows_[i].toggle.get() == origin) at = static_cast<int>(i);
  if (at < 0) return false;
  auto& here = *rows_[static_cast<size_t>(at)].toggle;
  if (key.isKeyCode(juce::KeyPress::spaceKey)) {
    if (here.isEnabled()) here.setToggleState(!here.getToggleState(), juce::dontSendNotification);
    applyStopTicks();
    return true;
  }
  const bool up = key.isKeyCode(juce::KeyPress::upKey);
  if (!up && !key.isKeyCode(juce::KeyPress::downKey)) return false;
  // The next stop shown that can be chosen, that way.
  int next = at;
  do {
    next += up ? -1 : 1;
  } while (next >= 0 && next < static_cast<int>(rows_.size()) &&
           !(rows_[static_cast<size_t>(next)].toggle->isVisible() &&
             rows_[static_cast<size_t>(next)].toggle->isEnabled()));
  if (next < 0 || next >= static_cast<int>(rows_.size())) return true;
  auto& there = *rows_[static_cast<size_t>(next)].toggle;
  if (key.getModifiers().isShiftDown()) {
    there.setToggleState(here.getToggleState(), juce::dontSendNotification);
    applyStopTicks();
  }
  there.grabKeyboardFocus();
  // Kept in view, a row's height of room above and below.
  const auto r = there.getBounds();
  const int top = viewport_.getViewPositionY(), height = viewport_.getViewHeight();
  if (r.getY() - r.getHeight() < top)
    viewport_.setViewPosition(0, std::max(0, r.getY() - r.getHeight()));
  else if (r.getBottom() + r.getHeight() > top + height)
    viewport_.setViewPosition(0, r.getBottom() + r.getHeight() - height);
  return true;
}

void StopsLoadPanel::mouseUp(const juce::MouseEvent& e) {
  if (scroll_->moved(e)) return;
  for (size_t h = 0; h < headings_.size(); ++h) {
    if (e.eventComponent != headings_[h].label.get()) continue;
    const size_t from = static_cast<size_t>(headings_[h].beforeRow);
    const size_t to = h + 1 < headings_.size() ? static_cast<size_t>(headings_[h + 1].beforeRow) : rows_.size();
    // Any stop of the division in: all out. None in: all in.
    bool anyIn = false;
    for (size_t i = from; i < to && i < rows_.size(); ++i)
      if (rows_[i].toggle->isEnabled() && rows_[i].toggle->getToggleState()) anyIn = true;
    for (size_t i = from; i < to && i < rows_.size(); ++i)
      if (rows_[i].toggle->isEnabled()) rows_[i].toggle->setToggleState(!anyIn, juce::dontSendNotification);
    applyStopTicks();
    return;
  }
}

void StopsLoadPanel::choose(std::set<Id> excluded) {
  for (auto& r : rows_)
    r.toggle->setToggleState(excluded.count(r.stopId) == 0, juce::dontSendNotification);
  proc_.setExcludedStops(std::move(excluded));
  refreshFigures();
}

void StopsLoadPanel::timerCallback() {
  if (proc_.sparseEvery() != estimatedSparse_) {
    // The worker still reading for the old choice stops, and its result is dropped.
    alive_->store(false);
    alive_ = std::make_shared<std::atomic<bool>>(true);
    ready_ = false;
    shapes_.clear();
    startEstimate();
  }
  if (proc_.monoPedal() != estimatedPedal_) findMonoSamples(proc_.monoRanks());
  refreshFigures();
}

void StopsLoadPanel::startEstimate() {
  estimatedSparse_ = proc_.sparseEvery();
  // The jobs are taken from the model here, on the message thread; the worker
  // only reads files, so a load starting meanwhile cannot pull the model out
  // from under it.
  auto jobs = std::make_shared<std::vector<SampleLibrary::ShapeJob>>(proc_.sampleShapeJobs());
  auto alive = alive_;
  juce::Component::SafePointer<StopsLoadPanel> safe(this);
  launchJob([jobs, alive, safe] {
    auto shapes = std::make_shared<std::unordered_map<Id, SampleLibrary::SampleShape>>();
    shapes->reserve(jobs->size());
    for (const auto& job : *jobs) {
      if (!alive->load()) return;
      (*shapes)[job.sampleId] = SampleLibrary::readShape(job);
    }
    juce::MessageManager::callAsync([shapes, alive, safe] {
      if (safe == nullptr || !alive->load()) return;
      safe->shapes_ = std::move(*shapes);
      safe->ready_ = true;
      safe->refreshFigures();
    });
  });
}

// What each rank's tick shows: its own choice, unless something above it
// already leaves it out -- its perspective, or every stop that plays it. Then
// it is shown unticked and dimmed, saying why, and its own choice waits.
void StopsLoadPanel::showRankStates() {
  std::unordered_map<Id, std::string> byPerspective;
  for (const auto& p : perspectives_)
    if (!p.toggle->getToggleState())
      for (Id rankId : p.ranks) byPerspective[rankId] = p.name;
  std::unordered_set<Id> stopsOut;
  for (const auto& r : rows_)
    if (!r.toggle->getToggleState()) stopsOut.insert(r.stopId);
  for (auto& r : ranks_) {
    juce::String why;
    if (const auto it = byPerspective.find(r.rankId); it != byPerspective.end())
      why = (groupedByWindchest(proc_.organModel()) ? TRANS("Left out with the %1 windchest group")
                                                    : TRANS("Left out with the %1 perspective"))
                .replace("%1", juce::String(juce::CharPointer_UTF8(it->second.c_str())));
    else if (!r.stops.empty() &&
             std::all_of(r.stops.begin(), r.stops.end(),
                         [&](Id s) { return stopsOut.count(s) != 0; }))
      why = r.stops.size() == 1 ? TRANS("Left out with its stop") : TRANS("Left out with every stop that plays it");
    const bool covered = why.isNotEmpty();
    r.toggle->setEnabled(!covered);
    r.toggle->setToggleState(covered ? false : r.own, juce::dontSendNotification);
    r.toggle->setTooltip(covered ? why : r.toggle->getProperties()["playedBy"].toString());
  }
}

// What a load leaves out can be more than the choice, a stop with every rank
// of its own left out, or less: the choices themselves are held together.
bool StopsLoadPanel::choicePending() const { return proc_.loadChoicePending(); }

void StopsLoadPanel::refreshFigures() {
  showRankStates();
  // Always available while an organ is loaded (#134), and marked when the
  // choice here, or on another tab, differs from what is loaded.
  const bool pending = choicePending() || (alsoPending && alsoPending());
  reloadNow_.setEnabled(!proc_.loadedOrganFile().getFullPathName().isEmpty());
  reloadNow_.setColour(juce::TextButton::buttonColourId,
                       pending ? juce::Colour(0xff8a5a12) : juce::Colour(0xff2a2f38));

  if (!ready_) {
    total_.setText(TRANS("Estimating the memory each stop takes..."), juce::dontSendNotification);
    return;
  }
  auto bytesOf = [this](Id sampleId) -> int64_t {
    const auto it = shapes_.find(sampleId);
    return it == shapes_.end() ? 0 : proc_.residentBytesFor(it->second, monoSamples_.count(sampleId) != 0);
  };
  // The sample the load reads for this one: samples sharing a file are read
  // once, so they count once (#639).
  auto readAs = [this](Id sampleId) -> Id {
    const auto it = shapes_.find(sampleId);
    return it == shapes_.end() || it->second.readAs == 0 ? sampleId : it->second.readAs;
  };
  auto bytesOfAll = [&](const auto& samples) -> int64_t {
    std::unordered_set<Id> read;
    int64_t bytes = 0;
    for (Id id : samples)
      if (const Id first = readAs(id); read.insert(first).second) bytes += bytesOf(first);
    return bytes;
  };
  std::vector<Id> everything;
  everything.reserve(shapes_.size());
  for (const auto& [id, shape] : shapes_) {
    (void)shape;
    everything.push_back(id);
  }
  const int64_t all = bytesOfAll(everything);
  for (const auto& r : rows_) r.size->setText(megabytes(bytesOfAll(r.samples)), juce::dontSendNotification);
  for (const auto& r : ranks_) r.size->setText(megabytes(bytesOfAll(r.samples)), juce::dontSendNotification);
  // The ranks the load reads, worked out as the load works it out
  // (LoadPlan.h), so the figure is what it takes (#574). Everything, less the
  // samples of the ranks it leaves out: a sample a rank it reads shares is
  // read anyway, and so is anything no rank owns.
  std::set<Id> stopsOut;
  for (const auto& r : rows_)
    if (!r.toggle->getToggleState()) stopsOut.insert(r.stopId);
  const std::set<Id> singleRanksOut = ranksOut();
  const LoadPlan plan = planLoad(proc_.organModel(), perspectivesOut(), stopsOut, singleRanksOut);
  int64_t total = all;
  if (!plan.onlyRanks.empty() || plan.readsNothing) {
    std::vector<Id> read, skipped;
    for (const auto& [rankId, rank] : proc_.organModel().ranks) {
      (void)rank;
      (plan.onlyRanks.count(rankId) != 0 ? read : skipped).push_back(rankId);
    }
    // By the file each reads: one a rank that loads shares is read anyway.
    std::unordered_set<Id> readFiles;
    for (Id id : proc_.samplesOfRanks(read)) readFiles.insert(readAs(id));
    for (Id id : proc_.samplesOfRanks(skipped))
      if (const Id first = readAs(id); readFiles.insert(first).second) total -= bytesOf(first);
  }

  // Each perspective: what it costs whole, and, when ranks of it are left
  // out one by one (Load only shown ranks), the part of it that loads.
  for (const auto& p : perspectives_) {
    const int64_t whole = bytesOfAll(p.samples);
    juce::String size = megabytes(whole);
    if (p.toggle->getToggleState() && (!plan.onlyRanks.empty() || plan.readsNothing)) {
      std::vector<Id> loads;
      for (Id rankId : p.ranks)
        if (plan.onlyRanks.count(rankId) != 0) loads.push_back(rankId);
      const int64_t part = loads.size() == p.ranks.size() ? whole : bytesOfAll(proc_.samplesOfRanks(loads));
      if (part != whole) size = TRANS("%1 of %2").replace("%1", megabytes(part)).replace("%2", size);
    }
    p.size->setText(size, juce::dontSendNotification);
  }

  const int64_t limit = proc_.memoryLimitBytes();
  juce::String text = TRANS("About %1 for this choice").replace("%1", megabytes(total));
  if (limit > 0) text << " " << TRANS("(the limit is %1)").replace("%1", megabytes(limit));
  // Every rank left out would leave out the organ: the single ranks load.
  bool ranksNamed = false;
  for (Id rankId : singleRanksOut) ranksNamed = ranksNamed || proc_.organModel().ranks.count(rankId) != 0;
  if (ranksNamed && plan.ranksLeftOut.empty())
    text << ". " << TRANS("The ranks left out would leave nothing to play, so they load");
  total_.setText(text, juce::dontSendNotification);
  total_.setColour(juce::Label::textColourId,
                   limit > 0 && total > limit ? juce::Colour(0xffe06c5c) : kText);
}

void StopsLoadPanel::paint(juce::Graphics& g) { g.fillAll(tone(kBackground)); }

void StopsLoadPanel::resized() {
  auto r = getLocalBounds().reduced(12);
  auto top = r.removeFromTop(28);
  all_.setBounds(top.removeFromLeft(roomFor(all_, 90, 24)).reduced(0, 2));
  top.removeFromLeft(6);
  none_.setBounds(top.removeFromLeft(roomFor(none_, 90, 24)).reduced(0, 2));
  top.removeFromLeft(6);
  drawn_.setBounds(top.removeFromLeft(210).reduced(0, 2));
  stereoShown_.setBounds(top.removeFromRight(170).reduced(0, 2));
  top.removeFromRight(6);
  monoShown_.setBounds(top.removeFromRight(170).reduced(0, 2));
  r.removeFromTop(6);
  auto find = r.removeFromTop(28);
  const int only = roomFor(onlyShown_, 170, 24), load = roomFor(loadShown_, 140, 24), leave = roomFor(leaveShown_, 170, 24);
  // The box to filter with keeps 160 px.
  layAcross(find.removeFromRight(juce::jmin(only + load + leave + 12, find.getWidth() - 166)).reduced(0, 2), 6,
            {{&onlyShown_, only}, {&loadShown_, load}, {&leaveShown_, leave}});
  find.removeFromRight(6);
  filter_.setBounds(find.reduced(0, 2));
  r.removeFromTop(8);

  r.removeFromBottom(6);
  auto footer = r.removeFromBottom(28);
  reloadNow_.setBounds(footer.removeFromRight(180).reduced(0, 2));
  total_.setBounds(footer);
  r.removeFromBottom(6);
  viewport_.setBounds(r);

  const int width = juce::jmax(200, r.getWidth() - viewport_.getScrollBarThickness());
  int y = 0;
  // Hidden rows take no room, so a filtered list closes up.
  auto place = [&](juce::Component& toggle, juce::Component& size) {
    if (!toggle.isVisible()) return;
    toggle.setBounds(8, y, width - 100, kRowH);
    size.setBounds(width - 92, y, 88, kRowH);
    y += kRowH;
  };
  auto head = [&](juce::Label* label) {
    if (label == nullptr || !label->isVisible()) return;
    label->setBounds(0, y, width, kRowH);
    y += kRowH;
  };
  if (perspectivesHeading_ != nullptr) {
    head(perspectivesHeading_.get());
    for (auto& p : perspectives_) place(*p.toggle, *p.size);
    y += 6;
  }
  size_t h = 0;
  for (size_t i = 0; i < rows_.size(); ++i) {
    while (h < headings_.size() && headings_[h].beforeRow == static_cast<int>(i))
      head(headings_[h++].label.get());
    place(*rows_[i].toggle, *rows_[i].size);
  }
  if (!ranks_.empty()) {
    y += 6;
    head(ranksHeading_.get());
    for (auto& r : ranks_) {
      place(*r.toggle, *r.size);
      if (!r.toggle->isVisible()) continue;
      auto name = r.toggle->getBounds();
      r.mono->setBounds(name.removeFromRight(76));
      r.toggle->setBounds(name);
    }
  }
  list_.setSize(width, y);
}

// ------------------------------------------------------------ VoicingEqPanel

juce::String voicingEqPresetName(const VoicingEqPreset& p) {
  if (!p.factory()) return juce::String::fromUTF8(p.name.c_str());
  // Spelt out, so the translation tool finds each.
  switch (p.id) {
    case 1: return TRANS("Flat");
    case 2: return TRANS("Brighter");
    case 3: return TRANS("Chiff");
    case 4: return TRANS("Warm");
    case 5: return TRANS("Less boom");
    case 6: return TRANS("Small speakers");
    case 7: return TRANS("Softer treble");
    case 8: return TRANS("Clarity");
    case 9: return TRANS("Quiet listening");
    case 10: return TRANS("Headphones");
    case 11: return TRANS("Bass reduction");
    default: return juce::String::fromUTF8(p.name.c_str());
  }
}

// The EQ written where this panel's edits go, and heard at once.
void VoicingEqPanel::setEq(const VoicingEqSettings& eq) {
  if (forAll_) {
    proc_.setDefaultVoicingEq(eq);
    ++ownChanges_;
  } else {
    proc_.setVoicingEq(eq);
    proc_.voicingEqEdited();
  }
}

int VoicingEqPanel::presetNow() const {
  const auto& eq = eqNow();
  return eq.on ? proc_.voicingEqPresets().matching(eq) : 0;
}

VoicingEqPanel::VoicingEqPanel(MasterpieceProcessor& p, bool forAll) : proc_(p), forAll_(forAll) {
  addAndMakeVisible(on_);
  on_.setTooltip(TRANS("A correction for the room and the speakers, on the whole organ"));
  on_.onClick = [this] { apply(); };
  addAndMakeVisible(presetLabel_);
  presetLabel_.setText(TRANS("Preset"), juce::dontSendNotification);
  presetLabel_.setColour(juce::Label::textColourId, juce::Colour(0xffb9c2d0));
  addAndMakeVisible(presets_);
  presets_.setTooltip(TRANS("The program's presets, then your own. Choosing one sets the EQ at once "
                            "and turns it on."));
  presets_.onChange = [this] {
    const int id = presets_.getSelectedId();
    if (id >= kCorrectionId) {
      chooseCorrection(id - kCorrectionId);
      return;
    }
    if (id <= 0 || id == presetNow()) return;
    if (forAll_) {
      if (const auto* preset = proc_.voicingEqPresets().find(id)) setEq(preset->eq);
    } else {
      proc_.recallVoicingEqPreset(id);
      proc_.voicingEqEdited();
    }
    showValues();
    repaint(curveArea_);
  };
  addAndMakeVisible(search_);
  search_.setTextToShowWhenEmpty(TRANS("Search headphones"), juce::Colour(0xff7f8896));
  search_.setTooltip(TRANS("Type part of a name, in any order (\"600 senn\"): the preset list then holds "
                           "the headphones it finds, each with the correction that makes it sound neutral. "
                           "Return opens the list."));
  search_.setEnabled(!bundledEqCorrections().empty());
  search_.onTextChange = [this] { fillPresets(); };
  search_.onReturnKey = [this] { presets_.showPopup(); };
  addAndMakeVisible(savePreset_);
  savePreset_.setTooltip(TRANS("Keep the EQ as it is now as a preset of your own, for every organ"));
  savePreset_.onClick = [this] {
    askName(TRANS("Save as preset"), {}, [this](const juce::String& name) {
      proc_.saveVoicingEqPreset(name);
      fillPresets();
    });
  };
  addAndMakeVisible(updatePreset_);
  updatePreset_.setTooltip(TRANS("Store the EQ as it is now in the preset of your own last chosen"));
  updatePreset_.onClick = [this] {
    proc_.updateVoicingEqPreset(proc_.lastVoicingEqPreset());
    fillPresets();
  };
  addAndMakeVisible(duplicatePreset_);
  duplicatePreset_.setTooltip(TRANS("A copy of the preset last chosen, as one of your own"));
  duplicatePreset_.onClick = [this] {
    proc_.duplicateVoicingEqPreset(proc_.lastVoicingEqPreset());
    fillPresets();
  };
  addAndMakeVisible(renamePreset_);
  renamePreset_.onClick = [this] {
    const auto* p = proc_.voicingEqPresets().find(proc_.lastVoicingEqPreset());
    if (p == nullptr || p->factory()) return;
    const int id = p->id;
    askName(TRANS("Rename preset"), voicingEqPresetName(*p), [this, id](const juce::String& name) {
      proc_.renameVoicingEqPreset(id, name);
      fillPresets();
    });
  };
  addAndMakeVisible(deletePreset_);
  deletePreset_.onClick = [this] {
    const auto* p = proc_.voicingEqPresets().find(proc_.lastVoicingEqPreset());
    if (p == nullptr || p->factory()) return;
    const int id = p->id;
    juce::Component::SafePointer<VoicingEqPanel> self(this);
    juce::AlertWindow::showOkCancelBox(
        juce::MessageBoxIconType::QuestionIcon, TRANS("Delete preset"),
        TRANS("Delete the preset %1? Its MIDI mapping goes with it.").replace("%1", voicingEqPresetName(*p)),
        TRANS("Delete"), TRANS("Cancel"), this,
        juce::ModalCallbackFunction::create([self, id](int result) {
          if (result != 1 || self == nullptr) return;
          self->proc_.deleteVoicingEqPreset(id);
          self->fillPresets();
        }));
  };
  addAndMakeVisible(midiPreset_);
  midiPreset_.setTooltip(TRANS("Map a MIDI button to this preset, or to the next and the previous one"));
  midiPreset_.onClick = [this] { presetMidiMenu(); };
  addAndMakeVisible(reset_);
  reset_.setTooltip(forAll_ ? TRANS("Off, and every band back to 0 dB")
                            : TRANS("Back to the EQ for all organs, and forget the one saved for this organ"));
  reset_.onClick = [this] {
    if (forAll_) setEq({});
    else proc_.resetVoicingEqToDefault();
    showValues();
    repaint(curveArea_);
  };
  auto style = [this](juce::Slider& sl, juce::Label* name, const juce::String& text) {
    sl.setSliderStyle(juce::Slider::LinearVertical);
    sl.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 52, 18);
    sl.setRange(-VoicingEqSettings::kMaxDb, VoicingEqSettings::kMaxDb, 0.5);
    sl.setDoubleClickReturnValue(true, 0.0);
    sl.setTextValueSuffix(" dB");
    // A graphic EQ's faders: a tick every quarter of the range, 0 dB long.
    const double m = VoicingEqSettings::kMaxDb;
    styleFader(sl, {-m, -m * 0.75, -m * 0.5, -m * 0.25, 0.0, m * 0.25, m * 0.5, m * 0.75, m}, 0.0,
               &sl == &gain_ ? fader::kMaster : fader::kChannel);
    // A fader moved is heard: it turns the EQ on (#1069).
    sl.onValueChange = [this] {
      on_.setToggleState(true, juce::dontSendNotification);
      apply();
    };
    addAndMakeVisible(sl);
    if (name == nullptr) return;
    name->setText(text, juce::dontSendNotification);
    name->setJustificationType(juce::Justification::centred);
    name->setColour(juce::Label::textColourId, juce::Colour(0xffb9c2d0));
    addAndMakeVisible(*name);
  };
  // A small knob: a frequency or a width, double-click for the value it came
  // with, the value in the box below it.
  auto knob = [this](juce::Slider& k, double lo, double hi, double mid, double home, const juce::String& tip) {
    k.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    k.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 52, 16);
    k.setLookAndFeel(&FaderLook::shared());
    k.setColour(juce::Slider::thumbColourId, fader::kGroup);
    k.setRange(lo, hi, 0.0);
    k.setSkewFactorFromMidPoint(mid);
    k.setDoubleClickReturnValue(true, home);
    k.setTooltip(tip);
    k.onValueChange = [this] {
      on_.setToggleState(true, juce::dontSendNotification);
      apply();
    };
    addAndMakeVisible(k);
  };
  // A band moved is heard: it turns the EQ on (#1069).
  strip_.onEdit = [this] {
    on_.setToggleState(true, juce::dontSendNotification);
    apply();
  };
  addAndMakeVisible(strip_);
  style(gain_, &gainName_, TRANS("Gain"));
  for (auto* l : {&attackName_, &attackOver_}) {
    l->setColour(juce::Label::textColourId, juce::Colour(0xffb9c2d0));
    addAndMakeVisible(*l);
  }
  attackName_.setText(TRANS("Attack"), juce::dontSendNotification);
  attackOver_.setText(TRANS("over"), juce::dontSendNotification);
  attack_.setRange(-12.0, 12.0, 0.5);
  attack_.setTextValueSuffix(" dB");
  attack_.setDoubleClickReturnValue(true, 0.0);
  styleFader(attack_, {-12.0, -6.0, 0.0, 6.0, 12.0}, 0.0);
  attack_.setTooltip(TRANS("Each pipe begins this much louder, or softer, and comes to its own level: "
                           "more or less chiff. 0 dB is off. Heard from the next note; saved with the organ."));
  attackMs_.setRange(5.0, 300.0, 1.0);
  attackMs_.setTextValueSuffix(" ms");
  attackMs_.setSkewFactorFromMidPoint(60.0);
  styleFader(attackMs_, {5.0, 30.0, 60.0, 150.0, 300.0}, fader::kNoUnity);
  attackMs_.setTooltip(TRANS("How long the attack's emphasis lasts"));
  for (auto* sl : {&attack_, &attackMs_}) {
    sl->onValueChange = [this] {
      proc_.setAttack(static_cast<float>(attack_.getValue()), juce::roundToInt(attackMs_.getValue()));
    };
    addAndMakeVisible(*sl);
  }
  // The presets are kept, and the attack set, with an organ playing.
  if (forAll_)
    for (juce::Component* c : std::initializer_list<juce::Component*>{&savePreset_, &updatePreset_, &duplicatePreset_,
                                                                      &renamePreset_, &deletePreset_, &midiPreset_,
                                                                      &attackName_, &attack_, &attackOver_, &attackMs_})
      c->setVisible(false);
  showValues();
  // A preset recalled from MIDI while the panel is open, and the spectrum.
  startTimerHz(20);
}

VoicingEqPanel::~VoicingEqPanel() {
  if (tapOpen_) proc_.spectrum().close();
}

void VoicingEqPanel::followSpectrum() {
  const bool want = isShowing();
  if (want != tapOpen_) {
    tapOpen_ = want;
    if (want) proc_.spectrum().open();
    else proc_.spectrum().close();
    spectrum_.clear();
    repaint(curveArea_);
  }
  if (!tapOpen_) return;
  const auto now = proc_.spectrum().spectrumDb();
  if (spectrum_.size() != now.size()) spectrum_.assign(now.size(), -120.0f);
  // Up at once, down 1.5 dB a frame: 30 dB a second at 20 frames.
  for (size_t k = 0; k < now.size(); ++k) spectrum_[k] = std::max(now[k], spectrum_[k] - 1.5f);
  repaint(curveArea_);
}

void VoicingEqPanel::showValues() {
  const auto& eq = eqNow();
  on_.setToggleState(eq.on, juce::dontSendNotification);
  strip_.show(eq);
  gain_.setValue(eq.gainDb, juce::dontSendNotification);
  attack_.setValue(proc_.attackDb(), juce::dontSendNotification);
  attackMs_.setValue(proc_.attackMs(), juce::dontSendNotification);
  fillPresets();
  seenChanges_ = changesNow();
}

VoicingEqSettings VoicingEqPanel::shown() const {
  VoicingEqSettings eq;
  eq.on = on_.getToggleState();
  strip_.read(eq);
  eq.gainDb = gain_.getValue();
  return eq;
}

void VoicingEqPanel::apply() {
  setEq(shown());
  seenChanges_ = changesNow();
  fillPresets();
  repaint(curveArea_);
}

// "Headphones · Sennheiser · HD 600".
juce::String VoicingEqPanel::correctionName(int index) const {
  const auto& all = bundledEqCorrections().entries();
  if (index < 0 || static_cast<size_t>(index) >= all.size()) return {};
  const auto& c = all[static_cast<size_t>(index)];
  const juce::String dot = juce::String::fromUTF8(" \xc2\xb7 ");
  return (c.kind == EqCorrection::Speakers ? TRANS("Speakers") : TRANS("Headphones")) + dot +
         juce::String::fromUTF8(c.brand.c_str()) + dot + juce::String::fromUTF8(c.model.c_str());
}

// A correction from the search: its filters as the EQ's bands and its preamp
// as the gain, on at once, to adjust from there.
void VoicingEqPanel::chooseCorrection(int index) {
  const auto& all = bundledEqCorrections().entries();
  if (index < 0 || static_cast<size_t>(index) >= all.size()) return;
  setEq(all[static_cast<size_t>(index)].eq());
  juce::Logger::writeToLog("voicing EQ: headphone correction " + correctionName(index));
  correction_ = index;
  correctionChanges_ = changesNow();
  showValues();
  repaint(curveArea_);
}

// The list, with the preset the EQ is now chosen; "Edited" when the sliders
// have moved away from every preset. Update, Rename and Delete act on the
// player's preset last chosen.
void VoicingEqPanel::fillPresets() {
  const auto& bank = proc_.voicingEqPresets();
  presets_.clear(juce::dontSendNotification);
  presets_.addSectionHeading(TRANS("Presets"));
  for (const auto& p : VoicingEqPresets::factory()) presets_.addItem(voicingEqPresetName(p), p.id);
  if (!bank.own().empty()) {
    presets_.addSeparator();
    presets_.addSectionHeading(TRANS("Your presets"));
    for (const auto& p : bank.own()) presets_.addItem(voicingEqPresetName(p), p.id);
  }
  // The headphones the search finds, after the presets.
  const auto& corrections = bundledEqCorrections();
  const auto query = search_.getText().trim();
  // A line that only tells: greyed out, one id for all of them.
  const auto addNote = [this](const juce::String& text) {
    presets_.addItem(text, kCorrectionNote);
    presets_.setItemEnabled(kCorrectionNote, false);
  };
  if (!corrections.empty() && query.isNotEmpty()) {
    size_t total = 0;
    const auto found = corrections.search(query.toStdString(), kShownCorrections, &total,
                                          TRANS("Headphones").toStdString(), TRANS("Speakers").toStdString());
    presets_.addSeparator();
    presets_.addSectionHeading(TRANS("Headphone corrections"));
    for (const int i : found) presets_.addItem(correctionName(i), kCorrectionId + i);
    if (found.empty())
      addNote(TRANS("No headphones match %1").replace("%1", query));
    else if (total > found.size())
      addNote(TRANS("%1 more: type more of the name").replace("%1", juce::String(total - found.size())));
  }
  const int now = presetNow();
  if (now != 0)
    presets_.setSelectedId(now, juce::dontSendNotification);
  else if (correction_ >= 0 && changesNow() == correctionChanges_)
    presets_.setText(correctionName(correction_), juce::dontSendNotification);
  else
    presets_.setText(eqNow().on ? TRANS("Edited") : TRANS("Off"), juce::dontSendNotification);

  const auto* last = bank.find(proc_.lastVoicingEqPreset());
  const bool own = last != nullptr && !last->factory();
  updatePreset_.setEnabled(own && now != last->id);
  renamePreset_.setEnabled(own);
  deletePreset_.setEnabled(own);
  duplicatePreset_.setEnabled(last != nullptr);
  updatePreset_.setTooltip(own ? TRANS("Store the EQ as it is now in %1").replace("%1", voicingEqPresetName(*last))
                               : TRANS("Store the EQ as it is now in the preset of your own last chosen"));
}

void VoicingEqPanel::timerCallback() {
  followSpectrum();
  if (changesNow() == seenChanges_) return;
  showValues();
  repaint(curveArea_);
}

void VoicingEqPanel::askName(const juce::String& title, const juce::String& initial,
                             std::function<void(const juce::String&)> then) {
  auto* w = new juce::AlertWindow(title, TRANS("A name for the preset"), juce::MessageBoxIconType::NoIcon, this);
  w->addTextEditor("name", initial);
  w->addButton(TRANS("OK"), 1, juce::KeyPress(juce::KeyPress::returnKey));
  w->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
  juce::Component::SafePointer<VoicingEqPanel> self(this);
  w->enterModalState(true, juce::ModalCallbackFunction::create([self, w, then](int result) {
                       const juce::String name = w->getTextEditorContents("name").trim();
                       if (result == 1 && self != nullptr) then(name);
                     }),
                     true);
}

// Learn a MIDI button for the preset chosen, or for the next and the previous
// one; the mapping is the console's, the same on every organ.
void VoicingEqPanel::presetMidiMenu() {
  const auto& map = std::as_const(proc_).midiMap();
  if (map.learning()) {
    proc_.cancelLearn();
    return;
  }
  const int id = proc_.currentVoicingEqPreset() != 0 ? proc_.currentVoicingEqPreset() : proc_.lastVoicingEqPreset();
  const auto* preset = proc_.voicingEqPresets().find(id);
  struct Target {
    MidiTargetKind kind;
    Id id;
    juce::String name;
  };
  std::vector<Target> targets;
  if (preset != nullptr)
    targets.push_back({MidiTargetKind::VoicingEqPreset, static_cast<Id>(preset->id),
                       TRANS("Voicing EQ: %1").replace("%1", voicingEqPresetName(*preset))});
  targets.push_back({MidiTargetKind::VoicingEqPresetNext, 0, TRANS("Voicing EQ: next preset")});
  targets.push_back({MidiTargetKind::VoicingEqPresetPrev, 0, TRANS("Voicing EQ: previous preset")});

  juce::PopupMenu menu;
  int item = 1;
  for (const auto& t : targets) {
    juce::PopupMenu sub;
    const bool mapped = MidiEventDialog::addMappings(sub, map, t.kind, t.id);
    sub.addItem(item, TRANS("Learn"));
    sub.addItem(item + 1, TRANS("MIDI window..."));
    sub.addItem(item + 2, TRANS("Clear mapping"), mapped);
    menu.addSubMenu(t.name, sub);
    item += 10;
  }
  juce::Component::SafePointer<VoicingEqPanel> self(this);
  showMenu(menu, juce::PopupMenu::Options().withTargetComponent(&midiPreset_),
                     [self, targets](int choice) {
                       if (self == nullptr || choice <= 0) return;
                       const auto& t = targets[static_cast<size_t>((choice - 1) / 10)];
                       switch ((choice - 1) % 10) {
                         case 0:
                           self->proc_.beginLearnAs(t.kind, t.id, MidiTrigger::Momentary);
                           break;
                         case 1:
                           MidiEventDialog::show(self->proc_, t.kind, t.id, t.name);
                           break;
                         case 2:
                           self->proc_.clearObjectMapping(t.kind, t.id);
                           break;
                         default:
                           break;
                       }
                     });
}

void VoicingEqPanel::resized() {
  auto r = getLocalBounds().reduced(12);
  auto top = r.removeFromTop(28);
  on_.setBounds(top.removeFromLeft(roomFor(on_, 70, 28)));
  reset_.setBounds(top.removeFromRight(roomFor(reset_, 66, 28) + 4).reduced(2, 0));
  r.removeFromTop(4);
  auto row = r.removeFromTop(28);
  if (!forAll_) {
    const std::pair<juce::TextButton*, int> buttons[] = {{&midiPreset_, 66},      {&deletePreset_, 66}, {&renamePreset_, 86},
                                                         {&duplicatePreset_, 86}, {&updatePreset_, 76}, {&savePreset_, 126}};
    int wanted = 0;
    for (const auto& [b, least] : buttons) wanted += roomFor(*b, least, 28) + 4;
    // Longer words than the list leaves room for: the buttons on a row of their own.
    auto& at = wanted > row.getWidth() - 340 ? top : row;
    if (&at == &top) {
      top = r.removeFromTop(4 + 28);
      top.removeFromTop(4);
    }
    const double share = juce::jmin(1.0, static_cast<double>(at.getWidth()) / wanted);
    for (const auto& [b, least] : buttons)
      b->setBounds(at.removeFromRight(static_cast<int>((roomFor(*b, least, 28) + 4) * share)).reduced(2, 0));
  }
  presetLabel_.setBounds(row.removeFromLeft(roomFor(presetLabel_, 60)));
  search_.setBounds(row.removeFromLeft(juce::jmin(180, row.getWidth() / 2)).reduced(2, 0));
  presets_.setBounds(row.reduced(2, 0));
  curveArea_ = r.removeFromTop(130).reduced(0, 4);
  r.removeFromTop(6);
  if (!forAll_) {
    auto attackRow = r.removeFromBottom(28);
    r.removeFromBottom(6);
    attackName_.setBounds(attackRow.removeFromLeft(roomFor(attackName_, 60)));
    attack_.setBounds(attackRow.removeFromLeft(attackRow.getWidth() / 2).reduced(2, 2));
    attackOver_.setBounds(attackRow.removeFromLeft(roomFor(attackOver_, 44)));
    attackMs_.setBounds(attackRow.reduced(2, 2));
  }
  // The bands' columns, then the gain's.
  auto gainCol = r.removeFromRight(juce::jmax(48, r.getWidth() / (VoicingEqSettings::kBands + 1)));
  gainName_.setBounds(gainCol.removeFromTop(EqBandStrip::kHeadHeight).removeFromBottom(20));
  gain_.setBounds(gainCol.reduced(2, 0));
  strip_.setBounds(r);
}

void VoicingEqPanel::paint(juce::Graphics& g) {
  g.fillAll(windowBackground());
  // 20 Hz to 20 kHz on a log scale, -96 dBFS at the bottom, 0 dBFS at the top.
  // In blue the organ's spectrum before the EQ, each column the loudest bin
  // under it; the light line the same spectrum after the EQ, the band's lift
  // in green and its cut in orange between the two; where the spectrum is
  // under -90 dBFS, from -90. With nothing sounding, the same around a flat
  // line through the middle, on a scale of +-18 dB to the box.
  const auto a = curveArea_.toFloat();
  g.setColour(tone(juce::Colour(0xff1f232b)));
  g.fillRoundedRectangle(a, 4.0f);
  const int columns = juce::jmax(2, juce::roundToInt(a.getWidth()));
  std::vector<float> before(static_cast<size_t>(columns), -120.0f);
  bool sounding = false;
  if (!spectrum_.empty() && proc_.getSampleRate() > 0.0) {
    const double binHz = proc_.getSampleRate() / mp::SpectrumTap::kFft;
    for (int c = 0; c < columns; ++c) {
      const double lo = 20.0 * std::pow(1000.0, static_cast<double>(c) / columns);
      const double hi = 20.0 * std::pow(1000.0, static_cast<double>(c + 1) / columns);
      size_t k0 = static_cast<size_t>(lo / binHz + 0.5);
      size_t k1 = juce::jmax(k0, static_cast<size_t>(hi / binHz + 0.5));
      float level = -120.0f;
      for (size_t k = k0; k <= k1 && k < spectrum_.size(); ++k) level = juce::jmax(level, spectrum_[k]);
      before[static_cast<size_t>(c)] = level;
      sounding = sounding || level > -90.0f;
    }
  }
  const auto xOf = [&](int c) { return a.getX() + a.getWidth() * static_cast<float>(c) / (columns - 1); };
  // Sounding, dBFS from -96 to 0; silent, dB from -18 to +18 about 0.
  const float lo = sounding ? -96.0f : -18.0f, span = sounding ? 96.0f : 36.0f;
  const auto yOf = [&](float db) { return a.getBottom() - juce::jlimit(0.0f, 1.0f, (db - lo) / span) * a.getHeight(); };
  if (sounding) {
    juce::Path area;
    area.startNewSubPath(a.getX(), a.getBottom());
    for (int c = 0; c < columns; ++c) area.lineTo(xOf(c), yOf(before[static_cast<size_t>(c)]));
    area.lineTo(a.getRight(), a.getBottom());
    area.closeSubPath();
    g.setColour(tone(juce::Colour(0x5550a0e0)));
    g.fillPath(area);
    for (auto& b : before) b = juce::jmax(b, -90.0f);
  } else {
    std::fill(before.begin(), before.end(), 0.0f);
    g.setColour(tone(juce::Colour(0xff3a4150)));
    g.drawHorizontalLine(juce::roundToInt(yOf(0.0f)), a.getX(), a.getRight());
  }
  // The EQ's lift or cut in each column, and the spectrum it makes.
  VoicingEqSettings eq = shown();
  eq.on = true;
  const bool on = on_.getToggleState();
  const juce::Colour lift = on ? juce::Colour(0xa05cc46a) : juce::Colour(0x606a7180);
  const juce::Colour cut = on ? juce::Colour(0xa0e0a050) : juce::Colour(0x606a7180);
  juce::Path after;
  for (int c = 0; c < columns; ++c) {
    const double hz = 20.0 * std::pow(1000.0, (static_cast<double>(c) + 0.5) / columns);
    const float delta = static_cast<float>(VoicingEq::responseDb(eq, hz));
    const float from = before[static_cast<size_t>(c)];
    const float yFrom = yOf(from), yTo = yOf(from + delta);
    if (std::abs(yTo - yFrom) >= 0.5f) {
      g.setColour(tone(delta > 0.0f ? lift : cut));
      g.fillRect(juce::Rectangle<float>(xOf(c), juce::jmin(yFrom, yTo), a.getWidth() / (columns - 1) + 0.5f,
                                        std::abs(yTo - yFrom)));
    }
    if (c == 0) after.startNewSubPath(xOf(c), yTo);
    else after.lineTo(xOf(c), yTo);
  }
  g.setColour(tone(on ? juce::Colour(0xffe8eaee) : juce::Colour(0xff8a91a0)));
  g.strokePath(after, juce::PathStrokeType(1.5f));
}

std::unique_ptr<juce::Component> makeEqForAllOrgans(MasterpieceProcessor& p) {
  return std::make_unique<VoicingEqPanel>(p, true);
}

// -------------------------------------------------------------- RealismPanel

RealismPanel::RealismPanel(MasterpieceProcessor& p) : proc_(p), tuning_(p) {
  addAndMakeVisible(tuning_);
  addChildComponent(goTremulantPitch_);
  goTremulantPitch_.setToggleState(proc_.grandOrgueTremulantPitch(), juce::dontSendNotification);
  goTremulantPitch_.setTooltip(TRANS("Adds a pitch swing to this organ's tremulants, in step with the level "
                                     "swing its definition sets"));
  goTremulantPitch_.onClick = [this] { proc_.setGrandOrgueTremulantPitch(goTremulantPitch_.getToggleState()); };
  addChildComponent(goSwellFilter_);
  goSwellFilter_.setToggleState(proc_.grandOrgueSwellFilter(), juce::dontSendNotification);
  goSwellFilter_.setTooltip(TRANS("Darkens the tone of this organ's swell boxes as they close, on top of the "
                                  "level change its definition sets"));
  goSwellFilter_.onClick = [this] { proc_.setGrandOrgueSwellFilter(goSwellFilter_.getToggleState()); };
  timerCallback();
  startTimerHz(2);
}

RealismPanel::~RealismPanel() { stopTimer(); }

void RealismPanel::timerCallback() {
  if (goSwellFilter_.isVisible() == proc_.grandOrgueSet()) return;
  for (auto* b : {&goTremulantPitch_, &goSwellFilter_}) b->setVisible(proc_.grandOrgueSet());
  if (auto* host = findParentComponentOfClass<ScrollHost>()) host->fit();
}

void RealismPanel::paint(juce::Graphics& g) { g.fillAll(tone(kBackground)); }

void RealismPanel::resized() {
  auto r = getLocalBounds();
  // As wide as the top bar's panel at most: a slider across a whole window is
  // no easier to set.
  tuning_.setBounds(r.removeFromTop(kTuningHeight).withWidth(juce::jmin(r.getWidth(), 760)));
  r = r.reduced(12, 0);
  goTremulantPitch_.setBounds(r.removeFromTop(28));
  goSwellFilter_.setBounds(r.removeFromTop(28));
}

// -------------------------------------------------------- OrganSettingsWindow

std::vector<std::pair<juce::String, juce::StringArray>> OrganSettingsWindow::sections(bool standalone) {
  juce::StringArray midi;
  if (standalone) midi.add(TRANS("Keyboards"));
  midi.addArray({TRANS("Expression pedals"), TRANS("Stops and controls")});
  return {{TRANS("Loading"), {TRANS("Load"), TRANS("Sample loading"), TRANS("Stops, ranks and perspectives")}},
          {TRANS("Audio"),
           {TRANS("Levels"), TRANS("Rank routing"), TRANS("Organ EQ"), TRANS("Division EQ"), TRANS("Voicing")}},
          {TRANS("MIDI"), midi},
          {TRANS("Realism"), {}},
          {TRANS("Reverb"), {}}};
}

OrganSettingsWindow::OrganSettingsWindow(MasterpieceProcessor& p, std::function<void()> reload,
                                         juce::AudioDeviceManager* devices)
    : proc_(p),
      reload_(std::move(reload)),
      engine_(p, EnginePanel::Part::Organ),
      loading_(p),
      stops_(p, [this] { reloadOnClose(); }),
      levels_(p, MixerPanel::Part::Organ),
      routing_([&p] { return makeRankRoutingPanel(p); }, [&p] { return organSignature(p) + outputsSignature(p); }, 340),
      eq_(p),
      divisionEq_([&p] { return makeDivisionEqPanel(p); }, [&p] { return organSignature(p); }),
      voicing_(p),
      pedals_(p, MidiListPanel::Of::OrganPedals),
      controls_(p, MidiListPanel::Of::OrganControls),
      realism_(p),
      reverb_(p),
      tabs_(kBackground) {
  addAndMakeVisible(tabs_);
  tabs_.setNamesLook(&tabNamesLook_);
  // Every page is this organ's, says so, and has its one Save (D#1214).
  const auto saved = [this](juce::Component& content, std::function<bool()> save = {}) -> juce::Component& {
    scoped_.push_back(std::make_unique<ScopedTab>(content, SettingScope::ThisOrgan));
    if (!save) save = [this] { return proc_.saveOrganSettings(); };
    scoped_.back()->addAction(TRANS("Save"), TRANS("Keeps these settings now, for this organ"), std::move(save));
    return *scoped_.back();
  };
  engine_.onReload = [this] { reloadOnClose(); };
  engine_.onSampleLoading = [this] { showTab(TRANS("Sample loading")); };
  loading_.panel().onReload = [this] { reloadOnClose(); };
  engine_.alsoPending = [this] { return stops_.choicePending(); };
  loading_.panel().alsoPending = [this] { return stops_.choicePending(); };
  // What changes on Sample loading counts here too.
  stops_.alsoPending = [this] { return engine_.changesPending(); };
  const auto loading = TRANS("Loading"), audio = TRANS("Audio"), midi = TRANS("MIDI");
  tabs_.addPage(loading, TRANS("Load"), saved(engineTab_));
  // Has the Save buttons of its own: for every organ, or for this one.
  tabs_.addPage(loading, TRANS("Sample loading"), loading_);
  // Named for all three, so a first-time player finds the ranks here (#565).
  tabs_.addPage(loading, TRANS("Stops, ranks and perspectives"), saved(stops_));
  tabs_.addPage(audio, TRANS("Levels"), saved(levels_));
  tabs_.addPage(audio, TRANS("Rank routing"), saved(routing_));
  tabs_.addPage(audio, TRANS("Organ EQ"), saved(eqScroll_, [this] { return proc_.saveVoicingEqForOrgan(); }));
  tabs_.addPage(audio, TRANS("Division EQ"), saved(divisionEq_));
  tabs_.addPage(audio, TRANS("Voicing"), saved(voicingScroll_));
  if (devices != nullptr) {
    midi_ = std::make_unique<MidiPanel>(p, *devices, MidiPanel::Part::Organ);
    midiScroll_ = std::make_unique<ScrollHost>(*midi_, 0, [this] { return midi_->contentHeight(); });
    tabs_.addPage(midi, TRANS("Keyboards"), saved(*midiScroll_));
  }
  tabs_.addPage(midi, TRANS("Expression pedals"), saved(pedals_));
  tabs_.addPage(midi, TRANS("Stops and controls"), saved(controls_));
  tabs_.addPage(TRANS("Realism"), saved(realismScroll_));
  tabs_.addPage(TRANS("Reverb"), saved(reverb_));
  const juce::String page = "guide/organ-settings.html#";
  help_ = std::make_unique<TabHelpButton>(
      tabs_,
      std::map<juce::String, juce::String>{
          {TRANS("Load"), page + "loading"},
          {TRANS("Sample loading"), "guide/general-settings.html#sample-loading"},
          {TRANS("Stops, ranks and perspectives"), page + "stops-ranks-and-perspectives"},
          {TRANS("Levels"), page + "levels"},
          {TRANS("Rank routing"), page + "rank-routing"},
          {TRANS("Organ EQ"), page + "equalizer"},
          {TRANS("Division EQ"), page + "division-eq"},
          {TRANS("Voicing"), page + "voicing"},
          {TRANS("Keyboards"), page + "keyboards"},
          {TRANS("Expression pedals"), page + "expression-pedals"},
          {TRANS("Stops and controls"), page + "stops-and-controls"},
          {TRANS("Realism"), page + "realism"},
          {TRANS("Reverb"), "guide/audio.html#the-room"}},
      "guide/organ-settings.html");
  addAndMakeVisible(*help_);
  // Wide enough for a rank's strip row and the voicing desk. The tabs scroll,
  // so the height stays what a 720-pixel screen holds whole.
  setSize(900, 600);
}

void OrganSettingsWindow::showTab(const juce::String& name) { tabs_.showTab(name); }

OrganSettingsWindow::~OrganSettingsWindow() {
  // Posted, not called: the window is still being torn down here.
  if (onClosed) {
    juce::MessageManager::callAsync(std::move(onClosed));
  } else if (reloadOnClose_ && reload_) {
    juce::MessageManager::callAsync(std::move(reload_));
  } else if (engine_.cacheRebuildPending() && reload_ && !closingForLoad()) {
    // A change that rebuilds the cache, and the window closed without loading
    // the organ again: asked now, once, for everything changed. Not accepted,
    // the window opens again, where the change can be undone.
    juce::MessageManager::callAsync(
        [reload = std::move(reload_), reopen = std::move(onReopen)] { askCacheRebuild(reload, reopen); });
  }
}

void OrganSettingsWindow::reloadOnClose() {
  reloadOnClose_ = true;
  if (auto* dialog = findParentComponentOfClass<juce::DialogWindow>()) dialog->closeButtonPressed();
}

void OrganSettingsWindow::paint(juce::Graphics& g) { g.fillAll(windowBackground()); }
void OrganSettingsWindow::resized() {
  tabs_.setBounds(getLocalBounds());
  if (help_ != nullptr) help_->place();
}

}  // namespace mp::ui
