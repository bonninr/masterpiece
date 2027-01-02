// SPDX-License-Identifier: GPL-3.0-only
#include "SettingsPages.h"

#include "CalloutGrip.h"
#include "CombinationsWindow.h"
#include "MidiEventDialog.h"
#include "OrganSettings.h"
#include "Panels.h"
#include "Styles.h"
#include "TextRoom.h"

#include "../mp_control/ConsolePedals.h"
#include "../mp_core/Temperament.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace mp::ui {

namespace {
const juce::Colour kPageBack{0xff1b1e24};
const juce::Colour kListBack{0xff15171c};
const juce::Colour kText{0xffe6e9ef};
const juce::Colour kDim{0xff8a93a3};
const juce::Colour kMapped{0xff8fd19e};
const juce::Colour kArmedRow{0xff8a5a12};
constexpr int kInnerTabs = 26;
constexpr int kRow = 26;
}  // namespace

// ------------------------------------------------------------- SectionTabs

SectionTabs::SectionTabs(juce::Colour background)
    : juce::TabbedComponent(juce::TabbedButtonBar::TabsAtTop), background_(background) {}

SectionTabs::~SectionTabs() {
  for (auto& s : sections_) s->getTabbedButtonBar().setLookAndFeel(nullptr);
  getTabbedButtonBar().setLookAndFeel(nullptr);
  clearTabs();
}

void SectionTabs::setNamesLook(juce::LookAndFeel* look) {
  names_ = look;
  getTabbedButtonBar().setLookAndFeel(look);
}

void SectionTabs::addPage(const juce::String& name, juce::Component& content) {
  addStyledTab(*this, name, background_, &content, false);
}

void SectionTabs::addPage(const juce::String& section, const juce::String& name, juce::Component& content) {
  auto* tabs = sectionAt(getTabNames().indexOf(section));
  if (tabs == nullptr) {
    sections_.push_back(std::make_unique<juce::TabbedComponent>(juce::TabbedButtonBar::TabsAtTop));
    tabs = sections_.back().get();
    tabs->setTabBarDepth(kInnerTabs);
    tabs->setOutline(0);
    if (names_ != nullptr) tabs->getTabbedButtonBar().setLookAndFeel(names_);
    addStyledTab(*this, section, background_, tabs, false);
  }
  addStyledTab(*tabs, name, background_, &content, false);
}

bool SectionTabs::showTab(const juce::String& name) {
  if (const int i = getTabNames().indexOf(name); i >= 0) {
    setCurrentTabIndex(i);
    return true;
  }
  for (int i = 0; i < getNumTabs(); ++i) {
    auto* section = sectionAt(i);
    const int page = section != nullptr ? section->getTabNames().indexOf(name) : -1;
    if (page < 0) continue;
    setCurrentTabIndex(i);
    section->setCurrentTabIndex(page);
    return true;
  }
  return false;
}

juce::String SectionTabs::currentTab() const {
  const auto* section = sectionAt(getCurrentTabIndex());
  return section != nullptr ? section->getCurrentTabName() : getCurrentTabName();
}

juce::StringArray SectionTabs::pages() const {
  juce::StringArray out;
  for (int i = 0; i < getNumTabs(); ++i) {
    if (const auto* section = sectionAt(i)) out.addArray(section->getTabNames());
    else out.add(getTabNames()[i]);
  }
  return out;
}

// ------------------------------------------------------------- RebuiltPage

RebuiltPage::RebuiltPage(std::function<std::unique_ptr<juce::Component>()> make,
                         std::function<juce::String()> signature, int least, bool keepWidth)
    : make_(std::move(make)), signature_(std::move(signature)), least_(least), keepWidth_(keepWidth) {
  addAndMakeVisible(view_);
  view_.setScrollBarsShown(true, true);
  startTimerHz(2);
}

RebuiltPage::~RebuiltPage() { stopTimer(); }

juce::Component* RebuiltPage::content() {
  if (content_ == nullptr) build();
  return content_.get();
}

void RebuiltPage::check() {
  if (getParentComponent() == nullptr || !isVisible()) return;
  if (content_ != nullptr && (!isShowing() || signature_() == made_)) return;
  if (content_ == nullptr || signature_() != made_) build();
}

void RebuiltPage::build() {
  made_ = signature_();
  view_.setViewedComponent(nullptr, false);
  content_ = make_();
  natural_ = least_ > 0 ? least_ : content_->getHeight();
  naturalWidth_ = keepWidth_ ? content_->getWidth() : 0;
  content_->getProperties().set(CalloutGrip::kPage, true);
  view_.setViewedComponent(content_.get(), false);
  resized();
  content_->resized();  // at the size it came with too: its grip goes
  if (onBuilt) onBuilt();
}

void RebuiltPage::resized() {
  view_.setBounds(getLocalBounds());
  if (content_ == nullptr) return;
  const bool scrolls = natural_ > getHeight();
  content_->setSize(juce::jmax(naturalWidth_, getWidth() - (scrolls ? view_.getScrollBarThickness() : 0)),
                    juce::jmax(natural_, getHeight()));
}

juce::String organSignature(const MasterpieceProcessor& p) {
  return p.loadedOrganFile().getFullPathName() + "|" + juce::String(static_cast<int>(p.organModel().ranks.size()));
}

juce::String outputsSignature(const MasterpieceProcessor& p) {
  juce::String s;
  for (const auto& b : p.mixer().buses) s << b.id.value << "=" << juce::String(b.name) << (b.mono ? "m" : "") << ";";
  for (const auto& g : p.mixer().groups) {
    s << "g" << g.groupId << "=" << juce::String(g.name);
    for (const auto& b : g.members) s << "," << b.value;
    s << ";";
  }
  return s;
}

// ------------------------------------------------------------- the names

juce::String programButtonName(const MasterpieceProcessor& p, MidiTargetKind kind, Id id) {
  using K = MidiTargetKind;
  const juce::String n(static_cast<int>(id));
  const auto step = [&](const juce::String& what) { return what + " " + (id > 0 ? "+" : "") + n; };
  const auto division = [&p](Id d) {
    for (const auto& v : p.playerCombinations().divisions())
      if (v.divisionId == d) return juce::String::fromUTF8(v.name.c_str());
    return TRANS("Division %1").replace("%1", juce::String(static_cast<int>(d)));
  };
  // The same with no organ loaded, by the console's manual (divisionalOnManual).
  const auto manual = [](int m) {
    return m % 1000 == 0 ? TRANS("Pedal") : TRANS("Manual %1").replace("%1", juce::String(m % 1000));
  };
  // A strip of the mixer, as stripTarget numbers it.
  const auto strip = [&](int of, Id which, const juce::String& what) {
    juce::String name;
    if (of == 0) {
      if (const auto it = p.organModel().ranks.find(which); it != p.organModel().ranks.end())
        name = juce::String::fromUTF8(it->second.name.c_str());
    } else if (of == 1) {
      name = division(which);
    } else if (of == 3) {
      name = TRANS("Output %1").replace("%1", juce::String(static_cast<int>(which)));
    } else if (of == kStripMix) {
      for (const auto& m : p.rankMixes())
        if (m.id == which) name = juce::String::fromUTF8(m.name.c_str());
      if (name.isEmpty()) name = TRANS("Mix %1").replace("%1", juce::String(static_cast<int>(which)));
    }
    return name.isEmpty() ? what : name + ": " + what;
  };
  switch (kind) {
    case K::ConsoleNextPage: return TRANS("Page +");
    case K::ConsolePrevPage: return TRANS("Page -");
    case K::ConsoleNextLayout: return TRANS("Console size");
    case K::ConsoleToggleStopList: return TRANS("Panel");
    case K::ConsoleToggleKeyboard: return TRANS("Keyboard");
    case K::ConsoleToggleCombinations: return TRANS("Combinations");
    case K::TransposeUp: return TRANS("Transpose +");
    case K::TransposeDown: return TRANS("Transpose -");
    case K::TemperamentNext: return TRANS("Temperament +");
    case K::TemperamentPrev: return TRANS("Temperament -");
    case K::Temperament:
      for (const auto& t : temperamentLibrary())
        if (temperamentTarget(MasterpieceProcessor::temperamentKey(t.name)) == id)
          return TRANS("Temperament") + ": " + juce::String::fromUTF8(t.name.c_str());
      return TRANS("Temperament");
    case K::PitchStep: return step(TRANS("Pitch"));
    case K::PlayerGeneral: return TRANS("General %1").replace("%1", n);
    case K::PlayerGeneralCancel: return TRANS("General cancel");
    case K::PlayerDivisional: {
      const int piston = id < 0 ? static_cast<int>((-id - 1) % 100) : playerDivisionalPiston(id);
      return (id < 0 ? manual(static_cast<int>((-id - 1) / 100)) : division(playerDivisionalDivision(id))) + ": " +
             TRANS("Divisional %1").replace("%1", juce::String(piston));
    }
    case K::PlayerDivisionalCancel:
      return (id < 0 ? manual(static_cast<int>(-id - 1)) : division(id)) + ": " + TRANS("Divisional cancel");
    case K::PlayerReversible: return TRANS("Reversible %1").replace("%1", n);
    case K::PlayerScoped: return TRANS("Scoped piston %1").replace("%1", n);
    case K::ScopeShow: return TRANS("Show scope");
    case K::ScopeSet: return TRANS("Set scope");
    case K::Setter: return TRANS("Set");
    case K::PedalCombinationsCoupled: return TRANS("Pedal combinations coupled");
    case K::StepperPrev: return TRANS("Previous frame");
    case K::StepperNext: return TRANS("Next frame");
    case K::StepperFirst: return TRANS("First frame");
    case K::StepperOff: return TRANS("No frame");
    case K::StepperLast: return TRANS("Last frame");
    case K::StepperBack10: return TRANS("Ten frames back");
    case K::StepperForward10: return TRANS("Ten frames on");
    case K::StepperBack100: return TRANS("A hundred frames back");
    case K::StepperForward100: return TRANS("A hundred frames on");
    case K::StepperHundred: return TRANS("Frame %1").replace("%1", juce::String::formatted("%02d", static_cast<int>(id)));
    case K::StepperCurrent: return TRANS("Current frame");
    case K::StepperDigit: return TRANS("Digit %1").replace("%1", n);
    case K::StepperFrame: return TRANS("Frame %1").replace("%1", n);
    case K::CrescendoDown: return TRANS("Crescendo") + " -";
    case K::CrescendoUp: return TRANS("Crescendo") + " +";
    case K::DivisionalLevelUp: return TRANS("Divisional level +");
    case K::DivisionalLevelDown: return TRANS("Divisional level -");
    case K::VoicingEqPresetNext: return TRANS("EQ preset +");
    case K::VoicingEqPresetPrev: return TRANS("EQ preset -");
    case K::VoicingEqPreset:
      if (const auto* e = p.voicingEqPresets().find(static_cast<int>(id)))
        return TRANS("EQ preset") + ": " + voicingEqPresetName(*e);
      return TRANS("EQ preset");
    case K::QuitProgram: return TRANS("Quit");
    case K::PowerOffComputer: return TRANS("Power off");
    case K::ScorePageBack: return TRANS("Score app page -");
    case K::ScorePageForward: return TRANS("Score app page +");
    case K::ScoreCommand:
      switch (static_cast<ScoreCommandId>(id)) {
        case ScoreCommandId::PlayStop: return TRANS("Score play and stop");
        case ScoreCommandId::Back: return TRANS("Score measure -");
        case ScoreCommandId::Forward: return TRANS("Score measure +");
        case ScoreCommandId::JumpPrevious: return TRANS("Score mark -");
        case ScoreCommandId::JumpNext: return TRANS("Score mark +");
        case ScoreCommandId::PageBack: return TRANS("Score page -");
        case ScoreCommandId::PageForward: return TRANS("Score page +");
      }
      return TRANS("Score");
    case K::RecorderRecord: return TRANS("Record");
    case K::RecorderPlay: return TRANS("Play");
    case K::RankLevel: return strip(0, id, TRANS("Level"));
    case K::DivisionLevel: return strip(1, id, TRANS("Level"));
    case K::GroupLevel: return TRANS("Level");
    case K::PairLevel: return strip(3, id, TRANS("Level"));
    case K::MixLevel: return strip(kStripMix, id, TRANS("Level"));
    case K::StripMute: return strip(stripTargetStrip(id), stripTargetLevelId(id), TRANS("Mute"));
    case K::StripSolo: return strip(stripTargetStrip(id), stripTargetLevelId(id), TRANS("Solo"));
    case K::MasterVolume: return TRANS("Master volume");
    case K::VolumeDown: return TRANS("Master volume -");
    case K::VolumeUp: return TRANS("Master volume +");
    case K::ReverbWet: return TRANS("Reverb wet level");
    case K::VoicingLevelDown: return TRANS("Voicing level -");
    case K::VoicingLevelUp: return TRANS("Voicing level +");
    case K::VoicingTuneDown: return TRANS("Voicing tuning -");
    case K::VoicingTuneUp: return TRANS("Voicing tuning +");
    case K::MetronomeOn: return TRANS("Metronome");
    case K::MetronomeTempo: return step(TRANS("Metronome tempo"));
    case K::MetronomeBeats: return step(TRANS("Metronome beats"));
    case K::Panic: return TRANS("All notes off");
    case K::Switch:
    case K::ContinuousControl:
    case K::Keyboard:
    case K::RouteKeyboard: return MidiEventDialog::targetName(p, kind, id);
    default: return {};
  }
}

juce::String consolePedalName(int n) {
  return n == kConsoleCrescendo ? TRANS("Crescendo pedal")
                                : TRANS("Expression pedal %1").replace("%1", juce::String(n));
}

// ------------------------------------------------------------- MidiListPanel

MidiListPanel::MidiListPanel(MasterpieceProcessor& p, Of of) : proc_(p), of_(of) {
  addAndMakeVisible(filter_);
  filter_.setTextToShowWhenEmpty(TRANS("Filter"), juce::Colours::grey);
  filter_.onTextChange = [this] { refilter(); };
  filter_.onEscapeKey = [this] { filter_.clear(); refilter(); };
  addAndMakeVisible(mappedOnly_);
  mappedOnly_.onClick = [this] { refilter(); };
  addChildComponent(sameCounts_);
  sameCounts_.setVisible(of_ == Of::CombinationButtons);
  sameCounts_.setToggleState(proc_.sharedPistonCounts(), juce::dontSendNotification);
  sameCounts_.setTooltip(TRANS("For every organ: the numbers of generals, divisionals, reversibles and "
                               "scoped pistons in Combinations stay as they are now, so a console's pistons are set up once. "
                               "A change on one organ is every organ's."));
  sameCounts_.onClick = [this] { proc_.setSharedPistonCounts(sameCounts_.getToggleState()); };
  if (of_ == Of::CombinationButtons) {
    const auto count = [this](Pistons kind, const juce::String& name, const juce::String& fewer, const juce::String& more) {
      counts_.push_back(std::make_unique<Count>());
      auto& c = *counts_.back();
      c.kind = kind;
      c.name = name;
      addAndMakeVisible(c.label);
      c.label.setColour(juce::Label::textColourId, kText);
      c.label.setMinimumHorizontalScale(0.7f);
      addAndMakeVisible(c.fewer);
      addAndMakeVisible(c.more);
      c.fewer.setTooltip(fewer);
      c.more.setTooltip(more);
      c.fewer.onClick = [this, kind] { step(kind, -1); };
      c.more.onClick = [this, kind] { step(kind, 1); };
    };
    count(Pistons::Generals, TRANS("Generals"), TRANS("Show fewer generals"), TRANS("Show more generals"));
    count(Pistons::Frames, TRANS("Frames"), TRANS("Show ten frames fewer"), TRANS("Show ten frames more"));
    count(Pistons::Divisionals, TRANS("Divisionals"), TRANS("Show fewer divisionals on each division"),
          TRANS("Show more divisionals on each division"));
    count(Pistons::Reversibles, TRANS("Reversibles"), TRANS("Show ten reversibles fewer"),
          TRANS("Show ten reversibles more"));
    count(Pistons::Scoped, TRANS("Scoped pistons"), TRANS("Show ten scoped pistons fewer"),
          TRANS("Show ten scoped pistons more"));
  }
  if (of_ == Of::ProgramButtons) {
    addAndMakeVisible(volumeLabel_);
    volumeLabel_.setText(TRANS("Volume buttons"), juce::dontSendNotification);
    volumeLabel_.setTooltip(TRANS("What a press of Master volume + or - does, and where they stop"));
    volumeLabel_.setColour(juce::Label::textColourId, kText);
    const auto fill = [](juce::ComboBox& box, const juce::String& words, std::initializer_list<float> dbs, float now) {
      std::set<float> all(dbs);
      all.insert(now);  // one set in the file by hand
      for (float db : all)
        box.addItem(words.replace("%1", juce::String(db, db == std::floor(db) ? 0 : 1)), itemOf(db));
      box.setSelectedId(itemOf(now), juce::dontSendNotification);
    };
    fill(volumeStep_, TRANS("Step %1 dB"), {0.5f, 1.0f, 2.0f, 3.0f, 6.0f}, proc_.volumeStep());
    fill(volumeLow_, TRANS("Lowest %1 dB"), {-40.0f, -30.0f, -24.0f, -18.0f, -12.0f, -6.0f}, proc_.volumeLow());
    fill(volumeHigh_, TRANS("Highest %1 dB"), {-6.0f, 0.0f, 6.0f, 12.0f, 24.0f}, proc_.volumeHigh());
    for (auto* box : {&volumeStep_, &volumeLow_, &volumeHigh_}) {
      addAndMakeVisible(*box);
      box->onChange = [this] {
        const auto db = [](const juce::ComboBox& b) { return static_cast<float>(b.getSelectedId() - 1000) / 10.0f; };
        proc_.setVolumeButtons(db(volumeStep_), db(volumeLow_), db(volumeHigh_));
      };
    }
  }
  addAndMakeVisible(list_);
  list_.setModel(this);
  list_.setRowHeight(24);
  setStyledColour(list_, juce::ListBox::backgroundColourId, kListBack);
  addAndMakeVisible(state_);
  state_.setColour(juce::Label::textColourId, kText);
  state_.setMinimumHorizontalScale(0.7f);
  for (auto* b : {&learn_, &turn_, &skip_, &clear_, &window_, &clearAll_}) addAndMakeVisible(*b);
  learn_.setTooltip(TRANS("Learn the row chosen: press its button, or move its pedal, on the console"));
  turn_.setTooltip(TRANS("Learn the rows one after another from the one chosen: the list moves on after each press"));
  skip_.setTooltip(TRANS("Leave this row as it is and go on with the next"));
  window_.setTooltip(TRANS("Everything that works the row chosen, with its lamp and its computer key"));
  clearAll_.setTooltip(TRANS("Clear the mapping of every row in this list"));
  learn_.onClick = [this] {
    if (armed_ >= 0) stopLearning();
    else learn(list_.getSelectedRow(), false);
  };
  turn_.onClick = [this] {
    if (armed_ >= 0) stopLearning();
    else learn(juce::jmax(0, list_.getSelectedRow()), true);
  };
  skip_.onClick = [this] { skip(); };
  addChildComponent(pedal_);
  pedal_.setVisible(of_ == Of::OrganPedals);
  pedal_.setTooltip(TRANS("Which of the console's pedals moves the box chosen, on this organ"));
  pedal_.onClick = [this] { askPedal(); };
  clear_.onClick = [this] { clear(list_.getSelectedRow()); };
  window_.onClick = [this] {
    const int r = list_.getSelectedRow();
    if (r < 0 || r >= getNumRows()) return;
    stopLearning();
    const auto& row = shown_[static_cast<size_t>(r)];
    MidiEventDialog::show(proc_, row.kind, row.id, row.name);
  };
  clearAll_.onClick = [this] {
    juce::Component::SafePointer<MidiListPanel> self(this);
    juce::AlertWindow::showOkCancelBox(juce::MessageBoxIconType::QuestionIcon, TRANS("Clear all"),
                                       TRANS("Clear the mapping of every row in this list?"), TRANS("Clear all"),
                                       TRANS("Cancel"), this, juce::ModalCallbackFunction::create([self](int result) {
                                         if (result == 1 && self != nullptr) self->clearAll();
                                       }));
  };
  fill();
  startTimerHz(8);
}

MidiListPanel::~MidiListPanel() {
  stopTimer();
  stopLearning();
}

juce::String MidiListPanel::signature() const {
  juce::String s = organSignature(proc_);
  if (of_ == Of::CombinationButtons) {
    const auto& pc = proc_.playerCombinations();
    s << "|" << pc.generalCount() << "," << pc.divisionalCount() << "," << pc.reversibleCount() << ","
      << pc.scopedCount() << "," << proc_.frameButtons();
  } else if (of_ == Of::ProgramButtons) {
    s << "|" << static_cast<int>(proc_.mixer().buses.size());
  }
  return s;
}

void MidiListPanel::showCounts() {
  sameCounts_.setToggleState(proc_.sharedPistonCounts(), juce::dontSendNotification);
  for (auto& c : counts_) {
    const int now = pistonCount(proc_, c->kind);
    c->label.setText(c->name + ": " + juce::String(now), juce::dontSendNotification);
    c->fewer.setEnabled(now > (c->kind == Pistons::Generals || c->kind == Pistons::Divisionals ? 1 : 0));
    c->more.setEnabled(now < mostPistons(c->kind));
  }
}

void MidiListPanel::step(Pistons kind, int direction) {
  std::set<std::pair<int, Id>> before;
  for (const auto& r : all_) before.insert({static_cast<int>(r.kind), r.id});
  stopLearning();
  stepPistonCount(proc_, kind, direction);
  fill();
  // What is new comes into sight, its first row last.
  for (int i = getNumRows(); --i >= 0;) {
    const auto& r = shown_[static_cast<size_t>(i)];
    if (before.count({static_cast<int>(r.kind), r.id}) == 0) list_.scrollToEnsureRowIsOnscreen(i);
  }
}

void MidiListPanel::fill() {
  filled_ = signature();
  showCounts();
  all_.clear();
  using K = MidiTargetKind;
  std::set<std::pair<int, Id>> listed;
  juce::String section;
  const auto put = [&](K kind, Id id, juce::String name, bool latching = false, bool moved = false) {
    if (!listed.insert({static_cast<int>(kind), id}).second) return;
    all_.push_back({section, std::move(name), kind, id, latching, moved});
  };
  const auto add = [&](K kind, Id id = 0, bool latching = false, bool moved = false) {
    put(kind, id, programButtonName(proc_, kind, id), latching, moved);
  };
  if (of_ == Of::ProgramButtons) {
    section = TRANS("Console");
    for (K k : {K::ConsolePrevPage, K::ConsoleNextPage, K::ConsoleNextLayout, K::ConsoleToggleStopList,
                K::ConsoleToggleKeyboard, K::ConsoleToggleCombinations, K::Panic})
      add(k);
    section = TRANS("Tuning");
    for (K k : {K::TransposeDown, K::TransposeUp, K::TemperamentPrev, K::TemperamentNext}) add(k);
    section = TRANS("Recorder");
    for (K k : {K::RecorderRecord, K::RecorderPlay}) add(k);
    section = TRANS("Metronome");
    add(K::MetronomeOn, kMetronomeTarget, true);
    for (Id by : {-10, -1, 1, 10}) add(K::MetronomeTempo, by);
    for (Id by : {-1, 1}) add(K::MetronomeBeats, by);
    section = TRANS("Score");
    for (int c = 1; c <= kScoreCommandCount; ++c) add(K::ScoreCommand, c);
    add(K::ScorePageBack);
    add(K::ScorePageForward);
    section = TRANS("Levels");
    add(K::MasterVolume, 0, false, true);
    add(K::VolumeDown);
    add(K::VolumeUp);
    add(K::ReverbWet, 0, false, true);
    for (const auto& b : proc_.mixer().buses) add(K::PairLevel, b.id.value, false, true);
    section = TRANS("EQ");
    add(K::VoicingEqPresetPrev);
    add(K::VoicingEqPresetNext);
    for (const auto& e : VoicingEqPresets::factory()) add(K::VoicingEqPreset, e.id);
    for (const auto& e : proc_.voicingEqPresets().own()) add(K::VoicingEqPreset, e.id);
    section = TRANS("Voicing");
    for (K k : {K::VoicingLevelDown, K::VoicingLevelUp, K::VoicingTuneDown, K::VoicingTuneUp}) add(k);
    section = TRANS("Power");
    add(K::QuitProgram);
    add(K::PowerOffComputer);
  } else if (of_ == Of::CombinationButtons) {
    const auto& pc = proc_.playerCombinations();
    section = TRANS("Generals");
    for (int n = 1; n <= pc.generalCount(); ++n) add(K::PlayerGeneral, n);
    add(K::PlayerGeneralCancel);
    add(K::Setter, kSetterTarget, true);
    section = TRANS("Sequencer");
    for (K k : {K::StepperPrev, K::StepperNext, K::StepperFirst, K::StepperLast, K::StepperBack10,
                K::StepperForward10, K::StepperBack100, K::StepperForward100, K::StepperCurrent, K::StepperOff})
      add(k);
    for (Id d = 0; d <= 9; ++d) add(K::StepperDigit, d);
    for (int n = 0; n < proc_.frameButtons(); ++n) add(K::StepperHundred, n);
    section = TRANS("Divisionals");
    // By the console's manuals before an organ is loaded, as its file keeps
    // them for every organ (#1259).
    if (proc_.loadedOrganFile() == juce::File())
      for (int m = 0; m <= kManualsWithNoOrgan; ++m) {
        for (int n = 1; n <= pc.divisionalCount(); ++n) add(K::PlayerDivisional, divisionalOnManual(m, n));
        add(K::PlayerDivisionalCancel, divisionalCancelOnManual(m));
      }
    else
      for (const auto& d : pc.divisions()) {
        for (int n = 1; n <= pc.divisionalCount(); ++n) add(K::PlayerDivisional, playerDivisionalTarget(d.divisionId, n));
        add(K::PlayerDivisionalCancel, d.divisionId);
      }
    add(K::DivisionalLevelDown);
    add(K::DivisionalLevelUp);
    add(K::PedalCombinationsCoupled, kPedalCouplerTarget, true);
    section = TRANS("Reversibles");
    for (int n = 1; n <= pc.reversibleCount(); ++n) add(K::PlayerReversible, n);
    section = TRANS("Scoped pistons");
    for (int n = 1; n <= pc.scopedCount(); ++n) add(K::PlayerScoped, n);
    add(K::ScopeShow, 0, true);
    add(K::ScopeSet, 0, true);
    section = TRANS("Crescendo");
    add(K::CrescendoDown);
    add(K::CrescendoUp);
  } else if (of_ == Of::OrganPedals) {
    section = TRANS("Expression pedals");
    for (Id id : expressionShoes(proc_.organModel()))
      put(K::ContinuousControl, id, MidiEventDialog::targetName(proc_, K::ContinuousControl, id), false, true);
    // The organ's own crescendo, when it has one: the player's is the
    // console's (Settings > MIDI > Pedals).
    if (const Id own = proc_.organCrescendoControl(); own != 0) {
      section = TRANS("Crescendo");
      put(K::ContinuousControl, own, MidiEventDialog::targetName(proc_, K::ContinuousControl, own), false, true);
    }
  } else {
    // In the stop list's order, as Learn MIDI in turn has them.
    const auto& m = proc_.organModel();
    const auto addSwitch = [&](const PanelElement& e, Id sw) {
      if (sw == 0) return;
      sw = proc_.midiSwitchFor(sw);
      const auto it = m.switches.find(sw);
      juce::String name = juce::String::fromUTF8(e.name.c_str());
      if (!e.footage.empty()) name << " " << juce::String::fromUTF8(e.footage.c_str());
      put(K::Switch, sw, name, it == m.switches.end() || it->second.latching);
    };
    const auto sections = panelSections(proc_);
    for (const auto& s : sections) {
      if (s.kind == PanelSection::Kind::Controls || s.kind == PanelSection::Kind::Presets) continue;
      section = juce::String::fromUTF8(s.title.c_str());
      for (const auto& e : s.elements) {
        if (e.kind == PanelElement::Kind::Stop) addSwitch(e, proc_.stopKnobFor(e.id));
        else if (e.kind == PanelElement::Kind::Switch) addSwitch(e, proc_.playerSwitchFor(e.id));
      }
    }
    for (const auto& s : sections)
      for (const auto& e : s.elements)
        if (e.kind == PanelElement::Kind::Piston) {
          section = juce::String::fromUTF8(s.title.c_str());
          addSwitch(e, e.id);
        }
    // The controls that are no pedal of the page beside this one.
    section = TRANS("Controls");
    const auto shoes = expressionShoes(m);
    for (const auto& [id, c] : m.continuousControls) {
      if (!c.accessibleForInput && c.imageSetInstanceId == 0) continue;
      if (std::find(shoes.begin(), shoes.end(), id) != shoes.end() || id == proc_.crescendoPedalControl() ||
          id == proc_.organCrescendoControl())
        continue;
      put(K::ContinuousControl, id, MidiEventDialog::targetName(proc_, K::ContinuousControl, id), false, true);
    }
  }
  // A mapping with no row above, made elsewhere: listed too, or a list with
  // every row clear would still answer the console.
  if (of_ == Of::ProgramButtons || of_ == Of::CombinationButtons) {
    section = TRANS("Other");
    for (const auto& b : std::as_const(proc_).midiMap().bindings())
      if ((MidiMap::isConsoleTarget(b.targetKind) || MidiMap::isDivisionalPiston(b.targetKind)) &&
          MidiMap::isCombinationTarget(b.targetKind) == (of_ == Of::CombinationButtons))
        add(b.targetKind, b.targetId);
  }
  refilter();
}

juce::String MidiListPanel::mapping(const Row& r) const {
  juce::StringArray out;
  const auto& map = std::as_const(proc_).midiMap();
  // The console's own pedal by its name, and the message.
  const int pedal = of_ == Of::OrganPedals ? proc_.consolePedalOn(r.id) : 0;
  for (const MidiBinding* b : map.bindingsFor(r.kind, r.id))
    out.add((pedal != 0 ? consolePedalName(pedal) + ": " : juce::String()) + MidiEventDialog::describeBinding(*b));
  out.addArray(MidiEventDialog::sendAndKeyLines(map, r.kind, r.id));
  return out.joinIntoString(", ");
}

void MidiListPanel::setFilter(const juce::String& text) {
  filter_.setText(text, false);
  refilter();
}

void MidiListPanel::refilter() {
  stopLearning();
  const int was = list_.getSelectedRow();
  const Row kept = was >= 0 && was < getNumRows() ? shown_[static_cast<size_t>(was)] : Row{};
  const auto words = juce::StringArray::fromTokens(filter_.getText().trim(), " ", "");
  shown_.clear();
  for (const auto& r : all_) {
    const auto text = r.section + " " + r.name;
    bool match = !mappedOnly_.getToggleState() || mapping(r).isNotEmpty();
    for (const auto& w : words) match = match && text.containsIgnoreCase(w);
    if (match) shown_.push_back(r);
  }
  list_.updateContent();
  list_.deselectAllRows();
  for (int i = 0; was >= 0 && i < getNumRows(); ++i)
    if (shown_[static_cast<size_t>(i)].kind == kept.kind && shown_[static_cast<size_t>(i)].id == kept.id)
      list_.selectRow(i);
  list_.repaint();
  showState();
}

void MidiListPanel::learn(int row, bool inTurn) {
  if (row < 0 || row >= getNumRows()) return;
  stopLearning();
  const auto& r = shown_[static_cast<size_t>(row)];
  armed_ = row;
  inTurn_ = inTurn;
  before_ = mapping(r);
  proc_.beginLearn(r.kind, r.id, r.latching);
  list_.selectRow(row);
  list_.scrollToEnsureRowIsOnscreen(row);
  showState();
}

void MidiListPanel::skip() {
  if (armed_ < 0 || !inTurn_) return;
  const int next = armed_ + 1;
  stopLearning();
  learn(next, true);
}

void MidiListPanel::stopLearning() {
  if (armed_ < 0) return;
  const auto& r = shown_[static_cast<size_t>(armed_)];
  armed_ = -1;
  inTurn_ = false;
  const auto& map = std::as_const(proc_).midiMap();
  if (map.learning() && map.learningKind() == r.kind && map.learningTarget() == r.id) proc_.cancelLearn();
  showState();
}

void MidiListPanel::clear(int row) {
  if (row < 0 || row >= getNumRows()) return;
  stopLearning();
  const auto& r = shown_[static_cast<size_t>(row)];
  proc_.clearObjectMapping(r.kind, r.id);
  list_.repaint();
  showState();
}

void MidiListPanel::choosePedal(int row, int pedal) const {
  if (row >= 0 && row < static_cast<int>(shown_.size()))
    proc_.setConsolePedalChoice(shown_[static_cast<size_t>(row)].id, pedal);
}

void MidiListPanel::askPedal() {
  const int row = list_.getSelectedRow();
  if (row < 0 || row >= getNumRows()) return;
  stopLearning();
  const Id id = shown_[static_cast<size_t>(row)].id;
  const int now = proc_.consolePedalChoice(id), on = proc_.consolePedalOn(id);
  const bool own = on == 0 && mapping(shown_[static_cast<size_t>(row)]).isNotEmpty();
  juce::PopupMenu menu;
  menu.addItem(1, id == proc_.organCrescendoControl() ? consolePedalName(kConsoleCrescendo) : TRANS("By order"), true,
               !own && now == MasterpieceProcessor::kPedalByOrder);
  menu.addItem(2, TRANS("None"), true, now == 0);
  menu.addSeparator();
  for (int n = 1; n <= kConsolePedals; ++n) menu.addItem(2 + n, consolePedalName(n), true, now == n);
  juce::Component::SafePointer<MidiListPanel> self(this);
  menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(pedal_), [self, id](int choice) {
    if (self == nullptr || choice <= 0) return;
    self->proc_.setConsolePedalChoice(id, choice - 2);
    self->refilter();
  });
}

void MidiListPanel::clearAll() {
  stopLearning();
  // Every box, the ones without a pedal too: a pedal let go of by one box
  // would go to the next by order.
  if (of_ == Of::OrganPedals)
    for (const auto& r : all_) proc_.setConsolePedalChoice(r.id, 0);
  proc_.editMidiMapKeepingSent([this](MidiMap& map) {
    for (const auto& r : all_) {
      if (of_ != Of::OrganPedals) map.unbindTarget(r.kind, r.id);
      map.setSendsFor(r.kind, r.id, {});
      map.setShortcutsFor(r.kind, r.id, {});
    }
  });
  refilter();
}

void MidiListPanel::poll() {
  if (armed_ < 0) return;
  const auto& map = std::as_const(proc_).midiMap();
  // The question about a button already in use is open: the answer decides.
  if (proc_.learnConflict() != nullptr) return;
  const auto r = shown_[static_cast<size_t>(armed_)];
  if (map.learning()) {
    // Another learn, started on the console: that one is the player's now.
    if (map.learningKind() != r.kind || map.learningTarget() != r.id) {
      armed_ = -1;
      inTurn_ = false;
      showState();
    }
    return;
  }
  // The learn ended. A row that reads as before was cancelled, unless its own
  // button was pressed again: in turn, both go on.
  const bool learned = mapping(r) != before_ || before_.isNotEmpty();
  const int next = armed_ + 1;
  const bool goOn = inTurn_ && learned && next < getNumRows();
  armed_ = -1;
  inTurn_ = false;
  if (goOn) learn(next, true);
  else showState();
}

void MidiListPanel::timerCallback() {
  if (!isShowing()) {
    stopLearning();
    return;
  }
  poll();
  if (armed_ < 0 && signature() != filled_) fill();
  list_.repaint();
}

void MidiListPanel::showState() {
  const int row = list_.getSelectedRow();
  const bool one = row >= 0 && row < getNumRows();
  const bool learning = armed_ >= 0;
  learn_.setButtonText(learning && !inTurn_ ? TRANS("Stop") : TRANS("Learn"));
  turn_.setButtonText(learning && inTurn_ ? TRANS("Stop") : TRANS("Learn in turn"));
  learn_.setEnabled(learning ? !inTurn_ : one);
  turn_.setEnabled(learning ? inTurn_ : getNumRows() > 0);
  skip_.setEnabled(learning && inTurn_ && armed_ + 1 < getNumRows());
  clear_.setEnabled(one && !learning && mapping(shown_[static_cast<size_t>(row)]).isNotEmpty());
  // A divisional by its manual has no lamp and no key to set: those are the
  // organ's.
  window_.setEnabled(one && !learning &&
                     !(MidiMap::isDivisionalPiston(shown_[static_cast<size_t>(row)].kind) &&
                       shown_[static_cast<size_t>(row)].id < 0));
  pedal_.setEnabled(one && !learning);
  clearAll_.setEnabled(!learning && !all_.empty());
  juce::String text;
  if (learning) {
    const auto& r = shown_[static_cast<size_t>(armed_)];
    text = (r.moved ? TRANS("Move the pedal or knob for %1") : TRANS("Press the button for %1")).replace("%1", r.name);
  } else if (all_.empty()) {
    text = of_ == Of::OrganPedals ? TRANS("This organ has no expression pedal") : TRANS("No controls yet.");
  }
  state_.setText(text, juce::dontSendNotification);
  list_.repaint();
}

void MidiListPanel::paint(juce::Graphics& g) { g.fillAll(tone(kPageBack)); }

void MidiListPanel::paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) {
  if (row < 0 || row >= getNumRows()) return;
  const auto& r = shown_[static_cast<size_t>(row)];
  if (row == armed_) g.fillAll(tone(kArmedRow));
  else if (selected) g.fillAll(tone(juce::Colour(0xff2d4f7c)));
  const int sectionW = width / 5, nameW = width * 2 / 5;
  g.setFont(juce::FontOptions(14.0f));
  // A section's name once, over its rows.
  if (row == 0 || shown_[static_cast<size_t>(row - 1)].section != r.section) {
    g.setColour(tone(kDim));
    g.drawText(r.section, 8, 0, sectionW - 12, height, juce::Justification::centredLeft, true);
  }
  g.setColour(tone(kText));
  g.drawText(r.name, sectionW, 0, nameW - 8, height, juce::Justification::centredLeft, true);
  const auto what = mapping(r);
  g.setColour(tone(row == armed_ ? juce::Colours::white : what.isEmpty() ? kDim : kMapped));
  g.drawText(row == armed_ ? TRANS("Waiting...") : what.isEmpty() ? TRANS("Not mapped") : what, sectionW + nameW, 0,
             width - sectionW - nameW - 8, height, juce::Justification::centredLeft, true);
}

void MidiListPanel::resized() {
  auto r = getLocalBounds().reduced(12, 8);
  auto top = r.removeFromTop(kRow);
  filter_.setBounds(top.removeFromLeft(juce::jmin(240, top.getWidth() / 2)).reduced(0, 1));
  top.removeFromLeft(8);
  mappedOnly_.setBounds(top.removeFromLeft(roomFor(mappedOnly_, 140, kRow)));
  if (sameCounts_.isVisible()) {
    // On a line of its own where the window is narrow.
    if (top.getWidth() < roomFor(sameCounts_, 0, kRow)) top = r.removeFromTop(kRow);
    sameCounts_.setBounds(top);
  }
  r.removeFromTop(6);
  // The numbers of the buttons, as many to a row as fit.
  if (!counts_.empty()) {
    constexpr int kStep = 30, kBetween = 18;
    auto line = r.removeFromTop(kRow);
    for (auto& c : counts_) {
      const int wanted = narrowWidth(c->label.getFont(), c->name + ": 100") + c->label.getBorderSize().getLeftAndRight() + 1;
      const int name = juce::jmin(juce::jmax(90, wanted), r.getWidth() - 2 * kStep - 4);
      if (line.getWidth() < name + 2 * kStep + 4) line = r.removeFromTop(kRow + 4).withTrimmedTop(4);
      c->label.setBounds(line.removeFromLeft(name));
      c->fewer.setBounds(line.removeFromLeft(kStep).reduced(0, 1));
      line.removeFromLeft(4);
      c->more.setBounds(line.removeFromLeft(kStep).reduced(0, 1));
      line.removeFromLeft(kBetween);
    }
    r.removeFromTop(6);
  }
  // The buttons, each as wide as its words: on one row, or in a narrow window
  // those that learn on the first and the others under them.
  struct Button {
    juce::TextButton* button;
    int width;
    int row = 0;
  };
  constexpr int kTall = kRow - 2, kApart = 6, kUnder = 4;
  std::vector<Button> buttons = {{&learn_, roomFor(learn_, 90, kTall, TRANS("Learn"))},
                                 {&turn_, roomFor(turn_, 130, kTall, TRANS("Learn in turn"))},
                                 {&skip_, roomFor(skip_, 80, kTall)}};
  const size_t learning = buttons.size();
  if (pedal_.isVisible()) buttons.push_back({&pedal_, roomFor(pedal_, 130, kTall)});
  buttons.push_back({&clear_, roomFor(clear_, 90, kTall)});
  buttons.push_back({&window_, roomFor(window_, 140, kTall)});
  buttons.push_back({&clearAll_, roomFor(clearAll_, 100, kTall)});
  int across = -kApart;
  for (const auto& b : buttons) across += b.width + kApart;
  int rows = 1;
  if (across > r.getWidth()) {
    int x = 0;
    for (size_t i = 0; i < buttons.size(); ++i) {
      if (i == learning || (x > 0 && x + buttons[i].width > r.getWidth())) {
        ++rows;
        x = 0;
      }
      buttons[i].row = rows - 1;
      x += buttons[i].width + kApart;
    }
  }
  auto foot = r.removeFromBottom(rows * kRow + (rows - 1) * kUnder);
  for (int row = 0; row < rows; ++row) {
    auto line = foot.removeFromTop(kRow);
    foot.removeFromTop(kUnder);
    for (const auto& b : buttons) {
      if (b.row != row) continue;
      b.button->setBounds(line.removeFromLeft(b.width).reduced(0, 1));
      line.removeFromLeft(kApart);
    }
  }
  r.removeFromBottom(4);
  if (volumeStep_.isVisible()) {
    auto row = r.removeFromBottom(kRow);
    volumeLabel_.setBounds(row.removeFromLeft(roomFor(volumeLabel_, 130)));
    layAcross(row.reduced(0, 1), 6,
              {{&volumeStep_, roomFor(volumeStep_, 144, kRow - 2)},
               {&volumeLow_, roomFor(volumeLow_, 144, kRow - 2)},
               {&volumeHigh_, roomFor(volumeHigh_, 144, kRow - 2)}});
    r.removeFromBottom(4);
  }
  state_.setBounds(r.removeFromBottom(kRow));
  list_.setBounds(r);
}

}  // namespace mp::ui
