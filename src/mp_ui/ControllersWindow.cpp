// SPDX-License-Identifier: GPL-3.0-only
#include "ControllersWindow.h"

#include <algorithm>
#include <map>
#include <set>

#include "../mp_audio/DataFolder.h"
#include "MidiEventDialog.h"
#include "Mobile.h"
#include "ScrollHost.h"
#include "Styles.h"
#include "TextRoom.h"

namespace mp::ui {

namespace {

const juce::Colour kBackground(0xff15171c);
const juce::Colour kGroup(0xff1b1e24);
const juce::Colour kGroupLine(0xff2b323e);
const juce::Colour kCase(0xff0f1115);
const juce::Colour kCaseLine(0xff3a4250);
const juce::Colour kDim(0xff8a93a3);
const juce::Colour kText(0xffe6e8ec);
const juce::Colour kAccent(0xfff0a868);
const juce::Colour kPadOff(0xff2a2f3a);
const juce::Colour kPadFree(0xff1d2128);
const juce::Colour kKeyWhite(0xffd9dce1);
const juce::Colour kKeyBlack(0xff3a3f48);

constexpr int kEdge = 14;
constexpr int kTop = 92;
constexpr int kRow = 28;
constexpr int kSide = 360;
constexpr int kUnitIds = 1000;
constexpr int kPerRowGroup = 101;
constexpr int kColourGroup = 102;
constexpr int kTabGroup = 201;
constexpr int kChipGroup = 202;

juce::String dot() { return juce::String::fromUTF8(" \xc2\xb7 "); }

// The colour a device file's colour word stands for, without a palette.
juce::Colour namedColour(const std::string& name) {
  const juce::String n = juce::String(name).toLowerCase();
  if (n == "green") return juce::Colour(0xff4cd964);
  if (n == "red") return juce::Colour(0xffff4b3e);
  if (n == "amber" || n == "orange") return juce::Colour(0xffffa31a);
  if (n == "yellow") return juce::Colour(0xffffe14a);
  if (n == "blue") return juce::Colour(0xff4a9dff);
  if (n == "white") return juce::Colour(0xfff2f2f2);
  if (n == "purple" || n == "violet") return juce::Colour(0xffb36bff);
  if (n == "cyan") return juce::Colour(0xff4ae0e0);
  return juce::Colour(0xff4cd964);
}

// "GO: Montre 8" is division "GO" and name "Montre 8".
void splitTarget(const juce::String& full, juce::String& division, juce::String& name) {
  const int i = full.indexOf(": ");
  if (i > 0 && i <= 10) {
    division = full.substring(0, i);
    name = full.substring(i + 2);
  } else {
    division.clear();
    name = full;
  }
}

// What a pad works, named as the pad shows it: "Gt: Principal 8",
// "General 3", "Set" (#1763).
juce::String padTargetName(const MasterpieceProcessor& p, PadTarget t) {
  const auto divisionName = [&p](Id division) {
    for (const auto& d : p.playerCombinations().divisions())
      if (d.divisionId == division) return juce::String::fromUTF8(d.name.c_str());
    return juce::String();
  };
  switch (t.kind) {
    case MidiTargetKind::PlayerGeneral: return TRANS("General %1").replace("%1", juce::String(t.id));
    case MidiTargetKind::PlayerGeneralCancel: return TRANS("General cancel");
    case MidiTargetKind::PlayerDivisional:
      return divisionName(playerDivisionalDivision(t.id)) + ": " +
             TRANS("Divisional %1").replace("%1", juce::String(playerDivisionalPiston(t.id)));
    case MidiTargetKind::PlayerDivisionalCancel: return divisionName(t.id) + ": " + TRANS("Divisional cancel");
    case MidiTargetKind::Setter: return TRANS("Set");
    case MidiTargetKind::StepperPrev: return TRANS("Previous frame");
    case MidiTargetKind::StepperNext: return TRANS("Next frame");
    case MidiTargetKind::StepperFirst: return TRANS("First frame");
    case MidiTargetKind::StepperOff: return TRANS("No frame");
    case MidiTargetKind::StepperLast: return TRANS("Last frame");
    // A name of the player's own first, as the piston itself shows it.
    case MidiTargetKind::PlayerReversible: {
      const auto own = juce::String::fromUTF8(p.playerCombinations().reversibleName(static_cast<int>(t.id)).c_str());
      return own.isNotEmpty() ? own : TRANS("Reversible %1").replace("%1", juce::String(t.id));
    }
    case MidiTargetKind::PlayerScoped: {
      const auto own = juce::String::fromUTF8(p.playerCombinations().scopedName(static_cast<int>(t.id)).c_str());
      return own.isNotEmpty() ? own : TRANS("Scoped piston %1").replace("%1", juce::String(t.id));
    }
    case MidiTargetKind::ScopeShow: return TRANS("Show scope");
    case MidiTargetKind::ScopeSet: return TRANS("Set scope");
    case MidiTargetKind::StepperBack10: return "-10";
    case MidiTargetKind::StepperForward10: return "+10";
    case MidiTargetKind::StepperBack100: return "-100";
    case MidiTargetKind::StepperForward100: return "+100";
    case MidiTargetKind::StepperHundred:
      return TRANS("Frame %1").replace("%1", juce::String::formatted("%02d", static_cast<int>(t.id)));
    default: return MidiEventDialog::targetName(p, t.kind, t.id);
  }
}

// A stop's name on two lines: the name, then its footage ("Nasard" / "2 2/3").
juce::String twoLines(const juce::String& name) {
  juce::StringArray words;
  words.addTokens(name, " ", "");
  words.removeEmptyStrings();
  int first = words.size();
  while (first > 1 && juce::CharacterFunctions::isDigit(words[first - 1][0])) --first;
  if (first == words.size() || first == 0) return name;
  juce::StringArray head, tail;
  for (int i = 0; i < words.size(); ++i) (i < first ? head : tail).add(words[i]);
  return head.joinIntoString(" ") + "\n" + tail.joinIntoString(" ");
}

// Draws lines centred in a pad, the font shrunk until the longest line fits:
// a word is never broken.
float fitSize(const juce::StringArray& lines, juce::Rectangle<float> r, float size, bool bold) {
  float s = size;
  for (; s > 7.0f; s -= 0.5f) {
    const juce::Font f(juce::FontOptions(s, bold ? juce::Font::bold : juce::Font::plain));
    float widest = 0.0f;
    for (const auto& l : lines) widest = std::max(widest, juce::GlyphArrangement::getStringWidth(f, l));
    if (widest <= r.getWidth() - 4.0f && s * 1.15f * static_cast<float>(lines.size()) <= r.getHeight()) break;
  }
  return s;
}

// Draws lines centred in a pad, the font shrunk until the longest line fits:
// a word is never broken. A long first line may go one word per line when
// that gives a larger font.
void drawPadText(juce::Graphics& g, const juce::String& text, juce::Rectangle<float> r, float size, bool bold) {
  juce::StringArray lines;
  lines.addLines(text);
  float s = fitSize(lines, r, size, bold);
  if (!lines.isEmpty() && (lines[0].containsChar(' ') || lines[0].containsChar('-'))) {
    juce::StringArray split;
    // A hyphen breaks a compound word ("Basson-hautbois"), never "II-IV".
    juce::String spaced;
    const juce::String first = lines[0];
    for (int i = 0; i < first.length(); ++i) {
      spaced << juce::String::charToString(first[i]);
      if (first[i] == '-' && i + 1 < first.length() && juce::CharacterFunctions::isLowerCase(first[i + 1])) spaced << " ";
    }
    split.addTokens(spaced, " ", "");
    split.removeEmptyStrings();
    for (int i = 1; i < lines.size(); ++i) split.add(lines[i]);
    const float t = fitSize(split, r, size, bold);
    if (t > s + 0.5f) {
      lines = split;
      s = t;
    }
  }
  // Each line on its own, squeezed sideways when it is still too wide.
  g.setFont(juce::FontOptions(s, bold ? juce::Font::bold : juce::Font::plain));
  const float lineH = s * 1.15f;
  auto row = r.withSizeKeepingCentre(r.getWidth(), lineH * static_cast<float>(lines.size()));
  for (const auto& l : lines)
    g.drawFittedText(l, row.removeFromTop(lineH).toNearestInt(), juce::Justification::centred, 1, 0.55f);
}

enum Group { Stops, Couplers, Tremulants, Pistons, Program, kGroups };

void styleTitle(juce::Label& l) {
  l.setColour(juce::Label::textColourId, kAccent);
  l.setFont(juce::FontOptions(13.0f, juce::Font::bold));
}

void styleSmall(juce::Label& l, juce::Colour c = kDim) {
  l.setColour(juce::Label::textColourId, c);
  l.setFont(juce::FontOptions(12.0f));
}

void styleSegment(juce::TextButton& b, int group) {
  b.setClickingTogglesState(true);
  b.setRadioGroupId(group, juce::dontSendNotification);
  b.setColour(juce::TextButton::buttonOnColourId, kAccent.withAlpha(0.28f));
  b.setColour(juce::TextButton::textColourOnId, kAccent);
}

}  // namespace

// ---- colour swatches

int ColourSwatches::indexAt(juce::Point<int> p) const {
  const int i = p.x / 28;
  return p.x >= 0 && p.y >= 0 && p.y < 24 && i < static_cast<int>(items.size()) && p.x - i * 28 < 24 ? i : -1;
}

void ColourSwatches::paint(juce::Graphics& g) {
  for (size_t i = 0; i < items.size(); ++i) {
    const juce::Rectangle<float> r(static_cast<float>(i) * 28.0f + 1.0f, 1.0f, 22.0f, 22.0f);
    g.setColour(items[i].colour);
    g.fillRoundedRectangle(r, 4.0f);
    if (items[i].value == chosen) {
      g.setColour(tone(juce::Colours::white));
      g.drawRoundedRectangle(r.expanded(0.5f), 4.0f, 2.0f);
    } else {
      g.setColour(tone(kGroupLine));
      g.drawRoundedRectangle(r, 4.0f, 1.0f);
    }
  }
}

void ColourSwatches::mouseUp(const juce::MouseEvent& e) {
  const int i = indexAt(e.getPosition());
  if (i >= 0 && onPick) onPick(items[static_cast<size_t>(i)].value);
}

// ---- the picker

ControlPicker::ControlPicker(MasterpieceProcessor& p, bool controls, juce::String header,
                             std::function<juce::String(MidiTargetKind, Id)> onPick)
    : proc_(p), controls_(controls), onPick_(std::move(onPick)) {
  const auto& model = proc_.organModel();
  if (controls_) {
    for (const auto& [id, c] : model.continuousControls)
      if (c.accessibleForInput || c.imageSetInstanceId != 0) {
        Item it;
        it.kind = MidiTargetKind::ContinuousControl;
        it.id = id;
        splitTarget(MidiEventDialog::targetName(proc_, MidiTargetKind::ContinuousControl, id), it.division, it.name);
        it.dot = juce::Colour(0xff4a9dff);
        items_.push_back(it);
      }
  } else {
    for (const auto& [id, sw] : model.switches) {
      if (!sw.accessibleForInput || sw.computed || proc_.midiSwitchFor(id) != id) continue;
      Item it;
      it.id = id;
      splitTarget(MidiEventDialog::targetName(proc_, MidiTargetKind::Switch, id), it.division, it.name);
      it.group = sw.isCoupler ? Couplers : sw.isTremulant ? Tremulants : !sw.latching ? Pistons : Stops;
      it.dot = it.group == Stops ? namedColour(familyColourName(padFamily(it.name.toStdString())))
                                 : it.group == Couplers ? juce::Colour(0xfff2f2f2) : kDim;
      items_.push_back(it);
    }
  }
  std::sort(items_.begin(), items_.end(), [](const Item& a, const Item& b) { return a.id < b.id; });
  for (const auto& it : items_)
    if (it.division.isNotEmpty() && std::find(divisions_.begin(), divisions_.end(), it.division) == divisions_.end())
      divisions_.push_back(it.division);
  // The program's own buttons, in the order the combinations window shows
  // them (#1763).
  if (!controls_) {
    const auto add = [this](MidiTargetKind kind, Id id, juce::Colour dot) {
      Item it;
      it.kind = kind;
      it.id = id;
      splitTarget(padTargetName(proc_, {kind, id}), it.division, it.name);
      it.group = Program;
      it.dot = dot;
      items_.push_back(it);
    };
    const auto& pc = proc_.playerCombinations();
    const juce::Colour general(0xffe8c36a), cancel(0xffff9a3c), sequencer(0xff4ad0e0);
    for (int n = 1; n <= pc.generalCount(); ++n) add(MidiTargetKind::PlayerGeneral, n, general);
    add(MidiTargetKind::PlayerGeneralCancel, 0, cancel);
    add(MidiTargetKind::Setter, kSetterTarget, juce::Colour(0xffe05050));
    add(MidiTargetKind::StepperPrev, 0, sequencer);
    add(MidiTargetKind::StepperNext, 0, sequencer);
    add(MidiTargetKind::StepperFirst, 0, sequencer);
    add(MidiTargetKind::StepperLast, 0, sequencer);
    add(MidiTargetKind::StepperOff, 0, sequencer);
    for (const auto k : {MidiTargetKind::StepperBack10, MidiTargetKind::StepperForward10, MidiTargetKind::StepperBack100,
                         MidiTargetKind::StepperForward100})
      add(k, 0, sequencer);
    for (int n = 0; n < proc_.frameButtons(); ++n) add(MidiTargetKind::StepperHundred, n, sequencer);
    // As many as the combinations window shows (D#1721).
    for (int n = 1; n <= pc.reversibleCount(); ++n) add(MidiTargetKind::PlayerReversible, n, general);
    for (int n = 1; n <= pc.scopedCount(); ++n) add(MidiTargetKind::PlayerScoped, n, general);
    if (pc.scopedCount() > 0) {
      add(MidiTargetKind::ScopeShow, 0, cancel);
      add(MidiTargetKind::ScopeSet, 0, juce::Colour(0xffe05050));
    }
    for (const auto& d : pc.divisions()) {
      for (int n = 1; n <= pc.divisionalCount(); ++n)
        add(MidiTargetKind::PlayerDivisional, playerDivisionalTarget(d.divisionId, n), general);
      add(MidiTargetKind::PlayerDivisionalCancel, d.divisionId, cancel);
    }
  }

  addAndMakeVisible(header_);
  header_.setText(header, juce::dontSendNotification);
  styleTitle(header_);
  addAndMakeVisible(filter_);
  filter_.setTextToShowWhenEmpty(TRANS("Filter"), kDim);
  filter_.onTextChange = [this] { refilter(); };
  filter_.onReturnKey = [this] {
    const int row = std::max(0, list_.getSelectedRow());
    if (row < static_cast<int>(shown_.size())) pick(shown_[static_cast<size_t>(row)]);
  };
  filter_.onEscapeKey = [this] {
    if (onClose) onClose();
  };
  if (!controls_) {
    const juce::String names[kGroups] = {TRANS("Stops"), TRANS("Couplers"), TRANS("Tremulants"), TRANS("Pistons"),
                                         TRANS("Combinations")};
    for (int g = 0; g < kGroups; ++g) {
      auto* b = tabs_.add(new juce::TextButton(names[g]));
      styleSegment(*b, kTabGroup);
      if (g == Pistons) b->setTooltip(TRANS("The pistons in the sample set's own definition"));
      if (g == Program)
        b->setTooltip(TRANS("The program's generals, divisionals, reversibles, scoped pistons, Set, General cancel and "
                              "sequencer steps"));
      b->setEnabled(std::any_of(items_.begin(), items_.end(), [g](const Item& it) { return it.group == g; }));
      b->setToggleState(g == 0, juce::dontSendNotification);
      b->onClick = [this, g] {
        group_ = g;
        refilter();
      };
      addAndMakeVisible(b);
    }
  }
  {
    auto* all = chips_.add(new juce::TextButton(TRANS("All")));
    styleSegment(*all, kChipGroup);
    all->setToggleState(true, juce::dontSendNotification);
    all->onClick = [this] {
      division_ = 0;
      refilter();
    };
    addAndMakeVisible(all);
    for (size_t d = 0; d < divisions_.size() && d < 8; ++d) {
      auto* b = chips_.add(new juce::TextButton(divisions_[d]));
      styleSegment(*b, kChipGroup);
      b->onClick = [this, d] {
        division_ = static_cast<int>(d) + 1;
        refilter();
      };
      addAndMakeVisible(b);
    }
  }
  addAndMakeVisible(list_);
  list_.setModel(this);
  list_.setRowHeight(24);
  setStyledColour(list_, juce::ListBox::backgroundColourId, kBackground);
  refilter();
  snapshot();
  startTimerHz(8);
  setSize(460, 460);
  juce::MessageManager::callAsync([safe = juce::Component::SafePointer<juce::TextEditor>(&filter_)] {
    if (safe != nullptr && safe->isShowing()) safe->grabKeyboardFocus();
  });
}

ControlPicker::~ControlPicker() {
  stopTimer();
  list_.setModel(nullptr);
}

void ControlPicker::resized() {
  auto r = getLocalBounds().reduced(10);
  header_.setBounds(r.removeFromTop(22));
  r.removeFromTop(4);
  filter_.setBounds(r.removeFromTop(28));
  r.removeFromTop(6);
  if (!tabs_.isEmpty()) {
    auto row = r.removeFromTop(26);
    const int w = row.getWidth() / tabs_.size();
    for (auto* b : tabs_) b->setBounds(row.removeFromLeft(w).reduced(1, 0));
    r.removeFromTop(6);
  }
  {
    auto row = r.removeFromTop(24);
    const juce::Font font(juce::FontOptions(13.0f));
    for (auto* b : chips_) {
      const int w = juce::GlyphArrangement::getStringWidthInt(font, b->getButtonText()) + 18;
      b->setBounds(row.removeFromLeft(std::min(w, row.getWidth())).reduced(1, 0));
    }
    r.removeFromTop(6);
  }
  list_.setBounds(r);
}

void ControlPicker::paint(juce::Graphics& g) { g.fillAll(tone(kGroup)); }

bool ControlPicker::keyPressed(const juce::KeyPress& key) {
  if (key == juce::KeyPress::escapeKey) {
    if (onClose) onClose();
    return true;
  }
  return false;
}

void ControlPicker::setFilter(const juce::String& text) {
  filter_.setText(text, false);
  refilter();
}

void ControlPicker::refilter() {
  shown_.clear();
  const juce::String f = filter_.getText().trim();
  for (size_t i = 0; i < items_.size(); ++i) {
    const auto& it = items_[i];
    if (!controls_ && it.group != group_) continue;
    if (division_ > 0 && it.division != divisions_[static_cast<size_t>(division_ - 1)]) continue;
    if (f.isNotEmpty() && !it.name.containsIgnoreCase(f)) continue;
    shown_.push_back(i);
  }
  list_.updateContent();
  list_.selectRow(0);
  list_.repaint();
}

int ControlPicker::getNumRows() { return static_cast<int>(shown_.size()); }

void ControlPicker::paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) {
  if (row < 0 || row >= static_cast<int>(shown_.size())) return;
  const auto& it = items_[shown_[static_cast<size_t>(row)]];
  if (selected) g.fillAll(tone(juce::Colour(0xff2f3644)));
  g.setColour(tone(it.dot));
  g.fillEllipse(8.0f, static_cast<float>(height) / 2.0f - 4.0f, 8.0f, 8.0f);
  g.setColour(tone(kText));
  g.setFont(juce::FontOptions(14.0f));
  g.drawText(it.name, 24, 0, width - 90, height, juce::Justification::centredLeft, true);
  g.setColour(tone(kDim));
  g.setFont(juce::FontOptions(12.0f));
  g.drawText(it.division, width - 70, 0, 62, height, juce::Justification::centredRight, true);
}

void ControlPicker::listBoxItemDoubleClicked(int row, const juce::MouseEvent&) {
  if (row >= 0 && row < static_cast<int>(shown_.size())) pick(shown_[static_cast<size_t>(row)]);
}

void ControlPicker::returnKeyPressed(int row) {
  if (row >= 0 && row < static_cast<int>(shown_.size())) pick(shown_[static_cast<size_t>(row)]);
}

void ControlPicker::pick(size_t item) {
  if (item >= items_.size() || !onPick_) return;
  const juce::String next = onPick_(items_[item].kind, items_[item].id);
  if (next.isEmpty()) {
    if (onClose) onClose();
    return;
  }
  header_.setText(next, juce::dontSendNotification);
  filter_.clear();
  refilter();
  snapshot();
  if (filter_.isShowing()) filter_.grabKeyboardFocus();
}

void ControlPicker::snapshot() {
  engaged_.clear();
  if (controls_) return;
  for (const auto& it : items_)
    if (it.kind == MidiTargetKind::Switch) engaged_.emplace_back(it.id, proc_.shownSwitchEngaged(it.id));
}

void ControlPicker::timerCallback() {
  if (proc_.organLoading()) return;  // its window closes
  // A stop clicked on the console while the picker is open: that one.
  for (auto& [id, was] : engaged_) {
    if (proc_.shownSwitchEngaged(id) == was) continue;
    for (size_t i = 0; i < items_.size(); ++i)
      if (items_[i].kind == MidiTargetKind::Switch && items_[i].id == id) {
        pick(i);
        return;
      }
  }
}

// ---- the panel

ControllersPanel::ControllersPanel(MasterpieceProcessor& p)
    : proc_(p), profiles_(loadProfiles()) {
  addAndMakeVisible(deviceName_);
  deviceName_.setText(TRANS("Device"), juce::dontSendNotification);
  deviceName_.setColour(juce::Label::textColourId, kDim);
  addAndMakeVisible(device_);
  device_.onChange = [this] {
    picked_ = true;
    const int id = device_.getSelectedId();
    if (id >= kUnitIds)
      chooseUnit(static_cast<size_t>(id - kUnitIds));
    else
      choose(id - 1);
  };
  addAndMakeVisible(outputName_);
  outputName_.setText(TRANS("Lights on"), juce::dontSendNotification);
  outputName_.setColour(juce::Label::textColourId, kDim);
  addAndMakeVisible(output_);
  output_.onChange = [this] {
    picked_ = true;
    bindDevice();
    showSelection();
    repaint();
  };

  addAndMakeVisible(setUp_);
  setUp_.setButtonText(TRANS("Set up device"));
  setUp_.setTooltip(TRANS("Puts the device in the mode where the program lights its pads, now and at every organ load"));
  setUp_.onClick = [this] {
    if (const auto* pr = profile()) proc_.setUpDevice(*pr, output());
  };
  addAndMakeVisible(faders_);
  faders_.setButtonText(TRANS("Faders"));
  faders_.setClickingTogglesState(true);
  faders_.setTooltip(TRANS("Switches the device between the stop pads and its faders"));
  faders_.onClick = [this] {
    const auto* pr = profile();
    if (pr == nullptr) return;
    if (faders_.getToggleState())
      proc_.showDeviceFaders(*pr, faderOutput());
    else
      proc_.setUpDevice(*pr, output());
    selected_.clear();
    fader_ = -1;
    showSelection();
    repaint();
  };
  addAndMakeVisible(open_);
  open_.setButtonText(TRANS("Add a device file..."));
  open_.setTooltip(TRANS("A device file describes a controller the program does not know yet: its pads, buttons, "
                         "faders and colours. The devices in the list need none."));
  open_.onClick = [this] { openProfile(); };
  addAndMakeVisible(undo_);
  undo_.setButtonText(TRANS("Undo"));
  undo_.setTooltip(TRANS("Puts every pad and fader back as it was when this window opened"));
  undo_.setEnabled(false);
  undo_.onClick = [this] { undo(); };

  addAndMakeVisible(hint_);
  styleSmall(hint_);
  hint_.setText(TRANS("Click a pad, a button or a fader; double-click to choose what it works. Saved with this organ."),
                juce::dontSendNotification);

  // The selection.
  for (auto* l : {&selTitle_, &autoTitle_}) {
    addAndMakeVisible(*l);
    styleTitle(*l);
  }
  addAndMakeVisible(selNames_);
  styleSmall(selNames_, kText);
  selNames_.setFont(juce::FontOptions(13.0f));
  selNames_.setJustificationType(juce::Justification::topLeft);
  addAndMakeVisible(selDetail_);
  styleSmall(selDetail_);
  for (auto* l : {&onLabel_, &offLabel_, &padsLabel_, &coloursLabel_}) {
    addAndMakeVisible(*l);
    styleSmall(*l);
  }
  onLabel_.setText(TRANS("ON"), juce::dontSendNotification);
  offLabel_.setText(TRANS("OFF"), juce::dontSendNotification);
  padsLabel_.setText(TRANS("PADS"), juce::dontSendNotification);
  coloursLabel_.setText(TRANS("COLOURS"), juce::dontSendNotification);
  autoTitle_.setText(TRANS("AUTOMATIC LAYOUT"), juce::dontSendNotification);
  addAndMakeVisible(onSwatches_);
  addAndMakeVisible(offSwatches_);
  onSwatches_.onPick = [this](int v) { colourSelection(true, v); };
  offSwatches_.onPick = [this](int v) { colourSelection(false, v); };

  addAndMakeVisible(assign_);
  assign_.setButtonText(TRANS("Assign..."));
  assign_.onClick = [this] { openPicker(); };
  addAndMakeVisible(clear_);
  clear_.setButtonText(TRANS("Clear"));
  clear_.onClick = [this] {
    const auto* pr = profile();
    if (pr == nullptr) return;
    if (fader_ >= 0) proc_.assignDeviceFader(*pr, pr->faders[static_cast<size_t>(fader_)], 0, faderOutput());
    for (size_t i : selected_) proc_.assignDevicePad(*pr, pr->pads[i], 0, {});
    edited();
    showSelection();
    repaint();
  };
  addAndMakeVisible(copy_);
  copy_.setButtonText(TRANS("Copy colours"));
  copy_.onClick = [this] {
    const auto* pr = profile();
    if (pr == nullptr) return;
    for (size_t i : selected_)
      if (pr->targetOf(proc_.midiMap(), pr->pads[i]).valid()) {
        copiedOn_ = pr->lampOf(proc_.midiMap(), pr->pads[i]);
        copiedOff_ = pr->offOf(proc_.midiMap(), pr->pads[i]);
        break;
      }
    showSelection();
  };
  addAndMakeVisible(paste_);
  paste_.setButtonText(TRANS("Paste colours"));
  paste_.onClick = [this] {
    const auto* pr = profile();
    if (pr == nullptr || copiedOn_ < 0 || unbound_) return;
    for (size_t i : selected_)
      proc_.colourDevicePad(*pr, pr->pads[i], output(), copiedOn_, copiedOff_);
    edited();
    showSelection();
    repaint();
  };
  addAndMakeVisible(find_);
  find_.setButtonText(TRANS("Find on device"));
  find_.setTooltip(TRANS("Press a pad or move a fader on the device to select it here"));
  find_.onClick = [this] {
    if (finding_) {
      endFinding();
      return;
    }
    finding_ = true;
    listen_ = proc_.beginMidiListen();
    find_.setButtonText(TRANS("Press a pad..."));
  };

  // The automatic layout.
  for (auto* b : {&perRow_, &inOrder_}) {
    addAndMakeVisible(*b);
    styleSegment(*b, kPerRowGroup);
  }
  perRow_.setButtonText(TRANS("One division per row"));
  inOrder_.setButtonText(TRANS("Fill in order"));
  perRow_.setToggleState(true, juce::dontSendNotification);
  for (auto* b : {&byFamily_, &byDivision_, &oneColour_}) {
    addAndMakeVisible(*b);
    styleSegment(*b, kColourGroup);
  }
  byFamily_.setButtonText(TRANS("By family"));
  byDivision_.setButtonText(TRANS("By division"));
  oneColour_.setButtonText(TRANS("One colour"));
  byFamily_.setToggleState(true, juce::dontSendNotification);
  addAndMakeVisible(assignAll_);
  assignAll_.setButtonText(TRANS("Assign every stop"));
  assignAll_.setColour(juce::TextButton::buttonColourId, kAccent.withAlpha(0.22f));
  assignAll_.setColour(juce::TextButton::textColourOffId, kAccent);
  assignAll_.onClick = [this] {
    const auto* pr = profile();
    if (pr == nullptr || unbound_) return;
    using C = MasterpieceProcessor::DeviceColouring;
    const C colouring = byDivision_.getToggleState() ? C::ByDivision : oneColour_.getToggleState() ? C::One : C::ByFamily;
    const int n = proc_.autoAssignDevice(*pr, output(), colouring, perRow_.getToggleState());
    edited();
    hint_.setText(TRANS("%1 stops on the pads.").replace("%1", juce::String(n)), juce::dontSendNotification);
    showSelection();
    repaint();
  };

  setSize(1180, 720);
  fillOutputs();
  fillDevices();
  // The first device plugged in, when a device file knows its port.
  if (!units_.empty())
    chooseUnit(0);
  else
    choose(0);
  markOpened();
  startTimerHz(5);
}

ControllersPanel::~ControllersPanel() {
  stopTimer();
  pickerWindow_.reset();
  endFinding();
}

juce::File ControllersPanel::profilesFolder() { return dataFolder().getChildFile("controllers"); }

std::vector<DeviceProfile> ControllersPanel::loadProfiles() {
  std::vector<DeviceProfile> out = MasterpieceProcessor::standardDeviceProfiles();
  auto files = profilesFolder().findChildFiles(juce::File::findFiles, false, "*.xml;*.txt");
  files.sort();
  // A player's file of the same name takes the place of the one that came
  // with the program.
  for (const auto& f : files)
    if (auto p = readProfile(f)) {
      const auto same = std::find_if(out.begin(), out.end(), [&](const DeviceProfile& d) { return d.name == p->name; });
      if (same != out.end())
        *same = std::move(*p);
      else
        out.push_back(std::move(*p));
    }
  return out;
}

std::optional<DeviceProfile> ControllersPanel::readProfile(const juce::File& f, std::string* why) {
  DeviceProfile p;
  const std::string text = f.loadFileAsString().toStdString();
  const bool ok = f.hasFileExtension("xml") ? DeviceProfile::parseXml(text, p, why) : DeviceProfile::parse(text, p, why);
  if (!ok) return std::nullopt;
  return p;
}

juce::Colour ControllersPanel::padColour(const DeviceProfile& profile, int lamp) {
  // A device with a palette shows the colour it lights.
  if (!profile.palette.empty() && lamp >= 0) {
    const juce::Colour c(0xff000000u | profile.paletteColour(lamp));
    // Black on the device is a dark pad on the screen.
    return c.getPerceivedBrightness() < 0.04f ? kPadOff : c;
  }
  for (const auto& [name, value] : profile.colours)
    if (value == lamp) return namedColour(name);
  return namedColour("green");
}

void ControllersPanel::fillDevices() {
  // The devices plugged in first, one entry for each (a Launchpad's MIDI
  // and DAW ports are one device), then every model.
  std::vector<std::string> ports;
  for (const auto& name : proc_.openMidiOutputLabels()) ports.push_back(name.toStdString());
  units_ = DeviceProfile::units(profiles_, ports);
  inputs_ = proc_.midiDevices().size();
  device_.clear(juce::dontSendNotification);
  std::map<int, int> seenOfProfile;
  for (size_t i = 0; i < units_.size(); ++i) {
    const auto& u = units_[i];
    const int n = ++seenOfProfile[u.profile];
    juce::String label = juce::String::fromUTF8(profiles_[static_cast<size_t>(u.profile)].name.c_str());
    if (n > 1) label << " " << n;
    label << "  (" << juce::String::fromUTF8(u.padPort.c_str()) << ")";
    device_.addItem(label, kUnitIds + static_cast<int>(i));
  }
  if (!units_.empty()) device_.addSeparator();
  for (size_t i = 0; i < profiles_.size(); ++i)
    device_.addItem(juce::String::fromUTF8(profiles_[i].name.c_str()), static_cast<int>(i) + 1);
}

void ControllersPanel::chooseUnit(size_t index) {
  if (index >= units_.size()) return;
  const auto& u = units_[index];
  choose(u.profile);
  chooseOutput(juce::String::fromUTF8(u.padPort.c_str()));
  faderOutput_ = u.faderPort;
  device_.setSelectedId(kUnitIds + static_cast<int>(index), juce::dontSendNotification);
  bindDevice();
  showSelection();
  repaint();
}

bool ControllersPanel::bindDevice() {
  unbound_ = false;
  if (chosen_ < 0 || chosen_ >= static_cast<int>(profiles_.size())) return true;
  auto& p = profiles_[static_cast<size_t>(chosen_)];
  if (!p.ownDevice) return true;
  const int id = proc_.inputIdForDevice(p, output());
  p.bindTo(id);
  unbound_ = id == 0;
  hint_.setText(unbound_ ? TRANS("Turn on the %1 input in the MIDI settings. Its keys work stops only from the %1 itself.")
                               .replace("%1", juce::String::fromUTF8(p.name.c_str()))
                         : TRANS("Click a key; double-click to choose what it works. Saved with this organ."),
                juce::dontSendNotification);
  return !unbound_;
}

void ControllersPanel::fillOutputs() {
  outputs_ = proc_.openMidiOutputLabels();
  output_.clear(juce::dontSendNotification);
  output_.addItem(TRANS("Every output"), 1);
  for (int i = 0; i < outputs_.size(); ++i) output_.addItem(outputs_[i], i + 2);
  output_.setSelectedId(1, juce::dontSendNotification);
}

void ControllersPanel::chooseOutput(const juce::String& label) {
  int at = 0;  // every output
  for (int i = 1; i < output_.getNumItems(); ++i)
    if (output_.getItemText(i) == label) at = i;
  if (at == 0 && label.isNotEmpty()) {
    // Taken out for now: its lights are still sent there once it is back.
    at = output_.getNumItems();
    output_.addItem(label, at + 1);
  }
  output_.setSelectedItemIndex(at, juce::dontSendNotification);
}

void ControllersPanel::followPorts() {
  if (proc_.openMidiOutputLabels() == outputs_ && proc_.midiDevices().size() == inputs_) return;
  if (device_.isPopupActive() || output_.isPopupActive()) return;
  const bool wasUnit = device_.getSelectedId() >= kUnitIds;
  juce::String wanted = output_.getSelectedId() > 1 ? output_.getText() : juce::String();
  fillOutputs();
  fillDevices();
  // Nothing chosen or touched yet: the device that was just plugged in.
  if (!picked_ && selected_.empty() && fader_ < 0 && changed_.empty() && !units_.empty()) {
    chooseUnit(0);
    return;
  }
  // The device chosen, on the output it was on, and the output as it was.
  size_t unit = units_.size();
  for (size_t i = 0; i < units_.size(); ++i)
    if (units_[i].profile == chosen_ &&
        (unit == units_.size() || juce::String::fromUTF8(units_[i].padPort.c_str()) == wanted))
      unit = i;
  if (unit < units_.size()) {
    if (!wasUnit && wanted.isEmpty()) wanted = juce::String::fromUTF8(units_[unit].padPort.c_str());
    faderOutput_ = units_[unit].faderPort;
  }
  device_.setSelectedId(unit < units_.size() ? kUnitIds + static_cast<int>(unit) : chosen_ + 1,
                        juce::dontSendNotification);
  chooseOutput(wanted);
  bindDevice();
  showSelection();
}

std::string ControllersPanel::output() const {
  return output_.getSelectedId() > 1 ? output_.getText().toStdString() : std::string();
}

void ControllersPanel::choose(int index) {
  if (index < 0 || index >= static_cast<int>(profiles_.size())) return;
  chosen_ = index;
  device_.setSelectedId(index + 1, juce::dontSendNotification);
  faderOutput_.clear();
  const auto& p = profiles_[static_cast<size_t>(index)];
  setUp_.setEnabled(!p.init.empty());
  faders_.setToggleState(false, juce::dontSendNotification);
  // The output the device shows up on, when one is open.
  for (int i = 0; i < output_.getNumItems(); ++i)
    if (i > 0 && p.matchesPort(output_.getItemText(i).toStdString())) {
      output_.setSelectedItemIndex(i, juce::dontSendNotification);
      break;
    }
  onSwatches_.items.clear();
  offSwatches_.items.clear();
  offSwatches_.items.push_back({kPadOff, 0, TRANS("Dark")});
  for (const auto& [name, value] : p.colours) {
    const auto n = juce::String::fromUTF8(name.c_str());
    onSwatches_.items.push_back({padColour(p, value), value, n});
    offSwatches_.items.push_back({padColour(p, value), value, n});
  }
  selected_.clear();
  fader_ = -1;
  pickerWindow_.reset();
  faders_.setEnabled(std::any_of(p.faders.begin(), p.faders.end(), [&](const DeviceFader& f) { return overPads(f); }));
  // A device without lamps has no colours to choose.
  for (juce::Component* c : std::initializer_list<juce::Component*>{&coloursLabel_, &byFamily_, &byDivision_, &oneColour_})
    c->setVisible(p.lights);
  if (!p.ownDevice)
    hint_.setText(TRANS("Click a pad, a button or a fader; double-click to choose what it works. Saved with this organ."),
                  juce::dontSendNotification);
  bindDevice();
  layoutDevice();
  showSelection();
  repaint();
}

const DeviceProfile* ControllersPanel::profile() const {
  return chosen_ >= 0 && chosen_ < static_cast<int>(profiles_.size()) ? &profiles_[static_cast<size_t>(chosen_)]
                                                                       : nullptr;
}

std::string ControllersPanel::faderOutput() const { return faderOutput_.empty() ? output() : faderOutput_; }

bool ControllersPanel::overPads(const DeviceFader& f) const {
  // A fader drawn over the pads (a Launchpad's fader layout) shows only
  // while the faders are on; one beside them (an APC mini's) always.
  const auto* p = profile();
  if (p == nullptr) return false;
  for (const auto& pad : p->pads)
    if (pad.row == f.row && pad.col == f.column) return true;
  return false;
}

void ControllersPanel::layoutDevice() {
  const auto* p = profile();
  if (p == nullptr || p->rows <= 0 || p->cols <= 0 || getWidth() <= kSide) return;
  // A row of faders beside the pads is taller than a row of pads.
  std::vector<float> weight(static_cast<size_t>(p->rows), 1.0f);
  for (const auto& f : p->faders) {
    if (overPads(f) || f.horizontal || f.row < 0 || f.row >= p->rows) continue;
    const bool padsThere =
        std::any_of(p->pads.begin(), p->pads.end(), [&](const DevicePad& d) { return d.row == f.row; });
    if (!padsThere) {
      auto& w = weight[static_cast<size_t>(f.row)];
      w = std::max(w, f.shape == ControlShape::Fader ? 2.8f : 1.6f);
    }
  }
  float rows = 0.0f;
  for (float w : weight) rows += w;
  const juce::Rectangle<float> area(kEdge + 48.0f, static_cast<float>(kTop),
                                    static_cast<float>(getWidth() - kSide - 3 * kEdge - 48),
                                    static_cast<float>(getHeight() - kTop - 40));
  const float cols = static_cast<float>(p->cols) + 0.8f;
  cell_ = std::min({area.getWidth() / cols, area.getHeight() / (rows + 0.8f), 66.0f});
  case_ = juce::Rectangle<float>(area.getX() + (area.getWidth() - cell_ * cols) / 2.0f, area.getY(), cell_ * cols,
                                 cell_ * (rows + 0.8f));
  x0_ = case_.getX() + cell_ * 0.4f;
  rowY_.assign(weight.size(), 0.0f);
  rowH_.assign(weight.size(), 0.0f);
  float y = case_.getY() + cell_ * 0.4f;
  for (size_t r = 0; r < weight.size(); ++r) {
    rowY_[r] = y;
    rowH_[r] = weight[r] * cell_;
    y += rowH_[r];
  }
}

juce::Rectangle<float> ControllersPanel::padBounds(int row, int col) const {
  if (row < 0 || row >= static_cast<int>(rowY_.size())) return {};
  return juce::Rectangle<float>(x0_ + static_cast<float>(col) * cell_, rowY_[static_cast<size_t>(row)], cell_, cell_)
      .reduced(cell_ * 0.06f);
}

juce::Rectangle<float> ControllersPanel::padBounds(const DevicePad& pad) const {
  const auto b = padBounds(pad.row, pad.col);
  return pad.shape == PadShape::BlackKey ? b.translated(cell_ / 2.0f, 0.0f) : b;
}

juce::Rectangle<float> ControllersPanel::faderBounds(size_t index) const {
  const auto* p = profile();
  if (p == nullptr || index >= p->faders.size()) return {};
  const auto& f = p->faders[index];
  if (f.row < 0 || f.row >= static_cast<int>(rowY_.size())) return {};
  const float x = x0_ + static_cast<float>(f.column) * cell_, top = rowY_[static_cast<size_t>(f.row)];
  if (f.horizontal)
    return juce::Rectangle<float>(x, top, cell_ * static_cast<float>(f.length), cell_).reduced(cell_ * 0.06f);
  float h = 0.0f;
  for (int k = 0; k < std::max(1, f.length) && f.row + k < static_cast<int>(rowH_.size()); ++k)
    h += rowH_[static_cast<size_t>(f.row + k)];
  return juce::Rectangle<float>(x, top, cell_, h).reduced(cell_ * 0.06f);
}

void ControllersPanel::resized() {
  auto r = getLocalBounds().reduced(kEdge);
  auto top = r.removeFromTop(kRow);
  deviceName_.setBounds(top.removeFromLeft(roomFor(deviceName_, 60)));
  device_.setBounds(top.removeFromLeft(280));
  top.removeFromLeft(12);
  outputName_.setBounds(top.removeFromLeft(roomFor(outputName_, 70)));
  output_.setBounds(top.removeFromLeft(280));
  r.removeFromTop(6);
  auto second = r.removeFromTop(kRow);
  layAcross(second, 8,
            {{&setUp_, roomFor(setUp_, 150, kRow)},
             {&faders_, roomFor(faders_, 90, kRow)},
             {&open_, roomFor(open_, 170, kRow)},
             {&undo_, roomFor(undo_, 90, kRow)}});
  hint_.setBounds(getLocalBounds().removeFromBottom(30).reduced(kEdge, 4));

  const int sx = getWidth() - kSide - kEdge, w = kSide - 28, half = w / 2 - 4, third = w / 3;
  int y = kTop;
  selectionBox_ = {sx, y, kSide, 338};
  selTitle_.setBounds(sx + 10, y + 10, w, 20);
  selNames_.setBounds(sx + 10, y + 34, w, 40);
  selDetail_.setBounds(sx + 10, y + 74, w, 18);
  onLabel_.setBounds(sx + 10, y + 100, w, 16);
  onSwatches_.setBounds(sx + 14, y + 118, w, 24);
  offLabel_.setBounds(sx + 10, y + 148, w, 16);
  offSwatches_.setBounds(sx + 14, y + 166, w, 24);
  assign_.setBounds(sx + 14, y + 206, half, 28);
  clear_.setBounds(sx + 14 + half + 8, y + 206, half, 28);
  copy_.setBounds(sx + 14, y + 242, half, 28);
  paste_.setBounds(sx + 14 + half + 8, y + 242, half, 28);
  find_.setBounds(sx + 14, y + 292, w, 28);
  y += 352;
  autoBox_ = {sx, y, kSide, 196};
  autoTitle_.setBounds(sx + 10, y + 10, w, 20);
  padsLabel_.setBounds(sx + 10, y + 36, w, 16);
  perRow_.setBounds(sx + 14, y + 54, half + 24, 28);
  inOrder_.setBounds(sx + 14 + half + 28, y + 54, half - 20, 28);
  coloursLabel_.setBounds(sx + 10, y + 90, w, 16);
  byFamily_.setBounds(sx + 14, y + 108, third - 4, 28);
  byDivision_.setBounds(sx + 14 + third, y + 108, third - 4, 28);
  oneColour_.setBounds(sx + 14 + 2 * third, y + 108, third - 4, 28);
  assignAll_.setBounds(sx + 14, y + 152, w, 30);
  layoutDevice();
}

int ControllersPanel::lampForColour(const char* name) const {
  const auto* p = profile();
  if (p == nullptr) return -1;
  for (const auto& [cn, value] : p->colours)
    if (juce::String(name).equalsIgnoreCase(juce::String::fromUTF8(cn.c_str()))) return value;
  return p->lampOn;
}

int ControllersPanel::lampForTarget(PadTarget t) const {
  switch (t.kind) {
    case MidiTargetKind::Switch: return lampForName(MidiEventDialog::targetName(proc_, t.kind, t.id));
    case MidiTargetKind::Setter:
    case MidiTargetKind::ScopeSet: return lampForColour("Red");
    case MidiTargetKind::ScopeShow:
    case MidiTargetKind::PlayerGeneralCancel:
    case MidiTargetKind::PlayerDivisionalCancel: return lampForColour("Orange");
    default: return lampForColour("Yellow");
  }
}

void ControllersPanel::edited() {
  const auto* p = profile();
  if (p == nullptr) return;
  const auto console = [](const DeviceProfile& d) { return d.pads.empty() ? 0 : d.pads.front().deviceId; };
  auto it = std::find_if(changed_.begin(), changed_.end(), [&](const Changed& c) {
    return c.device.name == p->name && console(c.device) == console(*p);
  });
  if (it == changed_.end()) it = changed_.insert(changed_.end(), Changed{*p, {}});
  for (const auto& o : {output(), faderOutput()})
    if (!o.empty() && std::find(it->outputs.begin(), it->outputs.end(), o) == it->outputs.end())
      it->outputs.push_back(o);
  undo_.setEnabled(true);
}

void ControllersPanel::undo() {
  if (!canUndo()) return;
  proc_.editMidiMapKeepingSent([this](MidiMap& map) {
    for (const auto& c : changed_) c.device.putBack(map, opened_, c.outputs);
  });
  changed_.clear();
  undo_.setEnabled(false);
  showSelection();
  repaint();
}

void ControllersPanel::markOpened() {
  if (proc_.organLoading()) return;  // the map is the loader's; the timer comes back to it
  MidiMap now;
  {
    const MasterpieceProcessor::AudioLock lock(proc_);
    now = proc_.midiMap();
  }
  opened_ = std::move(now);
  loads_ = proc_.organLoads();
  changed_.clear();
  undo_.setEnabled(false);
}

void ControllersPanel::assignSelected(PadTarget target) {
  for (size_t i : selected_) assignPad(i, target);
  showSelection();
  repaint();
}

int ControllersPanel::lampForName(const juce::String& name) const {
  const auto* p = profile();
  if (p == nullptr) return -1;
  juce::String division, stop;
  splitTarget(name, division, stop);
  const juce::String want = familyColourName(padFamily(stop.toStdString()));
  for (const auto& [cn, value] : p->colours)
    if (want.equalsIgnoreCase(juce::String::fromUTF8(cn.c_str()))) return value;
  return p->lampOn;
}

void ControllersPanel::paint(juce::Graphics& g) {
  g.fillAll(tone(kBackground));
  for (const auto& box : {selectionBox_, autoBox_}) {
    g.setColour(tone(kGroup));
    g.fillRoundedRectangle(box.toFloat(), 8.0f);
    g.setColour(tone(kGroupLine));
    g.drawRoundedRectangle(box.toFloat().reduced(0.5f), 8.0f, 1.0f);
  }
  const auto* pp = profile();
  if (pp == nullptr || rowY_.empty() || proc_.organLoading()) return;
  const auto& p = *pp;
  const auto& map = proc_.midiMap();
  const bool fadersShown = faders_.getToggleState();

  // The case, with the device's name printed on it.
  g.setColour(kCase);
  g.fillRoundedRectangle(case_, cell_ * 0.3f);
  g.setColour(kCaseLine);
  g.drawRoundedRectangle(case_.reduced(0.75f), cell_ * 0.3f, 1.5f);
  g.setColour(kDim.withAlpha(0.6f));
  g.setFont(juce::FontOptions(11.0f));
  g.drawText(juce::String::fromUTF8(p.name.c_str()), case_.withTop(case_.getBottom() - cell_ * 0.4f).reduced(cell_ * 0.4f, 0.0f),
             juce::Justification::centredRight);

  // Each row's division, where all its stops share one.
  std::vector<std::set<juce::String>> rowDivisions(rowY_.size());
  const float font = juce::jlimit(9.0f, 13.0f, cell_ * 0.18f);
  for (size_t i = 0; i < p.pads.size(); ++i) {
    const auto& pad = p.pads[i];
    if (fadersShown && pad.shape == PadShape::Square) continue;
    const auto b = padBounds(pad);
    if (b.isEmpty()) continue;
    const PadTarget target = p.targetOf(map, pad);
    const bool sw = target.valid();
    juce::String division, name;
    if (sw) splitTarget(padTargetName(proc_, target), division, name);
    if (target.kind == MidiTargetKind::Switch && takesStops(pad.shape))
      rowDivisions[static_cast<size_t>(pad.row)].insert(division);
    juce::Colour fill = pad.shape == PadShape::Square     ? kPadFree
                        : pad.shape == PadShape::WhiteKey ? kKeyWhite
                        : pad.shape == PadShape::BlackKey ? kKeyBlack
                                                          : kPadOff;
    if (sw) {
      if (proc_.targetLit(target)) {
        const int lamp = p.lampOf(map, pad);
        fill = padColour(p, lamp >= 0 ? lamp : p.lampOn);
      } else if (pad.shape == PadShape::WhiteKey || pad.shape == PadShape::BlackKey) {
        // A key keeps its colour while its stop is off.
      } else {
        fill = kPadOff.brighter(0.15f);
        const int off = p.offOf(map, pad);
        if (off > 0 && off != p.lampOff) fill = padColour(p, off);
      }
    }
    juce::Rectangle<float> shape = b;
    g.setColour(fill);
    if (pad.shape == PadShape::Round) {
      shape = b.withSizeKeepingCentre(b.getWidth() * 0.84f, b.getHeight() * 0.62f);
      g.fillRoundedRectangle(shape, shape.getHeight() / 2.0f);
      g.setColour(kCaseLine);
      g.drawRoundedRectangle(shape, shape.getHeight() / 2.0f, 1.0f);
    } else if (pad.shape == PadShape::Logo) {
      shape = b.reduced(b.getWidth() * 0.2f);
      g.fillRoundedRectangle(shape, 3.0f);
    } else {
      g.fillRoundedRectangle(b, cell_ * 0.1f);
      if (!sw) {
        g.setColour(kGroupLine);
        g.drawRoundedRectangle(b.reduced(0.5f), cell_ * 0.1f, 1.0f);
      }
    }
    if (std::find(selected_.begin(), selected_.end(), i) != selected_.end()) {
      g.setColour(kAccent);
      g.drawRoundedRectangle(shape.expanded(2.5f), cell_ * 0.12f, 2.5f);
    }
    if (sw) {
      g.setColour(fill.getPerceivedBrightness() > 0.55f ? juce::Colour(0xff101318) : kText);
      drawPadText(g, twoLines(name), shape.reduced(2.0f), font, true);
    } else if (!pad.label.empty()) {
      g.setColour(fill.getPerceivedBrightness() > 0.55f ? juce::Colour(0xff5a606b) : juce::Colour(0xffaab1bd));
      drawPadText(g, juce::String::fromUTF8(pad.label.c_str()), shape.reduced(2.0f),
                  juce::jlimit(8.0f, 11.0f, cell_ * 0.15f), false);
    }
  }
  g.setFont(juce::FontOptions(12.0f, juce::Font::bold));
  g.setColour(tone(kDim));
  for (size_t r = 0; r < rowDivisions.size(); ++r)
    if (rowDivisions[r].size() == 1 && rowDivisions[r].begin()->isNotEmpty())
      g.drawText(*rowDivisions[r].begin(), juce::Rectangle<float>(case_.getX() - 50.0f, rowY_[r], 44.0f, cell_),
                 juce::Justification::centredRight);

  // The continuous controls, each drawn as what it is where it is.
  for (size_t i = 0; i < p.faders.size(); ++i) {
    const auto& f = p.faders[i];
    const bool over = overPads(f);
    if (over && !fadersShown) continue;
    auto b = faderBounds(i);
    if (b.isEmpty()) continue;
    const Id c = p.controlOf(map, f);
    const int value = c != 0 ? proc_.continuousControlValue(c) : 0;
    const float v = static_cast<float>(value) / 127.0f;
    const juce::Colour lit = c != 0 ? juce::Colour(0xff4a9dff) : kPadOff;
    juce::String name = TRANS("Free");
    if (c != 0) {
      juce::String division;
      splitTarget(MidiEventDialog::targetName(proc_, MidiTargetKind::ContinuousControl, c), division, name);
    }
    const bool selected = static_cast<int>(i) == fader_;
    juce::Rectangle<float> label;
    if (over) {
      // A column of pads lit up to the position, as the device shows it.
      const int cells = std::max(1, f.length);
      const float step = (f.horizontal ? b.getWidth() : b.getHeight()) / static_cast<float>(cells);
      const int on = static_cast<int>(std::lround(v * static_cast<float>(cells)));
      for (int k = 0; k < cells; ++k) {
        const auto r = f.horizontal ? b.withX(b.getX() + static_cast<float>(k) * step).withWidth(step)
                                    : b.withY(b.getBottom() - static_cast<float>(k + 1) * step).withHeight(step);
        g.setColour(k < on ? lit : kPadOff);
        g.fillRoundedRectangle(r.reduced(cell_ * 0.06f), cell_ * 0.1f);
      }
      label = f.horizontal ? b : b.withY(b.getBottom() - step).withHeight(step);
      if (selected) {
        g.setColour(kAccent);
        g.drawRoundedRectangle(b.expanded(2.0f), 6.0f, 2.0f);
      }
    } else if (f.shape == ControlShape::Fader) {
      // A linear fader: its slot, tick marks and cap; its name under it.
      label = b.removeFromBottom(30.0f);
      const auto slot = b.withSizeKeepingCentre(5.0f, std::max(10.0f, b.getHeight() - 16.0f));
      g.setColour(juce::Colour(0xff05060a));
      g.fillRoundedRectangle(slot, 2.5f);
      g.setColour(kGroupLine);
      for (int k = 1; k < 10; ++k) {
        const float ty = slot.getY() + slot.getHeight() * static_cast<float>(k) / 10.0f;
        g.drawLine(slot.getX() - 10.0f, ty, slot.getX() - 5.0f, ty);
      }
      const float y = slot.getBottom() - slot.getHeight() * v;
      const auto cap =
          juce::Rectangle<float>(std::min(30.0f, b.getWidth() * 0.6f), 12.0f).withCentre({b.getCentreX(), y});
      g.setColour(c != 0 ? juce::Colour(0xffd8dbe0) : kDim.darker(0.4f));
      g.fillRoundedRectangle(cap, 2.0f);
      g.setColour(juce::Colour(0xff101318));
      g.drawLine(cap.getX() + 3.0f, y, cap.getRight() - 3.0f, y, 1.5f);
      if (selected) {
        g.setColour(kAccent);
        g.drawRoundedRectangle(cap.expanded(2.5f), 3.0f, 2.0f);
      }
    } else {
      // A knob: its dial and the arc of its position; an encoder's has no ends.
      label = b.removeFromBottom(std::min(30.0f, b.getHeight() * 0.35f));
      const float d = std::min(b.getWidth(), b.getHeight()) * 0.8f;
      const auto dial = b.withSizeKeepingCentre(d, d);
      g.setColour(kPadFree);
      g.fillEllipse(dial);
      const float start = f.shape == ControlShape::Knob ? -2.4f : 0.0f;
      const float span = f.shape == ControlShape::Knob ? 4.8f : juce::MathConstants<float>::twoPi;
      juce::Path arc;
      arc.addCentredArc(dial.getCentreX(), dial.getCentreY(), d / 2.0f, d / 2.0f, 0.0f, start, start + span * v, true);
      g.setColour(lit);
      g.strokePath(arc, juce::PathStrokeType(3.0f));
      if (selected) {
        g.setColour(kAccent);
        g.drawEllipse(dial.expanded(3.0f), 2.0f);
      }
    }
    g.setColour(c != 0 ? kText : kDim);
    g.setFont(juce::FontOptions(juce::jlimit(9.0f, 12.0f, cell_ * 0.17f), c != 0 ? juce::Font::bold : juce::Font::plain));
    juce::String text = name + "\n" + (f.kind == MidiSourceKind::ControlChange ? "CC " : "") + juce::String(f.number);
    if (c != 0) text << dot() << juce::String(value);
    g.drawFittedText(text, label.toNearestInt().expanded(6, 0), juce::Justification::centred, 2, 0.7f);
  }
}

void ControllersPanel::timerCallback() {
  // An organ that loads takes the names the picker lists with it, and ends
  // every wait for a message; while it loads, its tables are the loader's.
  const bool loading = proc_.organLoading();
  const bool another = loads_ != proc_.organLoads();
  if (loading || another || !isShowing()) {
    pickerWindow_.reset();
    endFinding();
  }
  if (loading) return;
  if (another) {
    markOpened();
    showSelection();
  }
  if (!isShowing()) return;
  followPorts();
  if (finding_) {
    MidiSource s;
    int value = 0;
    if (proc_.takeHeardMidi(s, value, listen_)) {
      if (showFound(s))
        endFinding();
      else
        listen_ = proc_.beginMidiListen();
    } else if (!proc_.midiListening(listen_)) {
      endFinding();  // another window listens now
    }
  }
  repaint();
}

void ControllersPanel::endFinding() {
  if (!finding_) return;
  finding_ = false;
  proc_.cancelMidiListen(listen_);
  find_.setButtonText(TRANS("Find on device"));
}

bool ControllersPanel::showFound(const MidiSource& s) {
  const auto* p = profile();
  if (p == nullptr) return false;
  // Another console's key is none of its pads, once one of the inputs is
  // known by its name as the device's own.
  const auto& devices = proc_.midiDevices();
  bool known = false;
  for (int id = 1; id <= static_cast<int>(devices.size()) && !known; ++id) known = p->isPort(devices.nameFor(id));
  if (known && !p->isPort(devices.nameFor(s.deviceId))) return false;
  const auto same = [&s](const auto& place) {
    return s.kind == place.kind && (s.channel == 0 || s.channel == place.channel) && s.number == place.number;
  };
  // Of two small keyboards alike, only the one chosen.
  const auto pad = std::find_if(p->pads.begin(), p->pads.end(), [&](const DevicePad& d) {
    return same(d) && (d.deviceId == MidiDeviceMap::kAnyDevice || d.deviceId == s.deviceId);
  });
  if (pad != p->pads.end()) {
    selectPads({static_cast<size_t>(pad - p->pads.begin())});
    return true;
  }
  if (const auto f = std::find_if(p->faders.begin(), p->faders.end(), same); f != p->faders.end()) {
    selectFader(static_cast<int>(f - p->faders.begin()));
    return true;
  }
  return false;
}

void ControllersPanel::selectPads(std::vector<size_t> pads) {
  selected_ = std::move(pads);
  fader_ = -1;
  showSelection();
  repaint();
}

void ControllersPanel::selectFader(int index) {
  selected_.clear();
  fader_ = index;
  showSelection();
  repaint();
}

void ControllersPanel::showSelection() {
  const auto* p = profile();
  const auto& map = proc_.midiMap();
  for (juce::Component* c : std::initializer_list<juce::Component*>{&onLabel_, &offLabel_, &onSwatches_,
                                                                    &offSwatches_, &copy_, &paste_})
    c->setVisible(fader_ < 0 && (p == nullptr || p->lights));
  if (p != nullptr && fader_ >= 0 && fader_ < static_cast<int>(p->faders.size())) {
    const auto& f = p->faders[static_cast<size_t>(fader_)];
    const Id c = p->controlOf(map, f);
    const juce::String what =
        f.shape == ControlShape::Fader ? TRANS("FADER %1 SELECTED") : TRANS("KNOB %1 SELECTED");
    selTitle_.setText(what.replace("%1", juce::String(fader_ + 1)), juce::dontSendNotification);
    selNames_.setText(c != 0 ? MidiEventDialog::targetName(proc_, MidiTargetKind::ContinuousControl, c) : TRANS("Free"),
                      juce::dontSendNotification);
    juce::String detail = (f.kind == MidiSourceKind::ControlChange ? "CC " : "Note ") + juce::String(f.number) + dot() +
                          "ch " + juce::String(f.channel);
    if (!f.feedback) detail << dot() << TRANS("no lights");
    selDetail_.setText(detail, juce::dontSendNotification);
    assign_.setEnabled(true);
    clear_.setEnabled(c != 0);
    find_.setEnabled(true);
    return;
  }
  if (p == nullptr || selected_.empty()) {
    selTitle_.setText(TRANS("NOTHING SELECTED"), juce::dontSendNotification);
    selNames_.setText(TRANS("Click a pad, a button or a fader; Ctrl+click adds more."), juce::dontSendNotification);
    selDetail_.setText({}, juce::dontSendNotification);
    onSwatches_.chosen = offSwatches_.chosen = -1;
    for (auto* b : {&assign_, &clear_, &copy_, &paste_}) b->setEnabled(false);
    onSwatches_.repaint();
    offSwatches_.repaint();
    return;
  }
  juce::StringArray names, numbers;
  int lamp = -2, off = -2, assigned = 0;
  for (size_t i : selected_) {
    const auto& pad = p->pads[i];
    numbers.add(juce::String(pad.number));
    const PadTarget target = p->targetOf(map, pad);
    if (!target.valid()) {
      names.add(pad.label.empty() ? TRANS("Free")
                                  : juce::String::fromUTF8(pad.label.c_str()) + " (" + TRANS("free") + ")");
      continue;
    }
    ++assigned;
    names.add(padTargetName(proc_, target));
    const int l = p->lampOf(map, pad), o = std::max(0, p->offOf(map, pad));
    lamp = lamp == -2 || lamp == l ? l : -1;
    off = off == -2 || off == o ? o : -1;
  }
  selTitle_.setText(selected_.size() == 1 ? TRANS("1 PAD SELECTED")
                                          : TRANS("%1 PADS SELECTED").replace("%1", juce::String(selected_.size())),
                    juce::dontSendNotification);
  selNames_.setText(names.joinIntoString(dot()), juce::dontSendNotification);
  const auto& first = p->pads[selected_.front()];
  selDetail_.setText((first.kind == MidiSourceKind::Note ? TRANS("Note") : TRANS("CC")) + " " +
                         numbers.joinIntoString(", ") + dot() + "ch " + juce::String(first.channel),
                     juce::dontSendNotification);
  onSwatches_.chosen = lamp;
  offSwatches_.chosen = off;
  onSwatches_.repaint();
  offSwatches_.repaint();
  assign_.setEnabled(!unbound_);
  clear_.setEnabled(assigned > 0);
  copy_.setEnabled(assigned > 0);
  paste_.setEnabled(assigned > 0 && copiedOn_ >= 0);
}

void ControllersPanel::colourSelection(bool on, int value) {
  const auto* p = profile();
  if (p == nullptr) return;
  for (size_t i : selected_) {
    const auto& pad = p->pads[i];
    if (!p->targetOf(proc_.midiMap(), pad).valid()) continue;
    if (on)
      proc_.colourDevicePad(*p, pad, output(), value, p->offOf(proc_.midiMap(), pad));
    else
      proc_.colourDevicePad(*p, pad, output(), p->lampOf(proc_.midiMap(), pad), value);
    edited();
  }
  showSelection();
  repaint();
}

void ControllersPanel::assignPad(size_t padIndex, PadTarget target) {
  const auto* p = profile();
  if (p == nullptr || padIndex >= p->pads.size()) return;
  const auto& pad = p->pads[padIndex];
  const int off = p->targetOf(proc_.midiMap(), pad).valid() ? p->offOf(proc_.midiMap(), pad) : -1;
  proc_.assignDevicePad(*p, pad, target, output(), lampForTarget(target), off);
  edited();
}

void ControllersPanel::advance() {
  const auto* p = profile();
  if (p == nullptr || selected_.empty()) return;
  // The next pad that takes stops, left to right and row by row.
  const auto& now = p->pads[selected_.front()];
  size_t best = p->pads.size();
  for (size_t i = 0; i < p->pads.size(); ++i) {
    const auto& d = p->pads[i];
    if (!takesStops(d.shape)) continue;
    if (!(d.row > now.row || (d.row == now.row && d.col > now.col))) continue;
    if (best == p->pads.size() || d.row < p->pads[best].row ||
        (d.row == p->pads[best].row && d.col < p->pads[best].col))
      best = i;
  }
  if (best < p->pads.size()) selected_ = {best};
}

std::unique_ptr<ControlPicker> ControllersPanel::makePicker() {
  const auto* p = profile();
  if (p == nullptr || (selected_.empty() && fader_ < 0)) return nullptr;
  const auto where = [safe = juce::Component::SafePointer<ControllersPanel>(this)] {
    if (safe == nullptr || safe->selected_.empty() || safe->profile() == nullptr) return juce::String();
    const auto& pad = safe->profile()->pads[safe->selected_.front()];
    return TRANS("Pad in row %1, column %2")
        .replace("%1", juce::String(pad.row + 1))
        .replace("%2", juce::String(pad.col + 1));
  };
  const bool controls = fader_ >= 0;
  const juce::String header = controls ? TRANS("Fader %1").replace("%1", juce::String(fader_ + 1)) : where();
  return std::make_unique<ControlPicker>(
      proc_, controls, header,
      [safe = juce::Component::SafePointer<ControllersPanel>(this), where](MidiTargetKind kind, Id id) -> juce::String {
        if (safe == nullptr) return {};
        auto& self = *safe;
        // What it names went with the organ before.
        if (self.proc_.organLoading() || self.loads_ != self.proc_.organLoads()) return {};
        const auto* prof = self.profile();
        if (prof == nullptr) return {};
        if (self.fader_ >= 0) {
          self.proc_.assignDeviceFader(*prof, prof->faders[static_cast<size_t>(self.fader_)], id, self.faderOutput());
          self.edited();
          self.showSelection();
          self.repaint();
          return {};
        }
        if (self.selected_.empty()) return {};
        // Several pads selected: the first gets the stop, the picker moves on.
        self.selected_.resize(1);
        self.assignPad(self.selected_.front(), PadTarget{kind, id});
        const size_t was = self.selected_.front();
        self.advance();
        self.showSelection();
        self.repaint();
        return self.selected_.front() != was ? where() : juce::String();
      });
}

void ControllersPanel::openPicker() {
  if (unbound_ && fader_ < 0) return;
  auto picker = makePicker();
  if (picker == nullptr) return;
  // A window of its own, beside the pads: the console stays clickable, and a
  // stop clicked there goes to the pad.
  struct PickerWindow : juce::DocumentWindow {
    PickerWindow() : juce::DocumentWindow(TRANS("Assign"), kGroup, juce::DocumentWindow::closeButton) {}
    void closeButtonPressed() override {
      if (auto* c = dynamic_cast<ControlPicker*>(getContentComponent()); c != nullptr && c->onClose) c->onClose();
    }
  };
  picker->onClose = [safe = juce::Component::SafePointer<ControllersPanel>(this)] {
    juce::MessageManager::callAsync([safe] {
      if (safe != nullptr) safe->pickerWindow_.reset();
    });
  };
  auto window = std::make_unique<PickerWindow>();
  window->setUsingNativeTitleBar(true);
  window->setContentOwned(picker.release(), true);
  window->setAlwaysOnTop(true);
  const auto* p = profile();
  const auto anchor =
      fader_ >= 0 ? faderBounds(static_cast<size_t>(fader_))
                  : padBounds(p->pads[selected_.front()]);
  const auto global = localAreaToGlobal(anchor.toNearestInt());
  auto bounds = window->getBounds().withPosition(global.getRight() + 16, global.getY() - 60);
  if (const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect(global))
    bounds = bounds.constrainedWithin(display->userArea);
  window->setBounds(bounds);
  window->setVisible(true);
  window->toFront(true);
  pickerWindow_ = std::move(window);
}

void ControllersPanel::rightClickMenu() {
  juce::PopupMenu menu;
  menu.addItem(1, TRANS("Assign..."), !selected_.empty() || fader_ >= 0);
  menu.addItem(2, TRANS("Clear"), clear_.isEnabled());
  if (fader_ < 0) {
    menu.addItem(3, TRANS("Copy colours"), copy_.isEnabled());
    menu.addItem(4, TRANS("Paste colours"), paste_.isEnabled());
  }
  menu.showMenuAsync(juce::PopupMenu::Options(), [safe = juce::Component::SafePointer<ControllersPanel>(this)](int c) {
    if (safe == nullptr) return;
    if (c == 1) safe->openPicker();
    if (c == 2) safe->clear_.onClick();
    if (c == 3) safe->copy_.onClick();
    if (c == 4) safe->paste_.onClick();
  });
}

void ControllersPanel::mouseDown(const juce::MouseEvent& e) {
  const auto* p = profile();
  if (p == nullptr) return;
  const auto at = e.position;
  const bool fadersShown = faders_.getToggleState();
  int hitFader = -1;
  for (size_t i = 0; i < p->faders.size() && hitFader < 0; ++i)
    if ((fadersShown || !overPads(p->faders[i])) && faderBounds(i).contains(at)) hitFader = static_cast<int>(i);
  int hitPad = -1;
  if (hitFader < 0)
    for (size_t i = 0; i < p->pads.size() && hitPad < 0; ++i) {
      const auto& pad = p->pads[i];
      if (fadersShown && pad.shape == PadShape::Square) continue;
      if (padBounds(pad).contains(at)) hitPad = static_cast<int>(i);
    }
  if (hitFader >= 0) {
    selectFader(hitFader);
  } else if (hitPad >= 0) {
    const auto i = static_cast<size_t>(hitPad);
    const auto it = std::find(selected_.begin(), selected_.end(), i);
    if (e.mods.isCtrlDown() || e.mods.isShiftDown() || e.mods.isCommandDown()) {
      if (it != selected_.end())
        selected_.erase(it);
      else
        selected_.push_back(i);
    } else if (!(e.mods.isPopupMenu() && it != selected_.end())) {
      selected_ = {i};
    }
    fader_ = -1;
    showSelection();
    repaint();
  } else {
    return;
  }
  if (e.mods.isPopupMenu()) rightClickMenu();
}

void ControllersPanel::mouseDoubleClick(const juce::MouseEvent& e) {
  if (!e.mods.isPopupMenu() && (!selected_.empty() || fader_ >= 0)) openPicker();
}

void ControllersPanel::openProfile() {
  auto chooser = std::make_shared<juce::FileChooser>(TRANS("Add a device file..."), juce::File(), "*.xml;*.txt");
  chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                       [safe = juce::Component::SafePointer(this), chooser](const juce::FileChooser& fc) {
                         if (safe == nullptr || fc.getURLResults().isEmpty()) return;
                         const auto file = pickedFile(fc);
                         std::string why;
                         auto read = readProfile(file, &why);
                         if (!read) {
                           safe->hint_.setText(TRANS("This file is not a device profile: %1")
                                                   .replace("%1", juce::String::fromUTF8(why.c_str())),
                                               juce::dontSendNotification);
                           return;
                         }
                         const auto folder = profilesFolder();
                         folder.createDirectory();
                         file.copyFileTo(folder.getChildFile(file.getFileName()));
                         // It takes the place of one with its name, as at the next start.
                         auto& list = safe->profiles_;
                         const auto same = std::find_if(list.begin(), list.end(), [&read](const DeviceProfile& d) {
                           return d.name == read->name;
                         });
                         const int index = static_cast<int>(same - list.begin());
                         if (same != list.end())
                           *same = std::move(*read);
                         else
                           list.push_back(std::move(*read));
                         safe->proc_.setDeviceProfiles(list);
                         safe->fillDevices();
                         safe->picked_ = true;
                         safe->choose(index);
                       });
}

ControllersWindow::ControllersWindow(MasterpieceProcessor& p)
    : juce::DocumentWindow(TRANS("Controllers"), kBackground, juce::DocumentWindow::closeButton) {
  setUsingNativeTitleBar(true);
  // On a small screen the pads narrow, down to 700, and the page scrolls to the
  // last of its buttons, 640 down. The title bar takes up to 40.
  auto panel = std::make_unique<ControllersPanel>(p);
  panel_ = panel.get();
  const auto screen = screenArea().withTrimmedTop(40);
  const int w = juce::jmin(panel->getWidth(), screen.getWidth()), h = juce::jmin(panel->getHeight(), screen.getHeight());
  auto page = std::make_unique<ScrollHost>(std::move(panel), 700, 640);
  page->setSize(w, h);
  setContentOwned(page.release(), true);
  setResizable(false, false);
  fitToScreen(*this);
}

void ControllersWindow::closeButtonPressed() { showFloating(*this, false, false); }

void ControllersWindow::visibilityChanged() {
  juce::DocumentWindow::visibilityChanged();
  if (panel_ == nullptr) return;
  if (isVisible()) panel_->markOpened();
  else panel_->endFinding();
}

}  // namespace mp::ui
