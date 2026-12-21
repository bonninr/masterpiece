#include "PlayerBar.h"
#include "MidiEventDialog.h"
#include "Mobile.h"

#include <algorithm>
#include <vector>

namespace mp::ui {

namespace {

const juce::Colour kBar{0xff15171c};
const juce::Colour kUnset{0xff262a33};
const juce::Colour kSet{0xff3a4150};
const juce::Colour kLit{0xffd9a441};
const juce::Colour kCapture{0xffb03a32};
const juce::Colour kText{0xffe6e9ef};
const juce::Colour kTextDim{0xff7d8594};

void paintButton(juce::TextButton& b, bool set, bool lit, juce::Colour litColour = kLit) {
  const juce::Colour bg = lit ? litColour : (set ? kSet : kUnset);
  const juce::Colour fg = lit ? (litColour == kLit ? juce::Colours::black : kText) : (set ? kText : kTextDim);
  b.setColour(juce::TextButton::buttonColourId, bg);
  b.setColour(juce::TextButton::buttonOnColourId, bg);
  b.setColour(juce::TextButton::textColourOffId, fg);
  b.setColour(juce::TextButton::textColourOnId, fg);
}

} // namespace

void paintBarButton(juce::TextButton& b, bool set, bool lit, bool capture) {
  paintButton(b, set, lit, capture ? kCapture : kLit);
}

void showRecording(RecordButton& b, bool recording) {
  // Lit dark red while a take is made: the dot stays the brightest thing.
  paintButton(b, true, recording, juce::Colour(0xff4a1c1a));
  b.setButtonText(recording ? TRANS("Stop") : TRANS("Record"));
  if (b.recording == recording) return;
  b.recording = recording;
  b.repaint();
}

void RecordButton::paintButton(juce::Graphics& g, bool highlighted, bool down) {
  auto& lf = getLookAndFeel();
  lf.drawButtonBackground(g, *this, findColour(buttonColourId), highlighted, down);
  auto r = getLocalBounds().reduced(6, 0).toFloat();
  const float d = juce::jmin(r.getHeight() * 0.42f, 18.0f);
  const juce::String text = getButtonText();
  const juce::Font font(juce::FontOptions(juce::jmin(15.0f, r.getHeight() * 0.42f)));
  const float textW = juce::GlyphArrangement::getStringWidth(font, text);
  const bool roomForText = r.getWidth() >= d + 6.0f + textW;
  const float startX = roomForText ? r.getCentreX() - (d + 6.0f + textW) / 2.0f : r.getCentreX() - d / 2.0f;
  const juce::Rectangle<float> dot(startX, r.getCentreY() - d / 2.0f, d, d);
  g.setColour(recording ? juce::Colour(0xffff3b30) : juce::Colour(0xff9a2a24));
  g.fillEllipse(dot);
  g.setColour(juce::Colours::black.withAlpha(0.35f));
  g.drawEllipse(dot, 1.0f);
  if (!roomForText) return;
  g.setColour(findColour(textColourOffId));
  g.setFont(font);
  g.drawText(text, juce::Rectangle<float>(dot.getRight() + 6.0f, r.getY(), textW + 2.0f, r.getHeight()),
             juce::Justification::centredLeft, false);
}

PlayerBar::PlayerBar(MasterpieceProcessor& p) : proc_(p) {
  addAndMakeVisible(set_);
  set_.setTooltip(TRANS("While Set is on, pressing a digit or a piston stores what is drawn "
                        "instead of recalling it"));
  set_.onClick = [this] {
    proc_.setCaptureMode(!proc_.captureMode());
    refresh();
  };
  set_.onRightClick = [this] { midiMenu(set_, MidiTargetKind::Setter, kSetterTarget); };

  for (int i = 0; i < 10; ++i) {
    const int d = i;
    digits_[static_cast<size_t>(i)] = std::make_unique<PistonButton>(juce::String(d));
    auto& b = *digits_[static_cast<size_t>(i)];
    addAndMakeVisible(b);
    b.onClick = [this, d] {
      proc_.stepperDigit(d);
      refresh();
    };
    b.onRightClick = [this, &b, d] { midiMenu(b, MidiTargetKind::StepperDigit, static_cast<Id>(d)); };
  }

  const std::pair<PistonButton*, MidiTargetKind> steps[] = {{&prev_, MidiTargetKind::StepperPrev},
                                                            {&next_, MidiTargetKind::StepperNext},
                                                            {&back_, MidiTargetKind::StepperBack10},
                                                            {&forward_, MidiTargetKind::StepperForward10}};
  for (const auto& [b, kind] : steps) {
    addAndMakeVisible(*b);
    b->onRightClick = [this, b = b, kind = kind] { midiMenu(*b, kind, 0); };
  }
  prev_.onClick = [this] { proc_.stepperPrev(); refresh(); };
  next_.onClick = [this] { proc_.stepperNext(); refresh(); };
  // Ten frames, or a level of generals: the same moves as the combinations
  // window's.
  back_.onClick = [this] { proc_.stepperJump(-perLevel_); refresh(); };
  forward_.onClick = [this] { proc_.stepperJump(perLevel_); refresh(); };

  addAndMakeVisible(cancel_);
  cancel_.setTooltip(TRANS("General cancel: push in every stop, coupler and tremulant"));
  cancel_.onClick = [this] { proc_.pressGeneralCancel(); refresh(); };
  cancel_.onRightClick = [this] { midiMenu(cancel_, MidiTargetKind::PlayerGeneralCancel, 0); };

  addAndMakeVisible(frame_);
  frame_.large = true;
  frame_.setJustificationType(juce::Justification::centred);
  frame_.setColour(juce::Label::textColourId, juce::Colour(0xffb9c2d0));
  frame_.setTooltip(TRANS("Click to go to a frame by its number"));
  frame_.setMouseCursor(juce::MouseCursor::PointingHandCursor);
  frame_.onClick = [this] { askForFrame(proc_); };

  addChildComponent(showScope_);
  showScope_.setTooltip(TRANS("While on, a scoped piston draws its scope on the organ and puts every other "
                              "control off. Turned off, the registration comes back"));
  showScope_.onClick = [this] { proc_.setShowScope(!proc_.showScope()); refresh(); };
  showScope_.onRightClick = [this] { midiMenu(showScope_, MidiTargetKind::ScopeShow, 0); };
  addChildComponent(setScope_);
  setScope_.setTooltip(TRANS("Then press a scoped piston: it takes the controls drawn now as its scope"));
  setScope_.onClick = [this] { proc_.setScopeArmed(!proc_.scopeArmed()); refresh(); };
  setScope_.onRightClick = [this] { midiMenu(setScope_, MidiTargetKind::ScopeSet, 0); };

  addAndMakeVisible(record_);
  record_.setTooltip(TRANS("Record a take of what is played; press again to stop. A take not yet saved is "
                           "saved in the recordings folder first"));
  record_.onClick = [this] {
    const auto saved = proc_.pressRecorderButton(true, MasterpieceProcessor::recordingsFolder());
    if (saved != juce::File() && onStatus)
      onStatus(TRANS("The take was saved as %1").replace("%1", saved.getFileName()));
    refresh();
  };
  record_.onRightClick = [this] { midiMenu(record_, MidiTargetKind::RecorderRecord, 0); };

  refresh();
}

PlayerBar::~PlayerBar() = default;

void PlayerBar::visibilityChanged() {
  if (isVisible()) {
    refresh();
    startTimerHz(10);
  } else {
    stopTimer();
  }
}

void PlayerBar::showFrame(const FrameLabel& from) {
  if (frame_.levelNumber == from.levelNumber && frame_.placeNumber == from.placeNumber &&
      frame_.big == from.big && frame_.getText() == from.getText())
    return;
  frame_.levelNumber = from.levelNumber;
  frame_.placeNumber = from.placeNumber;
  frame_.big = from.big;
  frame_.setText(from.getText(), juce::dontSendNotification);
  frame_.repaint();
}

void PlayerBar::refresh() {
  const auto& pc = proc_.playerCombinations();
  const bool levels = proc_.simpleMode() || proc_.stepperLevels();
  const int perLevel = proc_.levelStep();
  bool relayout = levels != levels_ || perLevel != perLevel_;
  levels_ = levels;
  perLevel_ = perLevel;

  paintButton(set_, false, proc_.captureMode(), kCapture);

  // The ten of the level shown: set when the frame holds a registration, lit
  // for the one drawn now. Levels number their generals from 1.
  const int base = PlayerCombinations::shownNumber(std::max(pc.frame(), 1)) / perLevel * perLevel;
  for (int i = 0; i < 10; ++i) {
    auto& b = *digits_[static_cast<size_t>(i)];
    const int shown = levels && !proc_.levelsFromZero() ? i + 1 : i;
    if (b.getButtonText() != juce::String(shown)) b.setButtonText(juce::String(shown));
    b.setTooltip(levels ? TRANS("General %1 of this level").replace("%1", juce::String(shown))
                        : TRANS("The frame ending in %1, among the ten shown").replace("%1", juce::String(i)));
    const bool inLevel = i < perLevel;
    if (b.isVisible() != inLevel) {
      b.setVisible(inLevel);
      relayout = true;
    }
    const int f = base + i + 1;
    paintButton(b, f <= PlayerCombinations::kMaxFrames && pc.frameSet(f), pc.frameRecalled() && pc.frame() == f);
  }

  prev_.setButtonText(levels ? "-" : "<");
  next_.setButtonText(levels ? "+" : ">");
  prev_.setTooltip(levels ? TRANS("The general before") : TRANS("The frame before"));
  next_.setTooltip(levels ? TRANS("The next general") : TRANS("The next frame"));
  back_.setButtonText("-" + juce::String(perLevel));
  forward_.setButtonText("+" + juce::String(perLevel));
  back_.setTooltip(levels ? TRANS("The level before") : TRANS("Ten frames back"));
  forward_.setTooltip(levels ? TRANS("The next level") : TRANS("Ten frames on"));
  prev_.setEnabled(pc.frame() > 1);
  next_.setEnabled(pc.frame() < PlayerCombinations::kMaxFrames);
  back_.setEnabled(levels ? pc.frame() > perLevel : pc.frame() > 1);
  forward_.setEnabled(levels ? (std::max(pc.frame(), 1) - 1) / perLevel * perLevel + perLevel <
                                   PlayerCombinations::kMaxFrames
                             : pc.frame() < PlayerCombinations::kMaxFrames);
  for (auto* b : {&prev_, &next_, &back_, &forward_, &cancel_}) paintButton(*b, true, false);

  const bool scope = pc.scopedCount() > 0 || proc_.showScope() || proc_.scopeArmed();
  if (showScope_.isVisible() != scope) {
    showScope_.setVisible(scope);
    setScope_.setVisible(scope);
    relayout = true;
  }
  paintButton(showScope_, true, proc_.showScope());
  paintButton(setScope_, true, proc_.scopeArmed(), kCapture);

  showRecording(record_, proc_.recorder().isRecording());

  if (relayout) resized();
}

void PlayerBar::paint(juce::Graphics& g) {
  g.fillAll(kBar);
  g.setColour(juce::Colour(0xff2a2e37));
  g.fillRect(0, 0, getWidth(), 1);
}

void PlayerBar::resized() {
  // Each control's width at full size, in groups with a gap between them;
  // a narrow window shrinks them all alike.
  struct Part {
    juce::Component* c;
    int width;
    bool gapBefore;
  };
  std::vector<Part> parts;
  parts.push_back({&set_, 60, false});
  for (int i = 0; i < 10; ++i)
    if (digits_[static_cast<size_t>(i)]->isVisible()) parts.push_back({digits_[static_cast<size_t>(i)].get(), 44, i == 0});
  parts.push_back({&prev_, 44, true});
  parts.push_back({&next_, 44, false});
  parts.push_back({&back_, 52, true});
  parts.push_back({&forward_, 52, false});
  parts.push_back({&cancel_, 52, true});
  parts.push_back({&frame_, 120, true});
  if (showScope_.isVisible()) {
    parts.push_back({&showScope_, 104, true});
    parts.push_back({&setScope_, 96, false});
  }
  parts.push_back({&record_, 104, true});

  constexpr int kGroupGap = 12;
  auto r = getLocalBounds().reduced(6, 4);
  r.removeFromTop(1);
  int natural = 0;
  for (const auto& p : parts) natural += p.width + (p.gapBefore ? kGroupGap : 0);
  const float scale = natural > r.getWidth() ? static_cast<float>(r.getWidth()) / static_cast<float>(natural) : 1.0f;
  for (const auto& p : parts) {
    if (p.gapBefore) r.removeFromLeft(juce::roundToInt(kGroupGap * scale));
    // Record keeps the far end, as on a console's own strip.
    if (p.c == &record_ && scale == 1.0f) {
      p.c->setBounds(r.removeFromRight(p.width).reduced(2, 0));
      continue;
    }
    p.c->setBounds(r.removeFromLeft(std::max(16, juce::roundToInt(static_cast<float>(p.width) * scale))).reduced(2, 0));
  }
}

void showBarMidiMenu(MasterpieceProcessor& proc, PistonButton& b, MidiTargetKind kind, Id id) {
  const auto& map = std::as_const(proc).midiMap();
  // A right-click while a learn is armed backs out of it.
  if (map.learning()) {
    proc.cancelLearn();
    return;
  }
  const bool hold = kind == MidiTargetKind::Setter || kind == MidiTargetKind::ScopeShow ||
                    kind == MidiTargetKind::ScopeSet;
  juce::PopupMenu menu;
  const auto existing = map.bindingsFor(kind, id);
  const auto sendsAndKeys = MidiEventDialog::sendAndKeyLines(map, kind, id);
  const bool mapped = !existing.empty() || !sendsAndKeys.isEmpty();
  if (!mapped) menu.addSectionHeader(TRANS("Not mapped"));
  for (const MidiBinding* binding : existing) menu.addSectionHeader(describeBinding(*binding));
  for (const auto& line : sendsAndKeys) menu.addSectionHeader(line);
  menu.addSeparator();
  if (hold) {
    menu.addItem(1, TRANS("Learn: while held"));
    menu.addItem(2, TRANS("Learn: toggle"));
  } else {
    menu.addItem(1, TRANS("Learn"));
  }
  menu.addSeparator();
  menu.addItem(4, TRANS("MIDI window..."));
  menu.addItem(3, TRANS("Clear mapping"), mapped);
  const juce::String name = b.getButtonText();
  // The editor, and with it the processor, is there as long as its button.
  juce::Component::SafePointer<PistonButton> safe(&b);
  showMenu(menu, juce::PopupMenu::Options().withTargetComponent(&b), [safe, &p = proc, kind, id, name](int choice) {
    if (safe == nullptr) return;
    switch (choice) {
      case 1:
        p.beginLearnAs(kind, id, MidiTrigger::Momentary);
        break;
      case 2:
        p.beginLearnAs(kind, id, MidiTrigger::Toggle);
        break;
      case 3:
        p.clearObjectMapping(kind, id);
        break;
      case 4:
        MidiEventDialog::show(p, kind, id, name);
        break;
      default:
        break;
    }
  });
}

} // namespace mp::ui
