#include "PlayerBar.h"
#include "LockUi.h"
#include "MidiEventDialog.h"
#include "Mobile.h"
#include "Styles.h"

#include <algorithm>
#include <vector>

namespace mp::ui {

namespace {

const juce::Colour kBar{0xff15171c};
const juce::Colour kReadout{0xff0b0c0e};
const juce::Colour kLit{0xffd9a441};
const juce::Colour kCapture{0xffb03a32};
const juce::Colour kText{0xffe6e9ef};
const juce::Colour kTextDim{0xff7d8594};

void paintButton(juce::TextButton& b, bool set, bool lit, juce::Colour litColour = kLit) {
  b.setToggleState(lit, juce::dontSendNotification);
  // A style with buttons of its own paints them, and only a lit one has a
  // colour of its own; a frame with nothing in it is fainter.
  const bool styled = buttonsStyled();
  b.setAlpha(styled && !set && !lit ? 0.6f : 1.0f);
  if (styled && !lit) {
    for (const int id : {juce::TextButton::buttonColourId, juce::TextButton::buttonOnColourId,
                         juce::TextButton::textColourOffId, juce::TextButton::textColourOnId})
      b.removeColour(id);
    return;
  }
  // The program's own button colour, so both bars match; dark for a frame
  // with nothing in it.
  const auto& look = b.getLookAndFeel();
  const auto plain = look.findColour(juce::TextButton::buttonColourId);
  // On a light style the empty ones fade into the bar instead.
  const auto bar = tone(kBar);
  const juce::Colour empty = styleTones() ? plain.interpolatedWith(bar, 0.6f) : plain.darker(0.9f);
  const juce::Colour bg = lit ? litColour : (set ? plain : empty);
  const auto text = styleTones() ? look.findColour(juce::TextButton::textColourOffId) : kText;
  const juce::Colour fg = lit ? (litColour == kLit ? juce::Colours::black : kText)
                              : (set ? text : (styleTones() ? empty.contrasting(0.55f) : kTextDim));
  b.setColour(juce::TextButton::buttonColourId, bg);
  b.setColour(juce::TextButton::buttonOnColourId, bg);
  b.setColour(juce::TextButton::textColourOffId, fg);
  b.setColour(juce::TextButton::textColourOnId, fg);
}

// A circle, or a pill where the button is wide.
juce::Rectangle<float> roundShape(const juce::Component& b) {
  const auto r = b.getLocalBounds().toFloat().reduced(0.75f);
  if (r.getWidth() > r.getHeight() * 1.25f) return r;
  const float d = juce::jmin(r.getWidth(), r.getHeight());
  return r.withSizeKeepingCentre(d, d);
}

void drawRound(juce::Graphics& g, const juce::TextButton& b, juce::Colour colour, bool highlighted, bool down) {
  const auto shape = roundShape(b);
  const float corner = shape.getHeight() / 2.0f;
  if (down) colour = colour.brighter(0.35f);
  else if (highlighted) colour = colour.brighter(0.15f);
  const float alpha = b.isEnabled() ? 1.0f : 0.5f;
  g.setColour(colour.withMultipliedAlpha(alpha));
  g.fillRoundedRectangle(shape, corner);
  g.setColour(b.getLookAndFeel().findColour(juce::ComboBox::outlineColourId).withMultipliedAlpha(alpha));
  g.drawRoundedRectangle(shape, corner, 1.0f);
}

juce::Font roundFont(float height) { return juce::Font(juce::FontOptions(juce::jmin(18.0f, height * 0.385f))); }

} // namespace

void RoundButton::paintButton(juce::Graphics& g, bool highlighted, bool down) {
  if (drawStyledButton(g, *this, findColour(buttonColourId), highlighted, down, false, true)) {
    drawStyledButtonText(g, *this, false);
    return;
  }
  drawRound(g, *this, findColour(buttonColourId), highlighted, down);
  const auto shape = roundShape(*this);
  g.setColour(findColour(textColourOffId).withMultipliedAlpha(isEnabled() ? 1.0f : 0.5f));
  g.setFont(roundFont(shape.getHeight()));
  g.drawFittedText(getButtonText(), shape.reduced(3.0f, 0.0f).toNearestInt(), juce::Justification::centred, 1, 0.7f);
}

void BarArrow::paintButton(juce::Graphics& g, bool highlighted, bool) {
  const auto r = getLocalBounds().toFloat().withSizeKeepingCentre(12.0f, 6.0f);
  juce::Path arrow;
  arrow.startNewSubPath(r.getX(), up_ ? r.getBottom() : r.getY());
  arrow.lineTo(r.getCentreX(), up_ ? r.getY() : r.getBottom());
  arrow.lineTo(r.getRight(), up_ ? r.getBottom() : r.getY());
  g.setColour(tone(highlighted ? juce::Colours::white : juce::Colour(0xffb9c2d0)));
  g.strokePath(arrow, juce::PathStrokeType(2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void StepReadout::setStep(int step) {
  if (step == step_) return;
  step_ = step;
  repaint();
}

float StepReadout::textHeight() const {
  // Smaller where a narrow bar leaves too little room for "Cr 05".
  const float full = static_cast<float>(getHeight()) * 0.64f;
  const float wide = juce::GlyphArrangement::getStringWidth(juce::Font(juce::FontOptions(full, juce::Font::bold)), "Cr 00");
  const float room = static_cast<float>(getWidth()) - 6.0f;
  return wide > room ? full * juce::jmax(0.0f, room) / wide : full;
}

void StepReadout::paint(juce::Graphics& g) {
  auto r = getLocalBounds().toFloat();
  g.setColour(kReadout);
  g.fillRoundedRectangle(r, 5.0f);
  // "Cr 05", as large as the frame's number beside it.
  const juce::Font font(juce::FontOptions(textHeight(), juce::Font::bold));
  juce::AttributedString text;
  text.append("Cr ", font, juce::Colour(0xffb9c2d0));
  text.append(juce::String(step_).paddedLeft('0', 2), font, juce::Colour(0xffffe8cf));
  text.setJustification(juce::Justification::centred);
  text.setWordWrap(juce::AttributedString::none);
  text.draw(g, r);
}

void paintBarButton(juce::TextButton& b, bool set, bool lit, bool capture) {
  paintButton(b, set, lit, capture ? kCapture : kLit);
}

void showRecording(RecordButton& b, bool recording) {
  paintButton(b, true, recording, juce::Colour(0xffd0312a));
  b.setButtonText(recording ? TRANS("Stop") : TRANS("Record"));
  if (b.recording == recording) return;
  b.recording = recording;
  b.repaint();
}

void RecordButton::paintButton(juce::Graphics& g, bool highlighted, bool down) {
  getLookAndFeel().drawButtonBackground(g, *this, findColour(buttonColourId), highlighted, down);
  const auto r = getLocalBounds().toFloat();
  const float d = juce::jmin(r.getHeight() * 0.5f, r.getWidth() * 0.6f, 20.0f);
  const auto icon = juce::Rectangle<float>(d, d).withCentre(r.getCentre());
  if (recording) {
    g.setColour(juce::Colours::white);
    g.fillRoundedRectangle(icon.reduced(d * 0.1f), 1.5f);
    return;
  }
  g.setColour(juce::Colour(0xffe5342b));
  g.fillEllipse(icon);
}

PlayerBar::PlayerBar(MasterpieceProcessor& p) : proc_(p) {
  addAndMakeVisible(set_);
  set_.setTooltip(TRANS("While Set is on, pressing a digit or a piston stores what is drawn "
                        "instead of recalling it"));
  set_.onClick = [this] {
    if (combinationsHeld(proc_)) return;
    proc_.setCaptureMode(!proc_.captureMode());
    refresh();
  };
  set_.onRightClick = [this] { midiMenu(set_, MidiTargetKind::Setter, kSetterTarget); };

  for (int i = 0; i < 10; ++i) {
    const int d = i;
    digits_[static_cast<size_t>(i)] = std::make_unique<RoundButton>(juce::String(d));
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
  frame_.onRightClick = [this] { showFrameMenu(proc_, frame_); };

  addChildComponent(crescendo_);
  crescendo_.setTooltip(TRANS("The crescendo pedal's step, 0 when the pedal is closed"));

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

  addAndMakeVisible(close_);
  close_.setTitle(TRANS("Close the player bar"));
  close_.setTooltip(TRANS("Close the player bar"));
  close_.onClick = [this] {
    if (onClose) onClose();
  };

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
  if (proc_.organLoading()) return;  // the pistons are the loader's until the load ends
  const auto& pc = proc_.playerCombinations();
  const bool levels = proc_.simpleMode() || proc_.stepperLevels();
  const int perLevel = proc_.levelStep();
  bool relayout = levels != levels_ || perLevel != perLevel_;
  levels_ = levels;
  perLevel_ = perLevel;

  paintButton(set_, true, proc_.captureMode(), kCapture);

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

  const int step = proc_.crescendoStepShown();
  if (crescendo_.isVisible() != (step >= 0)) {
    crescendo_.setVisible(step >= 0);
    relayout = true;
  }
  if (step >= 0) crescendo_.setStep(step);

  showRecording(record_, proc_.recorder().isRecording());

  if (relayout) resized();
}

void PlayerBar::paint(juce::Graphics& g) {
  g.fillAll(tone(kBar));
  g.setColour(tone(juce::Colour(0xff2a2e37)));
  g.fillRect(0, 0, getWidth(), 1);
  g.setColour(kReadout);
  g.fillRoundedRectangle(frame_.getBounds().toFloat(), 5.0f);
}

void PlayerBar::resized() {
  // Each control's width at full size, in groups with a gap between them;
  // a narrow window shrinks them all alike. The pistons are round and of one
  // size; a long name takes the width it needs.
  struct Part {
    juce::Component* c;
    int width;
    bool gapBefore;
  };
  std::vector<Part> parts;
  const int piston = getHeight() - 4;
  const auto wide = [piston](const juce::TextButton& b) {
    const int text = juce::roundToInt(
        juce::GlyphArrangement::getStringWidth(roundFont(static_cast<float>(piston - 5)), b.getButtonText()));
    return text <= piston - 12 ? piston : text + 32;
  };
  parts.push_back({&set_, wide(set_), false});
  for (int i = 0; i < 10; ++i)
    if (digits_[static_cast<size_t>(i)]->isVisible()) parts.push_back({digits_[static_cast<size_t>(i)].get(), piston, i == 0});
  parts.push_back({&prev_, piston, true});
  parts.push_back({&next_, piston, false});
  parts.push_back({&back_, piston, true});
  parts.push_back({&forward_, piston, false});
  parts.push_back({&cancel_, wide(cancel_), true});
  parts.push_back({&frame_, 100, true});
  if (crescendo_.isVisible()) parts.push_back({&crescendo_, 100, false});
  if (showScope_.isVisible()) {
    parts.push_back({&showScope_, wide(showScope_), true});
    parts.push_back({&setScope_, wide(setScope_), false});
  }
  parts.push_back({&record_, piston, true});

  constexpr int kGroupGap = 12;
  auto r = getLocalBounds().reduced(6, 4);
  close_.setBounds(r.removeFromRight(24));
  r.removeFromTop(1);
  int natural = 0;
  for (const auto& p : parts) natural += p.width + (p.gapBefore ? kGroupGap : 0);
  const float scale = natural > r.getWidth() ? static_cast<float>(r.getWidth()) / static_cast<float>(natural) : 1.0f;
  // Room to spare goes between the pistons first, and stays clear of the edges.
  const int air = juce::jlimit(0, 14, (r.getWidth() - natural) * 2 / 3 / static_cast<int>(parts.size()));
  natural += air * static_cast<int>(parts.size());
  // In the middle of the window, as far as Record at the right end allows.
  const int rest = natural - piston - air - kGroupGap;
  r.removeFromLeft(juce::jlimit(0, std::max(0, r.getWidth() - natural), (r.getWidth() - rest) / 2));
  for (const auto& p : parts) {
    if (p.gapBefore) r.removeFromLeft(juce::roundToInt(kGroupGap * scale));
    // Record keeps the far end, as on a console's own strip.
    if (p.c == &record_ && scale == 1.0f) {
      p.c->setBounds(r.removeFromRight(p.width).reduced(2, 0));
      continue;
    }
    p.c->setBounds(r.removeFromLeft(std::max(16, juce::roundToInt(static_cast<float>(p.width) * scale)) + air)
                       .reduced(2 + air / 2, 0));
  }
}

void showBarMidiMenu(MasterpieceProcessor& proc, PistonButton& b, MidiTargetKind kind, Id id) {
  if (settingsHeld(proc)) return;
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
