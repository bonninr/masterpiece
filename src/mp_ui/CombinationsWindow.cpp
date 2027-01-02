#include "CombinationsWindow.h"
#include "LockUi.h"
#include "CalloutGrip.h"
#include "MidiEventDialog.h"
#include "Mobile.h"
#include "TextRoom.h"

#include <algorithm>

namespace mp::ui {

namespace {

constexpr int kMargin = 10;
constexpr int kRow = 30;
constexpr int kHeading = 22;
constexpr int kGap = 4;
constexpr int kSection = 12;
constexpr int kPistonW = 44;
constexpr int kPerRow = 10;
constexpr int kDivisionLabelW = 110;
constexpr int kNoteH = 48;
// Named generals (#1248): wide enough for "Demessieux - Rorate caeli" on
// two lines, five to a row.
constexpr int kNamedPistonW = 140;
constexpr int kNamedRow = 46;
constexpr int kNamedPerRow = 5;

const juce::Colour kBackground{0xff1b1e24};
const juce::Colour kUnset{0xff262a33};
const juce::Colour kSet{0xff3a4150};
const juce::Colour kLit{0xffd9a441};
const juce::Colour kCapture{0xffb03a32};
const juce::Colour kTextDim{0xff7d8594};
const juce::Colour kText{0xffe6e9ef};

void styleHeading(juce::Label& l, const juce::String& text) {
  l.setText(text, juce::dontSendNotification);
  l.setFont(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
  l.setColour(juce::Label::textColourId, juce::Colours::orange);
}

// Unset, set, or the one describing what is drawn now.
void paintPiston(juce::TextButton& b, bool set, bool lit) {
  const juce::Colour bg = lit ? kLit : (set ? kSet : kUnset);
  const juce::Colour fg = lit ? juce::Colours::black : (set ? kText : kTextDim);
  b.setColour(juce::TextButton::buttonColourId, bg);
  b.setColour(juce::TextButton::textColourOffId, fg);
}

juce::String describe(const MidiBinding& b) {
  juce::String what = b.source.kind == MidiSourceKind::Note            ? TRANS("Note %1")
                      : b.source.kind == MidiSourceKind::ProgramChange ? TRANS("Program %1")
                      : b.source.kind == MidiSourceKind::SysEx         ? TRANS("SysEx #%1")
                      : b.source.kind == MidiSourceKind::Rpn           ? TRANS("RPN %1")
                      : b.source.kind == MidiSourceKind::Nrpn          ? TRANS("NRPN %1")
                                                                       : TRANS("CC %1");
  what = what.replace("%1", juce::String(b.source.number));
  if (b.source.channel > 0) what << " " << TRANS("ch %1").replace("%1", juce::String(b.source.channel));
  if (b.targetKind == MidiTargetKind::Setter || b.targetKind == MidiTargetKind::PedalCombinationsCoupled)
    what << "  " << (b.trigger == MidiTrigger::Momentary ? TRANS("(while held)") : TRANS("(toggle)"));
  return what;
}


} // namespace

// ------------------------------------------------------------ PistonButton

void PistonButton::mouseDown(const juce::MouseEvent& e) {
  if (e.mods.isPopupMenu()) {
    longPress_.end();
    if (onRightClick) onRightClick();
    return;
  }
  // The main window's Touch screen setting: a finger held still opens the
  // menu, and the piston fires as the finger lifts.
  if (mainTouch() && onRightClick) {
    longPress_.onHeld = [this] {
      setState(juce::Button::buttonNormal);
      if (onRightClick) onRightClick();
    };
    longPress_.begin(e.getPosition(), this);
  }
  juce::TextButton::mouseDown(e);
}

void PistonButton::mouseDrag(const juce::MouseEvent& e) {
  if (longPress_.waiting()) longPress_.moved(e.getPosition());
  juce::TextButton::mouseDrag(e);
}

void PistonButton::mouseUp(const juce::MouseEvent& e) {
  if (e.mods.isPopupMenu()) return;
  longPress_.end();
  if (longPress_.held()) {
    setState(juce::Button::buttonNormal);
    return;
  }
  juce::TextButton::mouseUp(e);
}

juce::String describeBinding(const MidiBinding& b) { return describe(b); }

// ------------------------------------------------------------ their numbers

int pistonCount(const MasterpieceProcessor& p, Pistons kind) {
  const auto& pc = p.playerCombinations();
  switch (kind) {
    case Pistons::Generals: return pc.generalCount();
    case Pistons::Divisionals: return pc.divisionalCount();
    case Pistons::Reversibles: return pc.reversibleCount();
    case Pistons::Scoped: return pc.scopedCount();
    case Pistons::Frames: break;
  }
  return p.frameButtons();
}

int mostPistons(Pistons kind) {
  return kind == Pistons::Generals      ? PlayerCombinations::kMaxGenerals
         : kind == Pistons::Divisionals ? PlayerCombinations::kMaxDivisionals
         : kind == Pistons::Reversibles ? PlayerCombinations::kMaxReversibles
         : kind == Pistons::Scoped      ? PlayerCombinations::kMaxScoped
                                        : 100;
}

void stepPistonCount(MasterpieceProcessor& p, Pistons kind, int direction) {
  const int now = pistonCount(p, kind), tens = (now + direction * 10) / 10 * 10;
  const auto& pc = p.playerCombinations();
  switch (kind) {
    case Pistons::Generals:
      p.setPlayerPistonCounts(PlayerCombinations::steppedGeneralCount(now, direction), pc.divisionalCount());
      break;
    case Pistons::Divisionals: p.setPlayerPistonCounts(pc.generalCount(), now + direction); break;
    case Pistons::Reversibles: p.setReversibleCount(tens); break;
    case Pistons::Scoped: p.setScopedCount(tens); break;
    case Pistons::Frames: p.setFrameButtons(tens); return;
  }
  // Kept with an organ's combinations. Chosen with none loaded, the numbers
  // are every organ's: they have nowhere else to stay (#1910).
  if (p.loadedOrganFile() == juce::File()) p.setSharedPistonCounts(true);
}

// ------------------------------------------------------- CombinationsPanel

CombinationsPanel::CombinationsPanel(MasterpieceProcessor& p) : proc_(p) {
  addAndMakeVisible(setter_);
  setter_.setClickingTogglesState(true);
  setter_.setTooltip(TRANS("While Set is on, pressing a piston stores what is drawn "
                           "instead of recalling it"));
  setter_.onClick = [this] { proc_.setCaptureMode(setter_.getToggleState()); };
  setter_.onRightClick = [this] {
    showMidiMenu(setter_, MidiTargetKind::Setter, kSetterTarget, true);
  };

  addChildComponent(pedalCoupler_);
  pedalCoupler_.setClickingTogglesState(true);
  pedalCoupler_.setTooltip(TRANS("While on, each divisional of this manual also recalls, stores and "
                                 "cancels the Pedal divisional of the same number"));
  pedalCoupler_.setButtonText(TRANS("Pedal with"));
  pedalCoupler_.onClick = [this] { proc_.setPedalCombinationsCoupled(pedalCoupler_.getToggleState()); };
  addChildComponent(divOwnLevel_);
  divOwnLevel_.setClickingTogglesState(true);
  divOwnLevel_.setButtonText(TRANS("Own level"));
  divOwnLevel_.setTooltip(TRANS("While on, the divisionals have a level of their own, moved by their own - and +; "
                                "the generals' level leaves it alone"));
  divOwnLevel_.onClick = [this] {
    proc_.setOwnDivisionalLevels(divOwnLevel_.getToggleState());
    applyView();
  };
  for (auto* b : {&divLevelDown_, &divLevelUp_}) addChildComponent(*b);
  addChildComponent(divLevel_);
  divLevel_.setJustificationType(juce::Justification::centred);
  divLevel_.setColour(juce::Label::textColourId, kText);
  divLevelDown_.setTooltip(TRANS("The divisionals' level before"));
  divLevelUp_.setTooltip(TRANS("The divisionals' next level"));
  divLevelDown_.onClick = [this] { proc_.stepDivisionalLevel(-1); };
  divLevelUp_.onClick = [this] { proc_.stepDivisionalLevel(1); };
  divLevelDown_.onRightClick = [this] { showMidiMenu(divLevelDown_, MidiTargetKind::DivisionalLevelDown, 0, false); };
  divLevelUp_.onRightClick = [this] { showMidiMenu(divLevelUp_, MidiTargetKind::DivisionalLevelUp, 0, false); };
  addChildComponent(pedalManual_);
  pedalManual_.setTooltip(TRANS("The manual whose divisionals take the Pedal's with them"));
  pedalManual_.onChange = [this] {
    const int index = pedalManual_.getSelectedId() - 1;
    if (index >= 0 && index < static_cast<int>(pedalManuals_.size()))
      proc_.setPedalManual(pedalManuals_[static_cast<size_t>(index)]);
  };
  pedalCoupler_.onRightClick = [this] {
    showMidiMenu(pedalCoupler_, MidiTargetKind::PedalCombinationsCoupled, kPedalCouplerTarget, true);
  };

  addAndMakeVisible(generalCancel_);
  generalCancel_.setTooltip(TRANS("General cancel: push in every stop, coupler and tremulant"));
  generalCancel_.onClick = [this] { proc_.pressGeneralCancel(); };
  generalCancel_.onRightClick = [this] {
    showMidiMenu(generalCancel_, MidiTargetKind::PlayerGeneralCancel, 0, false);
  };

  addAndMakeVisible(stepPrev_);
  stepPrev_.onClick = [this] { proc_.stepperPrev(); };
  stepPrev_.onRightClick = [this] {
    showMidiMenu(stepPrev_, MidiTargetKind::StepperPrev, 0, false);
  };
  addAndMakeVisible(stepNext_);
  stepNext_.onClick = [this] { proc_.stepperNext(); };
  stepNext_.onRightClick = [this] {
    showMidiMenu(stepNext_, MidiTargetKind::StepperNext, 0, false);
  };
  addAndMakeVisible(stepFirst_);
  stepFirst_.setTooltip(TRANS("The first frame"));
  stepFirst_.onClick = [this] { proc_.stepperFirst(); };
  stepFirst_.onRightClick = [this] {
    showMidiMenu(stepFirst_, MidiTargetKind::StepperFirst, 0, false);
  };
  addAndMakeVisible(stepOff_);
  stepOff_.setTooltip(TRANS("No frame: the sequencer back before frame 000, with the stops left as they are"));
  stepOff_.onClick = [this] { proc_.stepperOff(); };
  stepOff_.onRightClick = [this] { showMidiMenu(stepOff_, MidiTargetKind::StepperOff, 0, false); };
  addAndMakeVisible(stepLast_);
  stepLast_.setTooltip(TRANS("The last frame that holds anything"));
  stepLast_.onClick = [this] { proc_.stepperLast(); };
  stepLast_.onRightClick = [this] {
    showMidiMenu(stepLast_, MidiTargetKind::StepperLast, 0, false);
  };
  addAndMakeVisible(stepAgain_);
  stepAgain_.setTooltip(TRANS("The current frame again: its registration back after a change by hand"));
  stepAgain_.onClick = [this] { proc_.stepperGoto(std::max(proc_.playerCombinations().frame(), 1)); };
  stepAgain_.onRightClick = [this] {
    showMidiMenu(stepAgain_, MidiTargetKind::StepperCurrent, 0, false);
  };
  addAndMakeVisible(stepBack10_);
  stepBack10_.setTooltip(TRANS("Ten frames back"));
  stepBack10_.onClick = [this] { proc_.stepperJump(-10); };
  stepBack10_.onRightClick = [this] {
    showMidiMenu(stepBack10_, MidiTargetKind::StepperBack10, 0, false);
  };
  addAndMakeVisible(stepForward10_);
  stepForward10_.setTooltip(TRANS("Ten frames on"));
  stepForward10_.onClick = [this] { proc_.stepperJump(10); };
  stepForward10_.onRightClick = [this] {
    showMidiMenu(stepForward10_, MidiTargetKind::StepperForward10, 0, false);
  };
  for (int i = 0; i < 10; ++i) {
    // 0 to 9, as GrandOrgue's setter: the frame of the ten shown whose number
    // ends in the digit.
    const int digit = i;
    digits_[static_cast<size_t>(i)] = std::make_unique<PistonButton>(juce::String(digit));
    auto& b = *digits_[static_cast<size_t>(i)];
    addAndMakeVisible(b);
    b.setTooltip(TRANS("The frame ending in %1, among the ten shown").replace("%1", juce::String(digit)));
    b.onClick = [this, digit] { proc_.stepperDigit(digit); };
    b.onRightClick = [this, &b, digit] {
      showMidiMenu(b, MidiTargetKind::StepperDigit, static_cast<Id>(digit), false);
    };
  }
  addAndMakeVisible(framesLabel_);
  styleHeading(framesLabel_, TRANS("Frames"));
  for (auto* b : {&fewerFrames_, &moreFrames_}) addAndMakeVisible(*b);
  fewerFrames_.setTooltip(TRANS("Show ten frames fewer"));
  moreFrames_.setTooltip(TRANS("Show ten frames more"));
  const auto step = [this](Pistons kind, int direction) {
    return [this, kind, direction] {
      stepPistonCount(proc_, kind, direction);
      rebuild();
    };
  };
  fewerFrames_.onClick = step(Pistons::Frames, -1);
  moreFrames_.onClick = step(Pistons::Frames, 1);
  addAndMakeVisible(stepBack100_);
  stepBack100_.setTooltip(TRANS("A hundred frames back"));
  stepBack100_.onClick = [this] { proc_.stepperJump(-100); };
  stepBack100_.onRightClick = [this] { showMidiMenu(stepBack100_, MidiTargetKind::StepperBack100, 0, false); };
  addAndMakeVisible(stepForward100_);
  stepForward100_.setTooltip(TRANS("A hundred frames on"));
  stepForward100_.onClick = [this] { proc_.stepperJump(100); };
  stepForward100_.onRightClick = [this] { showMidiMenu(stepForward100_, MidiTargetKind::StepperForward100, 0, false); };
  addAndMakeVisible(frame_);
  frame_.setJustificationType(juce::Justification::centred);
  frame_.setColour(juce::Label::textColourId, kText);
  frame_.setTooltip(TRANS("Click to go to a frame by its number"));
  frame_.setMouseCursor(juce::MouseCursor::PointingHandCursor);
  frame_.onClick = [this] { askForFrame(proc_); };
  frame_.onRightClick = [this] { showFrameMenu(proc_, frame_); };
  addChildComponent(level_);
  level_.setJustificationType(juce::Justification::centred);
  level_.setColour(juce::Label::textColourId, kText);
  addAndMakeVisible(insertFrame_);
  insertFrame_.setTooltip(TRANS("Copy this frame into a new one after it; the frames after it move up one"));
  insertFrame_.onClick = [this] { proc_.stepperInsertFrame(); };
  addAndMakeVisible(deleteFrame_);
  deleteFrame_.setTooltip(TRANS("Take this frame out; the frames after it move down one"));
  deleteFrame_.onClick = [this] { proc_.stepperDeleteFrame(); };

  addAndMakeVisible(generalsLabel_);
  styleHeading(generalsLabel_, TRANS("Generals"));
  for (auto* b : {&fewerGenerals_, &moreGenerals_, &fewerDivisionals_, &moreDivisionals_})
    addAndMakeVisible(*b);
  fewerGenerals_.setTooltip(TRANS("Show fewer generals"));
  moreGenerals_.setTooltip(TRANS("Show more generals"));
  fewerDivisionals_.setTooltip(TRANS("Show fewer divisionals on each division"));
  moreDivisionals_.setTooltip(TRANS("Show more divisionals on each division"));
  fewerGenerals_.onClick = step(Pistons::Generals, -1);
  moreGenerals_.onClick = step(Pistons::Generals, 1);
  addChildComponent(readyMade_);
  readyMade_.setTooltip(TRANS("PP, P, MF, F, Plein jeu and Tutti, built from this organ's stop names, in the "
                              "generals not yet set"));
  readyMade_.onClick = [this] {
    juce::Component::SafePointer<CombinationsPanel> safe(this);
    juce::AlertWindow::showOkCancelBox(
        juce::MessageBoxIconType::QuestionIcon, TRANS("Ready-made registrations"),
        TRANS("Fill the generals not yet set with PP, P, MF, F, Plein jeu and Tutti, built from this organ's stop "
              "names? Generals already set stay as they are. Each can be changed with Set, and renamed, "
              "afterwards."),
        TRANS("Fill"), TRANS("Cancel"), this, juce::ModalCallbackFunction::create([safe](int result) {
          if (result != 1 || safe == nullptr) return;
          safe->proc_.fillReadyMadeGenerals();
          safe->rebuild();
          safe->applyView();
        }));
  };
  addChildComponent(crescendoLabel_);
  styleHeading(crescendoLabel_, TRANS("Crescendo"));
  for (juce::Component* c : std::initializer_list<juce::Component*>{&crescendoDown_, &crescendoUp_, &crescendoStep_,
                                                                     &crescendoClear_, &crescendoFill_})
    addChildComponent(c);
  crescendoStep_.setJustificationType(juce::Justification::centred);
  crescendoStep_.setColour(juce::Label::textColourId, kText);
  crescendoDown_.setTooltip(TRANS("The crescendo pedal a step back"));
  crescendoUp_.setTooltip(TRANS("The crescendo pedal a step on"));
  crescendoStep_.setTooltip(TRANS("Move the crescendo pedal to a step, draw the stops it should add, and press Set. "
                                  "A step not set adds what the step below it adds."));
  crescendoDown_.onClick = [this] { proc_.gotoCrescendoStep(proc_.playerCrescendoStep() - 1); };
  crescendoUp_.onClick = [this] { proc_.gotoCrescendoStep(proc_.playerCrescendoStep() + 1); };
  // Learned on a console's buttons with a right-click, as the sequencer's (#1371).
  crescendoDown_.onRightClick = [this] { showMidiMenu(crescendoDown_, MidiTargetKind::CrescendoDown, 0, false); };
  crescendoUp_.onRightClick = [this] { showMidiMenu(crescendoUp_, MidiTargetKind::CrescendoUp, 0, false); };
  crescendoClear_.setTooltip(TRANS("Empty the step the pedal is on"));
  crescendoClear_.onClick = [this] { proc_.clearCrescendoStep(proc_.playerCrescendoStep()); };
  crescendoFill_.setTooltip(TRANS("All 32 steps from this organ's stop names, from PP to Tutti, a few stops a step"));
  crescendoFill_.onClick = [this] {
    juce::Component::SafePointer<CombinationsPanel> safe(this);
    juce::AlertWindow::showOkCancelBox(
        juce::MessageBoxIconType::QuestionIcon, TRANS("Ready-made crescendo"),
        TRANS("Fill the 32 crescendo steps from this organ's stop names, from PP to Tutti? Each step can be changed "
              "with Set afterwards."),
        TRANS("Fill"), TRANS("Cancel"), this, juce::ModalCallbackFunction::create([safe](int result) {
          if (result != 1 || safe == nullptr) return;
          safe->proc_.fillCrescendoSteps();
          safe->refreshState();
        }));
  };

  fewerDivisionals_.onClick = step(Pistons::Divisionals, -1);
  moreDivisionals_.onClick = step(Pistons::Divisionals, 1);

  addAndMakeVisible(divisionalsLabel_);
  styleHeading(divisionalsLabel_, TRANS("Divisionals"));

  addAndMakeVisible(reversiblesLabel_);
  styleHeading(reversiblesLabel_, TRANS("Reversibles"));
  for (auto* b : {&fewerReversibles_, &moreReversibles_}) addAndMakeVisible(*b);
  fewerReversibles_.setTooltip(TRANS("Show ten reversibles fewer"));
  moreReversibles_.setTooltip(TRANS("Show ten reversibles more"));
  fewerReversibles_.onClick = step(Pistons::Reversibles, -1);
  moreReversibles_.onClick = step(Pistons::Reversibles, 1);
  addAndMakeVisible(scopedLabel_);
  styleHeading(scopedLabel_, TRANS("Scoped pistons"));
  for (auto* b : {&fewerScoped_, &moreScoped_}) addAndMakeVisible(*b);
  fewerScoped_.setTooltip(TRANS("Show ten scoped pistons fewer"));
  moreScoped_.setTooltip(TRANS("Show ten scoped pistons more"));
  fewerScoped_.onClick = step(Pistons::Scoped, -1);
  moreScoped_.onClick = step(Pistons::Scoped, 1);
  for (auto* b : {&showScope_, &setScope_}) {
    addAndMakeVisible(*b);
    b->setClickingTogglesState(true);
  }
  showScope_.setTooltip(TRANS("While on, a scoped piston draws its scope on the organ and puts every other "
                              "control off. Turned off, the registration comes back"));
  showScope_.onClick = [this] { proc_.setShowScope(showScope_.getToggleState()); };
  showScope_.onRightClick = [this] { showMidiMenu(showScope_, MidiTargetKind::ScopeShow, 0, true); };
  setScope_.setTooltip(TRANS("Then press a scoped piston: it takes the controls drawn now as its scope"));
  setScope_.onClick = [this] { proc_.setScopeArmed(setScope_.getToggleState()); };
  setScope_.onRightClick = [this] { showMidiMenu(setScope_, MidiTargetKind::ScopeSet, 0, true); };
  for (juce::Label* l : {&generalsLabel_, &divisionalsLabel_, &reversiblesLabel_, &scopedLabel_}) {
    l->addMouseListener(this, false);
    l->setMouseCursor(juce::MouseCursor::PointingHandCursor);
    l->setTooltip(TRANS("Click to fold or open"));
  }

  addAndMakeVisible(setLabel_);
  styleHeading(setLabel_, TRANS("Set in use"));
  addAndMakeVisible(setBox_);
  setBox_.onChange = [this] {
    const int idx = setBox_.getSelectedId() - 1;
    if (idx < 0 || idx >= static_cast<int>(setNames_.size())) return;
    const std::string want = setNames_[static_cast<size_t>(idx)];
    if (want == proc_.combinationSetName()) return;
    // Switching saves the set being left first, so nothing just captured is
    // lost by changing books.
    proc_.switchCombinationSet(want);
    proc_.saveSettings();
  };
  addAndMakeVisible(setNew_);
  setNew_.onClick = [this] {
    setPrompt_ = std::make_unique<juce::AlertWindow>(
        TRANS("Save as new set"), TRANS("A name for this registration set:"),
        juce::MessageBoxIconType::NoIcon);
    setPrompt_->addTextEditor("name", "", TRANS("Name"));
    setPrompt_->addButton(TRANS("Save"), 1);
    setPrompt_->addButton(TRANS("Cancel"), 0);
    setPrompt_->enterModalState(
        true, juce::ModalCallbackFunction::create([safe = SafePointer<CombinationsPanel>(this)](int result) {
          if (safe == nullptr) return;
          const juce::String name =
              result == 1 && safe->setPrompt_ != nullptr
                  ? safe->setPrompt_->getTextEditorContents("name").trim()
                  : juce::String();
          safe->setPrompt_.reset();
          if (name.isNotEmpty()) safe->saveSetAs(name, false);
        }));
  };
  addAndMakeVisible(setDelete_);
  setDelete_.onClick = [this] {
    const std::string live = proc_.combinationSetName();
    if (live.empty()) return;  // the default set cannot be deleted
    juce::AlertWindow::showOkCancelBox(
        juce::MessageBoxIconType::QuestionIcon, TRANS("Delete set"),
        TRANS("Delete the set %1 and every registration in it?").replace("%1", juce::String(live)), TRANS("Delete"),
        TRANS("Cancel"), this,
        juce::ModalCallbackFunction::create(
            [safe = SafePointer<CombinationsPanel>(this), live, loads = proc_.organLoads()](int result) {
              // Another organ may have a set of that name.
              if (result != 1 || safe == nullptr || safe->proc_.organLoads() != loads) return;
              auto& proc = safe->proc_;
              if (proc.combinationSetName() == live) proc.switchCombinationSet("");
              proc.deleteCombinationSet(live);
              proc.saveSettings();
              safe->refreshSets();
            }));
  };
  // What stores, empties or renames waits for the code while the lock covers
  // the combinations (#1843); recalling them stays free.
  for (juce::Button* b : std::initializer_list<juce::Button*>{
           &setter_, &setScope_, &insertFrame_, &deleteFrame_, &readyMade_, &crescendoClear_, &crescendoFill_,
           &fewerGenerals_, &fewerDivisionals_, &fewerReversibles_, &fewerScoped_, &setNew_, &setDelete_}) {
    b->onClick = [this, b, press = b->onClick] {
      if (combinationsHeld(proc_)) {
        if (b->getClickingTogglesState()) b->setToggleState(!b->getToggleState(), juce::dontSendNotification);
        return;
      }
      press();
    };
  }

  addAndMakeVisible(note_);
  note_.setColour(juce::Label::textColourId, kTextDim);
  note_.setFont(juce::Font(juce::FontOptions(13.0f)));
  note_.setJustificationType(juce::Justification::topLeft);

  rebuild();
  // Sequencer or levels (#1246): the frames as GrandOrgue's sequencer, or
  // read as levels of generals, as English consoles have them.
  addChildComponent(style_);
  style_.addItem(TRANS("Sequencer"), 1);
  // Levels in one entry, numbered as the console's pistons are (#1259); how
  // many generals a level holds is set beside it, as the divisionals are.
  style_.addItem(TRANS("Levels from 1"), 2);
  style_.addItem(TRANS("Levels from 0"), 3);
  style_.setTooltip(TRANS("The stepper as GrandOrgue's sequencer, frames 000 to 998, or as levels of generals: "
                          "- and + step through the generals, the level buttons move a level, and the numbered "
                          "buttons pick a general of the level"));
  style_.onChange = [this] {
    const int id = style_.getSelectedId();
    if (id <= 0) return;
    proc_.setStepperLevels(id > 1);
    if (id > 1) proc_.setLevelsFromZero(id == 3);
    applyView();
  };
  for (auto* b : {&fewerLevel_, &moreLevel_}) addChildComponent(*b);
  addChildComponent(levelSize_);
  levelSize_.setJustificationType(juce::Justification::centred);
  levelSize_.setColour(juce::Label::textColourId, kText);
  fewerLevel_.setTooltip(TRANS("Fewer generals in each level"));
  moreLevel_.setTooltip(TRANS("More generals in each level"));
  fewerLevel_.onClick = [this] {
    proc_.setLevelSize(proc_.levelSize() - 1);
    applyView();
  };
  moreLevel_.onClick = [this] {
    proc_.setLevelSize(proc_.levelSize() + 1);
    applyView();
  };
  applyView();
  startTimerHz(10);
}

void CombinationsPanel::applyView() {
  simple_ = proc_.simpleMode();
  levels_ = simple_ || proc_.stepperLevels();
  const int perLevel = proc_.levelStep();
  style_.setSelectedId(proc_.stepperLevels() ? (proc_.levelsFromZero() ? 3 : 2) : 1, juce::dontSendNotification);
  style_.setVisible(!simple_ && sequencerShown());
  const bool sized = !simple_ && proc_.stepperLevels() && sequencerShown();
  for (juce::Component* c : std::initializer_list<juce::Component*>{&fewerLevel_, &moreLevel_, &levelSize_})
    c->setVisible(sized);
  levelSize_.setText(TRANS("%1 a level").replace("%1", juce::String(proc_.levelSize())), juce::dontSendNotification);
  fewerLevel_.setEnabled(proc_.levelSize() > 1);
  moreLevel_.setEnabled(proc_.levelSize() < MasterpieceProcessor::kMaxLevelSize);
  const bool frames = !levels_ && sequencerShown();
  for (juce::Component* c :
       std::initializer_list<juce::Component*>{&stepFirst_, &stepOff_, &stepLast_, &stepAgain_, &frame_, &insertFrame_, &deleteFrame_})
    c->setVisible(frames);
  for (juce::Component* c :
       std::initializer_list<juce::Component*>{&stepPrev_, &stepNext_, &stepBack10_, &stepForward10_})
    c->setVisible(sequencerShown());
  for (size_t i = 0; i < digits_.size(); ++i)
    digits_[i]->setVisible(sequencerShown() && static_cast<int>(i) < perLevel);
  level_.setVisible(levels_ && sequencerShown());
  for (juce::Component* c :
       std::initializer_list<juce::Component*>{&framesLabel_, &fewerFrames_, &moreFrames_, &stepBack100_, &stepForward100_})
    c->setVisible(framesShown());
  fewerFrames_.setEnabled(!hundred_.empty());
  moreFrames_.setEnabled(hundred_.size() < 100);
  for (auto& b : hundred_) b->setVisible(framesShown());
  // The generals in their own rows in both views, as before the levels came.
  const bool generals = combinationsShown();
  const bool generalsOpen = generals && !folded(kFoldGenerals);
  generalsLabel_.setVisible(generals);
  headingText(generalsLabel_, TRANS("Generals"), kFoldGenerals);
  for (juce::Component* c : std::initializer_list<juce::Component*>{&fewerGenerals_, &moreGenerals_, &readyMade_})
    c->setVisible(generalsOpen);
  for (auto& b : generals_) b->setVisible(generalsOpen);
  const bool divisionals = combinationsShown() && !divisions_.empty();
  const bool divisionalsOpen = divisionals && !folded(kFoldDivisionals);
  divisionalsLabel_.setVisible(divisionals);
  headingText(divisionalsLabel_, TRANS("Divisionals"), kFoldDivisionals);
  for (juce::Component* c : std::initializer_list<juce::Component*>{&fewerDivisionals_, &moreDivisionals_})
    c->setVisible(divisionalsOpen);
  for (auto& d : divisions_) {
    d.name->setVisible(divisionalsOpen);
    for (auto& b : d.pistons) b->setVisible(divisionalsOpen);
    if (d.cancel != nullptr) d.cancel->setVisible(divisionalsOpen);
  }
  const bool reversibles = !simple_ && combinationsShown();
  const bool reversiblesOpen = reversibles && !folded(kFoldReversibles);
  reversiblesLabel_.setVisible(reversibles);
  headingText(reversiblesLabel_, TRANS("Reversibles"), kFoldReversibles);
  for (juce::Component* c : std::initializer_list<juce::Component*>{&fewerReversibles_, &moreReversibles_})
    c->setVisible(reversiblesOpen);
  fewerReversibles_.setEnabled(!reversibles_.empty());
  moreReversibles_.setEnabled(static_cast<int>(reversibles_.size()) < PlayerCombinations::kMaxReversibles);
  for (auto& b : reversibles_) b->setVisible(reversiblesOpen);
  const bool scopedOpen = reversibles && !folded(kFoldScoped);
  scopedLabel_.setVisible(reversibles);
  headingText(scopedLabel_, TRANS("Scoped pistons"), kFoldScoped);
  for (juce::Component* c : std::initializer_list<juce::Component*>{&fewerScoped_, &moreScoped_, &showScope_, &setScope_})
    c->setVisible(scopedOpen);
  fewerScoped_.setEnabled(!scoped_.empty());
  moreScoped_.setEnabled(static_cast<int>(scoped_.size()) < PlayerCombinations::kMaxScoped);
  for (auto& b : scoped_) b->setVisible(scopedOpen);
  for (auto& l : scopedRowNames_) l->setVisible(scopedOpen);
  for (juce::Component* c : std::initializer_list<juce::Component*>{
           &crescendoLabel_, &crescendoDown_, &crescendoUp_, &crescendoStep_, &crescendoClear_, &crescendoFill_})
    c->setVisible(crescendoShown());
  pedalCoupler_.setVisible(divisionalsOpen && proc_.coupledDivisions().valid());
  pedalManual_.setVisible(pedalCoupler_.isVisible());
  const bool ownShown = divisionalsOpen && !simple_ && proc_.stepperLevels();
  divOwnLevel_.setVisible(ownShown);
  for (juce::Component* c : std::initializer_list<juce::Component*>{&divLevelDown_, &divLevel_, &divLevelUp_})
    c->setVisible(ownShown && proc_.ownDivisionalLevels());
  stepPrev_.setButtonText(levels_ ? "-" : "<");
  stepNext_.setButtonText(levels_ ? "+" : ">");
  stepPrev_.setTooltip(levels_ ? TRANS("The general before") : juce::String());
  stepNext_.setTooltip(levels_ ? TRANS("The next general") : juce::String());
  stepBack10_.setButtonText("-" + juce::String(perLevel));
  stepForward10_.setButtonText("+" + juce::String(perLevel));
  stepBack10_.setTooltip(levels_ ? TRANS("The level before") : TRANS("Ten frames back"));
  stepForward10_.setTooltip(levels_ ? TRANS("The next level") : TRANS("Ten frames on"));
  for (int i = 0; i < 10; ++i) {
    // Levels number their generals from 1; the sequencer's digits are the
    // last figure of a frame, from 0.
    const int shown = levels_ && !proc_.levelsFromZero() ? i + 1 : i;
    digits_[static_cast<size_t>(i)]->setButtonText(juce::String(shown));
    digits_[static_cast<size_t>(i)]->setTooltip(
        levels_ ? TRANS("General %1 of this level").replace("%1", juce::String(shown))
                : TRANS("The frame ending in %1, among the ten shown").replace("%1", juce::String(i)));
  }
  const int w = std::max(getWidth(), preferredWidth());
  setSize(w, preferredHeight(w));
  resized();
  if (onWidthChanged) onWidthChanged();
}

CombinationsPanel::~CombinationsPanel() { stopTimer(); }

void CombinationsPanel::rebuild() {
  const auto& pc = proc_.playerCombinations();

  generals_.clear();
  for (int n = 1; n <= pc.generalCount(); ++n) {
    auto b = std::make_unique<PistonButton>(juce::String(n));
    b->setLookAndFeel(&pistonLook_);
    auto* raw = b.get();
    labelGeneral(*b, n);
    b->onClick = [this, n] { proc_.pressGeneral(n); };
    b->onRightClick = [this, raw, n] {
      showMidiMenu(*raw, MidiTargetKind::PlayerGeneral, n, false);
    };
    addChildComponent(*b);
    generals_.push_back(std::move(b));
  }

  hundred_.clear();
  for (int n = 0; n < proc_.frameButtons(); ++n) {
    const auto figures = juce::String::formatted("%02d", n);
    auto b = std::make_unique<PistonButton>(figures);
    b->setLookAndFeel(&pistonLook_);
    b->setTooltip(TRANS("The frame ending in %1, among the hundred shown").replace("%1", figures));
    b->onClick = [this, n] { proc_.stepperHundred(n); };
    auto* raw = b.get();
    b->onRightClick = [this, raw, n] { showMidiMenu(*raw, MidiTargetKind::StepperHundred, n, false); };
    addAndMakeVisible(*b);
    hundred_.push_back(std::move(b));
  }
  reversibles_.clear();
  for (int n = 1; n <= pc.reversibleCount(); ++n) {
    auto b = std::make_unique<PistonButton>(juce::String(n));
    b->setLookAndFeel(&pistonLook_);
    auto* raw = b.get();
    labelReversible(*b, n);
    b->onClick = [this, n] { proc_.pressReversible(n); };
    b->onRightClick = [this, raw, n] { showMidiMenu(*raw, MidiTargetKind::PlayerReversible, n, false); };
    addChildComponent(*b);
    reversibles_.push_back(std::move(b));
  }

  scoped_.clear();
  for (int n = 1; n <= pc.scopedCount(); ++n) {
    auto b = std::make_unique<PistonButton>(juce::String(n));
    b->setLookAndFeel(&pistonLook_);
    auto* raw = b.get();
    labelScoped(*b, n);
    b->onClick = [this, n] { proc_.pressScoped(n); };
    b->onRightClick = [this, raw, n] { showMidiMenu(*raw, MidiTargetKind::PlayerScoped, n, false); };
    addChildComponent(*b);
    scoped_.push_back(std::move(b));
  }
  scopedRowNames_.clear();
  for (int row = 0; row < (static_cast<int>(scoped_.size()) + kScopedPerRow - 1) / kScopedPerRow; ++row) {
    auto l = std::make_unique<juce::Label>();
    l->setText(juce::String(juce::CharPointer_UTF8(pc.scopedRowName(row).c_str())), juce::dontSendNotification);
    l->setEditable(false, true, false);
    l->setColour(juce::Label::textColourId, juce::Colour(0xffb9c2d0));
    l->setTooltip(TRANS("A label for this row: double-click to write it"));
    l->onTextChange = [this, row, raw = l.get()] {
      // Held by the lock, the next look puts the label back.
      if (!combinationsHeld(proc_)) proc_.setScopedRowName(row, raw->getText());
    };
    addChildComponent(*l);
    scopedRowNames_.push_back(std::move(l));
  }

  divisions_.clear();
  for (const auto& d : pc.divisions()) {
    DivisionRow row;
    row.divisionId = d.divisionId;
    row.name = std::make_unique<RowNameLabel>();
    const Id div = d.divisionId;
    // A linked division shows whom it goes with (D#1214).
    juce::StringArray with;
    for (const auto& o : pc.divisions())
      if (o.divisionId != div && proc_.divisionsLinked(div, o.divisionId)) with.add(juce::String::fromUTF8(o.name.c_str()));
    row.name->setText(with.isEmpty() ? juce::String(d.name) : juce::String(d.name) + " + " + with.joinIntoString(" + "),
                      juce::dontSendNotification);
    row.name->setTooltip(with.isEmpty()
                             ? TRANS("Right-click to link this division's divisionals with another division's")
                             : TRANS("Its divisionals recall, store and cancel those of %1 with the same number")
                                   .replace("%1", with.joinIntoString(", ")));
    row.name->setColour(juce::Label::textColourId, kText);
    row.name->onRightClick = [this, div, raw = row.name.get()] {
      juce::PopupMenu menu;
      menu.addSectionHeader(TRANS("Link divisionals with"));
      std::vector<Id> others;
      for (const auto& o : proc_.playerCombinations().divisions()) {
        if (o.divisionId == div) continue;
        others.push_back(o.divisionId);
        menu.addItem(static_cast<int>(others.size()), juce::String::fromUTF8(o.name.c_str()), true,
                     proc_.divisionsLinked(div, o.divisionId));
      }
      juce::Component::SafePointer<CombinationsPanel> safe(this);
      showMenu(menu, juce::PopupMenu::Options().withTargetComponent(raw), [safe, div, others](int choice) {
        if (safe == nullptr || choice < 1 || choice > static_cast<int>(others.size())) return;
        const Id other = others[static_cast<size_t>(choice - 1)];
        safe->proc_.setDivisionsLinked(div, other, !safe->proc_.divisionsLinked(div, other));
        safe->rebuild();
        safe->applyView();
      });
    };
    addAndMakeVisible(*row.name);
    for (int n = 1; n <= pc.divisionalCount(); ++n) {
      auto b = std::make_unique<PistonButton>(juce::String(n));
      b->setLookAndFeel(&pistonLook_);
      labelDivisional(*b, div, n);
      auto* raw = b.get();
      b->onClick = [this, div, n] { proc_.pressDivisional(div, n); };
      b->onRightClick = [this, raw, div, n] {
        showMidiMenu(*raw, MidiTargetKind::PlayerDivisional,
                     playerDivisionalTarget(div, n), false);
      };
      addAndMakeVisible(*b);
      row.pistons.push_back(std::move(b));
    }
    row.cancel = std::make_unique<PistonButton>("0");
    row.cancel->setLookAndFeel(&pistonLook_);
    row.cancel->setTooltip(TRANS("Cancel this division"));
    auto* raw = row.cancel.get();
    row.cancel->onClick = [this, div] { proc_.pressDivisionalCancel(div); };
    row.cancel->onRightClick = [this, raw, div] {
      showMidiMenu(*raw, MidiTargetKind::PlayerDivisionalCancel, div, false);
    };
    addAndMakeVisible(*row.cancel);
    divisions_.push_back(std::move(row));
  }
  divisionalsLabel_.setVisible(!divisions_.empty());
  fewerDivisionals_.setVisible(!divisions_.empty());
  moreDivisionals_.setVisible(!divisions_.empty());
  {
    const CoupledDivisions cd = proc_.coupledDivisions();
    pedalManual_.clear(juce::dontSendNotification);
    pedalManuals_.clear();
    for (const auto& d : proc_.playerCombinations().divisions()) {
      if (d.divisionId == cd.pedal) continue;
      pedalManuals_.push_back(d.divisionId);
      pedalManual_.addItem(juce::String::fromUTF8(d.name.c_str()), static_cast<int>(pedalManuals_.size()));
      if (d.divisionId == cd.manual)
        pedalManual_.setSelectedId(static_cast<int>(pedalManuals_.size()), juce::dontSendNotification);
    }
    pedalCoupler_.setVisible(cd.valid() && !divisions_.empty() && combinationsShown());
    pedalManual_.setVisible(pedalCoupler_.isVisible());
  }

  refreshSets();
  refreshState();
  applyView();
  const int w = std::max(getWidth(), preferredWidth());
  setSize(w, preferredHeight(w));
  resized();
  if (onWidthChanged) onWidthChanged();
}

int CombinationsPanel::preferredHeight(int /*width*/) const {
  const auto& pc = proc_.playerCombinations();
  int h = kMargin + kRow + kSection;
  if (sequencerShown()) h += kGap + kRow;
  if (framesShown()) h += kGap + kHeading + frameRows() * (scaled(kRow) + kGap);
  if (combinationsShown()) {
    h += kHeading + kSection;
    if (!folded(kFoldGenerals)) h += kGap + generalRows(pc.generalCount()) * (generalH() + kGap);
  }
  if (combinationsShown() && !divisions_.empty()) {
    h += kHeading + kSection;
    if (!folded(kFoldDivisionals))
      h += kGap + static_cast<int>(divisions_.size()) * divisionalRows() * (divisionalH() + kGap);
  }
  if (!simple_ && combinationsShown()) {
    h += kHeading + kSection;
    if (!folded(kFoldReversibles) && !reversibles_.empty())
      h += kGap + reversibleRows() * (scaled(namedReversibles() ? kNamedRow : kRow) + kGap);
    h += kHeading + kSection;
    if (!folded(kFoldScoped) && !scoped_.empty())
      h += kGap + scopedRows() * (scaled(namedScoped() ? kNamedRow : kRow) + kGap);
  }
  if (crescendoShown()) h += kRow + kSection;
  h += kRow + kGap + kNoteH + kMargin;
  return h;
}

namespace {
// A button as wide as its word, and `least` at least.
int wordW(const juce::TextButton& b, int least = 56) { return roomFor(b, least - 2, kRow - 2) + 2; }
// Two buttons that belong together, as wide as the longer word.
int pairW(const juce::TextButton& a, const juce::TextButton& b, int least) { return std::max(wordW(a, least), wordW(b, least)); }
}  // namespace

int CombinationsPanel::nameW() const {
  return columnFor({&framesLabel_, &generalsLabel_, &divisionalsLabel_, &reversiblesLabel_, &scopedLabel_, &crescendoLabel_, &setLabel_},
                   kDivisionLabelW, 260);
}

// The widths resized() lays out, row by row.
int CombinationsPanel::preferredWidth() const {
  const auto& pc = proc_.playerCombinations();
  const int names = nameW(), tens = pairW(stepBack10_, stepForward10_, levels_ ? 48 : 40);
  int w = levels_ ? 56 + kGap + 56 + 12 + tens + 48 + 110 + 48 + tens
                  : 56 + kGap + 56 + 12 + 40 + 34 + tens + 34 + 110 + 34 + tens + 34 + wordW(stepAgain_) + kGap * 2 +
                        wordW(insertFrame_) + wordW(deleteFrame_);
  if (!simple_) w += kGap * 2 + kStyleW;
  if (!simple_ && proc_.stepperLevels()) w += 26 + 26 + 70;
  w = std::max(w, names + std::min(pc.generalCount(), generalsPerRow()) * (generalW() + kGap));
  if (!reversibles_.empty())
    w = std::max(w, names + std::min(static_cast<int>(reversibles_.size()), reversiblesPerRow()) *
                                          (scaled(namedReversibles() ? kNamedPistonW : kPistonW) + kGap));
  if (!scoped_.empty())
    w = std::max(w, names + std::min(static_cast<int>(scoped_.size()), scopedPerRow()) *
                                          (scaled(namedScoped() ? kNamedPistonW : kPistonW) + kGap));
  if (!simple_) w = std::max(w, names + 26 + 26 + kGap * 2 + wordW(showScope_, 100) + wordW(setScope_, 90));
  if (!divisions_.empty()) {
    w = std::max(w, names + 26 + 26 + kGap * 2 + 170 +
                        (!simple_ && proc_.stepperLevels() ? 90 + 150 + 26 + 70 + 26 : 0));
    w = std::max(w, names + divisionalsPerRow() * (divisionalW() + kGap) + kGap * 2 + scaled(kPistonW));
  }
  w = std::max(w, names + 200 + kGap + wordW(setNew_, 90) + wordW(setDelete_, 70));
  return w + 2 * kMargin;
}

void CombinationsPanel::resized() {
  if (proc_.organLoading()) return;  // laid out again once the load ends (rebuild)
  pistonLook_.percent = scaled(100);
  auto r = getLocalBounds().reduced(kMargin, 0);
  r.removeFromTop(kMargin);

  auto row = r.removeFromTop(kRow);
  setter_.setBounds(row.removeFromLeft(56).reduced(1));
  row.removeFromLeft(kGap);
  generalCancel_.setBounds(row.removeFromLeft(56).reduced(1));
  row.removeFromLeft(12);
  if (!simple_) style_.setBounds(row.removeFromRight(kStyleW).reduced(1));
  if (fewerLevel_.isVisible()) {
    moreLevel_.setBounds(row.removeFromRight(26).reduced(1));
    levelSize_.setBounds(row.removeFromRight(70));
    fewerLevel_.setBounds(row.removeFromRight(26).reduced(1));
  }
  const int names = nameW(), tens = pairW(stepBack10_, stepForward10_, levels_ ? 48 : 40);
  if (levels_) {
    stepBack10_.setBounds(row.removeFromLeft(tens).reduced(1));
    stepPrev_.setBounds(row.removeFromLeft(48).reduced(1));
    level_.setBounds(row.removeFromLeft(110));
    stepNext_.setBounds(row.removeFromLeft(48).reduced(1));
    stepForward10_.setBounds(row.removeFromLeft(tens).reduced(1));
  } else {
    stepOff_.setBounds(row.removeFromLeft(40).reduced(1));
    stepFirst_.setBounds(row.removeFromLeft(34).reduced(1));
    stepBack10_.setBounds(row.removeFromLeft(tens).reduced(1));
    stepPrev_.setBounds(row.removeFromLeft(34).reduced(1));
    frame_.setBounds(row.removeFromLeft(110));
    stepNext_.setBounds(row.removeFromLeft(34).reduced(1));
    stepForward10_.setBounds(row.removeFromLeft(tens).reduced(1));
    stepLast_.setBounds(row.removeFromLeft(34).reduced(1));
    stepAgain_.setBounds(row.removeFromLeft(wordW(stepAgain_)).reduced(1));
    row.removeFromLeft(kGap * 2);
    insertFrame_.setBounds(row.removeFromLeft(wordW(insertFrame_)).reduced(1));
    deleteFrame_.setBounds(row.removeFromLeft(wordW(deleteFrame_)).reduced(1));
  }

  // The digits take the row's width in ten equal cells.
  if (sequencerShown()) {
    row = r.removeFromTop(kRow);
    const int perLevel = proc_.levelStep();
    const int cell = row.getWidth() / 10;
    for (int i = 0; i < perLevel && i < static_cast<int>(digits_.size()); ++i)
      digits_[static_cast<size_t>(i)]->setBounds(row.removeFromLeft(cell).reduced(1));
  }
  if (framesShown()) {
    r.removeFromTop(kGap);
    row = r.removeFromTop(kHeading);
    framesLabel_.setBounds(row.removeFromLeft(names));
    fewerFrames_.setBounds(row.removeFromLeft(26).reduced(1));
    moreFrames_.setBounds(row.removeFromLeft(26).reduced(1));
    row.removeFromLeft(kGap * 2);
    stepBack100_.setBounds(row.removeFromLeft(56).reduced(1));
    stepForward100_.setBounds(row.removeFromLeft(56).reduced(1));
    // Under the digits, a column for each.
    const int cell = r.getWidth() / 10, h = scaled(kRow);
    for (size_t i = 0; i < hundred_.size(); ++i)
      hundred_[i]->setBounds(juce::Rectangle<int>(r.getX() + static_cast<int>(i % 10) * cell,
                                                  r.getY() + kGap + static_cast<int>(i / 10) * (h + kGap), cell, h)
                                 .reduced(1));
    r.removeFromTop(frameRows() * (h + kGap));
  }
  r.removeFromTop(kSection);

  if (combinationsShown() && folded(kFoldGenerals)) {
    generalsLabel_.setBounds(r.removeFromTop(kHeading).removeFromLeft(names));
    r.removeFromTop(kSection);
  } else if (combinationsShown()) {
    row = r.removeFromTop(kHeading);
    generalsLabel_.setBounds(row.removeFromLeft(names));
    fewerGenerals_.setBounds(row.removeFromLeft(26).reduced(1));
    moreGenerals_.setBounds(row.removeFromLeft(26).reduced(1));
    row.removeFromLeft(kGap);
    readyMade_.setBounds(row.removeFromLeft(110).reduced(1));
    r.removeFromTop(kGap);
    const int gw = generalW(), gh = generalH(), per = generalsPerRow();
    for (size_t i = 0; i < generals_.size(); ++i) {
      const int col = static_cast<int>(i) % per;
      const int line = static_cast<int>(i) / per;
      generals_[i]->setBounds(r.getX() + names + col * (gw + kGap), r.getY() + line * (gh + kGap), gw, gh);
    }
    r.removeFromTop(generalRows(static_cast<int>(generals_.size())) * (gh + kGap));
    r.removeFromTop(kSection);
  }

  if (combinationsShown() && !divisions_.empty() && folded(kFoldDivisionals)) {
    divisionalsLabel_.setBounds(r.removeFromTop(kHeading).removeFromLeft(names));
    r.removeFromTop(kSection);
  } else if (combinationsShown() && !divisions_.empty()) {
    row = r.removeFromTop(kHeading);
    divisionalsLabel_.setBounds(row.removeFromLeft(names));
    fewerDivisionals_.setBounds(row.removeFromLeft(26).reduced(1));
    moreDivisionals_.setBounds(row.removeFromLeft(26).reduced(1));
    row.removeFromLeft(kGap * 2);
    pedalCoupler_.setBounds(row.removeFromLeft(juce::jmin(row.getWidth(), 90)).reduced(1));
    pedalManual_.setBounds(row.removeFromLeft(juce::jmin(row.getWidth(), 150)).reduced(1));
    if (divOwnLevel_.isVisible()) {
      divLevelUp_.setBounds(row.removeFromRight(26).reduced(1));
      divLevel_.setBounds(row.removeFromRight(70));
      divLevelDown_.setBounds(row.removeFromRight(26).reduced(1));
      divOwnLevel_.setBounds(row.removeFromRight(90).reduced(1));
    }
    r.removeFromTop(kGap);
    const int dw = divisionalW(), dh = divisionalH(), per = divisionalsPerRow(), lines = divisionalRows();
    for (auto& d : divisions_) {
      auto block = r.removeFromTop(lines * (dh + kGap));
      d.name->setBounds(block.getX(), block.getY(), names, dh);
      const int left = block.getX() + names;
      for (size_t i = 0; i < d.pistons.size(); ++i) {
        const int col = static_cast<int>(i) % per;
        const int line = static_cast<int>(i) / per;
        d.pistons[i]->setBounds(left + col * (dw + kGap), block.getY() + line * (dh + kGap), dw, dh);
      }
      // The cancel at the end of the first line, the height of a plain piston.
      d.cancel->setBounds(left + per * (dw + kGap) + kGap * 2, block.getY(), scaled(kPistonW), scaled(kRow));
    }
    r.removeFromTop(kSection);
  }

  if (!simple_ && combinationsShown()) {
    row = r.removeFromTop(kHeading);
    reversiblesLabel_.setBounds(row.removeFromLeft(names));
    if (!folded(kFoldReversibles)) {
      fewerReversibles_.setBounds(row.removeFromLeft(26).reduced(1));
      moreReversibles_.setBounds(row.removeFromLeft(26).reduced(1));
      if (!reversibles_.empty()) {
        r.removeFromTop(kGap);
        const bool named = namedReversibles();
        const int w = scaled(named ? kNamedPistonW : kPistonW), h = scaled(named ? kNamedRow : kRow);
        const int per = reversiblesPerRow();
        for (size_t i = 0; i < reversibles_.size(); ++i) {
          const int col = static_cast<int>(i) % per;
          const int line = static_cast<int>(i) / per;
          reversibles_[i]->setBounds(r.getX() + names + col * (w + kGap), r.getY() + line * (h + kGap), w, h);
        }
        r.removeFromTop(reversibleRows() * (h + kGap));
      }
    }
    r.removeFromTop(kSection);

    row = r.removeFromTop(kHeading);
    scopedLabel_.setBounds(row.removeFromLeft(names));
    if (!folded(kFoldScoped)) {
      fewerScoped_.setBounds(row.removeFromLeft(26).reduced(1));
      moreScoped_.setBounds(row.removeFromLeft(26).reduced(1));
      row.removeFromLeft(kGap * 2);
      showScope_.setBounds(row.removeFromLeft(wordW(showScope_, 100)).reduced(1));
      setScope_.setBounds(row.removeFromLeft(wordW(setScope_, 90)).reduced(1));
      if (!scoped_.empty()) {
        r.removeFromTop(kGap);
        const bool named = namedScoped();
        const int w = scaled(named ? kNamedPistonW : kPistonW), h = scaled(named ? kNamedRow : kRow);
        const int per = scopedPerRow();
        for (size_t i = 0; i < scoped_.size(); ++i) {
          const int col = static_cast<int>(i) % per;
          const int line = static_cast<int>(i) / per;
          scoped_[i]->setBounds(r.getX() + names + col * (w + kGap), r.getY() + line * (h + kGap), w, h);
        }
        // Each row's label beside the first line of its ten.
        const int linesPerRow = kScopedPerRow / per;
        for (size_t row = 0; row < scopedRowNames_.size(); ++row)
          scopedRowNames_[row]->setBounds(r.getX(), r.getY() + static_cast<int>(row) * linesPerRow * (h + kGap),
                                          names - kGap, h);
        r.removeFromTop(scopedRows() * (h + kGap));
      }
    }
    r.removeFromTop(kSection);
  }

  if (crescendoShown()) {
    row = r.removeFromTop(kRow);
    crescendoLabel_.setBounds(row.removeFromLeft(names));
    crescendoDown_.setBounds(row.removeFromLeft(34).reduced(1));
    crescendoStep_.setBounds(row.removeFromLeft(150));
    crescendoUp_.setBounds(row.removeFromLeft(34).reduced(1));
    row.removeFromLeft(kGap * 2);
    crescendoClear_.setBounds(row.removeFromLeft(juce::jmin(row.getWidth(), wordW(crescendoClear_, 90))).reduced(1));
    crescendoFill_.setBounds(row.removeFromLeft(juce::jmin(row.getWidth(), wordW(crescendoFill_, 110))).reduced(1));
    r.removeFromTop(kSection);
  }

  row = r.removeFromTop(kRow);
  setLabel_.setBounds(row.removeFromLeft(names));
  setBox_.setBounds(row.removeFromLeft(200).reduced(1));
  row.removeFromLeft(kGap);
  setNew_.setBounds(row.removeFromLeft(wordW(setNew_, 90)).reduced(1));
  setDelete_.setBounds(row.removeFromLeft(wordW(setDelete_, 70)).reduced(1));
  r.removeFromTop(kGap);
  note_.setBounds(r.removeFromTop(kNoteH));
}

void CombinationsPanel::paint(juce::Graphics& g) { g.fillAll(tone(kBackground)); }

void CombinationsPanel::headingText(juce::Label& l, const juce::String& text, Fold f) {
  // A triangle pointing right when folded, down when open.
  const juce::String arrow = juce::String::charToString(static_cast<juce::juce_wchar>(folded(f) ? 0x25B8 : 0x25BE));
  const juce::String shown = arrow + " " + text;
  if (l.getText() != shown) l.setText(shown, juce::dontSendNotification);
}

void CombinationsPanel::toggleFold(Fold f) {
  proc_.setCombinationsFolded(proc_.combinationsFolded() ^ f);
  applyView();
  if (onWidthChanged) onWidthChanged();
}

void CombinationsPanel::mouseUp(const juce::MouseEvent& e) {
  if (e.mouseWasDraggedSinceMouseDown()) return;
  if (e.eventComponent == &generalsLabel_) toggleFold(kFoldGenerals);
  else if (e.eventComponent == &divisionalsLabel_) toggleFold(kFoldDivisionals);
  else if (e.eventComponent == &reversiblesLabel_) toggleFold(kFoldReversibles);
  else if (e.eventComponent == &scopedLabel_) toggleFold(kFoldScoped);
}

void CombinationsPanel::timerCallback() {
  // Its window exists from the start and is hidden most of the time.
  // While nobody can see it, four looks a second, each of which only finds
  // out whether that is still so; its own rate from the first look after
  // it is shown. Every look of a timer wakes two threads.
  if (!isShowing()) {
    if (getTimerInterval() < 250) startTimer(250);
    return;
  }
  if (getTimerInterval() >= 250) startTimerHz(10);
  if (proc_.organLoading()) return;  // its pistons are the loader's until the load ends
  refreshState();
}

void CombinationsPanel::refreshState() {
  const auto& pc = proc_.playerCombinations();
  // A count changed elsewhere -- a set switched to, or a file loaded -- means
  // the rows are out of date, not just their colours.
  // Another organ, with or without a crescendo of its own.
  if (crescendoLabel_.isVisible() != crescendoShown()) applyView();
  if (static_cast<int>(generals_.size()) != pc.generalCount() ||
      static_cast<int>(hundred_.size()) != proc_.frameButtons() ||
      static_cast<int>(reversibles_.size()) != pc.reversibleCount() ||
      static_cast<int>(scoped_.size()) != pc.scopedCount() ||
      divisions_.size() != pc.divisions().size() ||
      (!divisions_.empty() &&
       static_cast<int>(divisions_.front().pistons.size()) != pc.divisionalCount())) {
    rebuild();
    return;
  }

  if (proc_.simpleMode() != simple_ || (proc_.simpleMode() || proc_.stepperLevels()) != levels_) applyView();

  const bool capturing = proc_.captureMode();
  setter_.setToggleState(capturing, juce::dontSendNotification);
  setter_.setColour(juce::TextButton::buttonOnColourId, kCapture);
  // Lit as a piston is while on (#1221): the default contrast was too faint.
  pedalCoupler_.setColour(juce::TextButton::buttonOnColourId, kLit);
  pedalCoupler_.setColour(juce::TextButton::textColourOnId, kBackground);
  pedalCoupler_.setToggleState(proc_.pedalCombinationsCoupled(), juce::dontSendNotification);
  divOwnLevel_.setColour(juce::TextButton::buttonOnColourId, kLit);
  divOwnLevel_.setColour(juce::TextButton::textColourOnId, kBackground);
  divOwnLevel_.setToggleState(proc_.ownDivisionalLevels(), juce::dontSendNotification);
  divLevel_.setText(TRANS("Level %1").replace("%1", juce::String(proc_.divisionalLevel())), juce::dontSendNotification);
  divLevelDown_.setEnabled(proc_.divisionalLevel() > 1);
  divLevelUp_.setEnabled(proc_.divisionalLevel() < PlayerCombinations::kMaxLevels);

  for (size_t i = 0; i < generals_.size(); ++i) {
    const int n = static_cast<int>(i) + 1;
    paintPiston(*generals_[i], pc.generalSet(n), pc.litGeneral() == n);
    // A name set elsewhere, or another set chosen: the piston follows.
    labelGeneral(*generals_[i], n);
  }
  for (size_t i = 0; i < reversibles_.size(); ++i) {
    const int n = static_cast<int>(i) + 1;
    paintPiston(*reversibles_[i], pc.reversibleSet(n), proc_.reversibleLit(n));
    labelReversible(*reversibles_[i], n);
  }
  for (size_t i = 0; i < scoped_.size(); ++i) {
    const int n = static_cast<int>(i) + 1;
    paintPiston(*scoped_[i], pc.scopeSet(n), proc_.scopedLit(n));
    labelScoped(*scoped_[i], n);
  }
  for (size_t row = 0; row < scopedRowNames_.size(); ++row) {
    auto& l = *scopedRowNames_[row];
    const juce::String name(juce::CharPointer_UTF8(pc.scopedRowName(static_cast<int>(row)).c_str()));
    if (!l.isBeingEdited() && l.getText() != name) l.setText(name, juce::dontSendNotification);
  }
  showScope_.setToggleState(proc_.showScope(), juce::dontSendNotification);
  showScope_.setColour(juce::TextButton::buttonOnColourId, kLit);
  showScope_.setColour(juce::TextButton::textColourOnId, kBackground);
  setScope_.setToggleState(proc_.scopeArmed(), juce::dontSendNotification);
  setScope_.setColour(juce::TextButton::buttonOnColourId, kCapture);
  for (auto& d : divisions_) {
    const int lit = pc.litDivisional(d.divisionId);
    for (size_t i = 0; i < d.pistons.size(); ++i) {
      const int n = static_cast<int>(i) + 1;
      paintPiston(*d.pistons[i], pc.divisionalSet(d.divisionId, n), lit == n);
      labelDivisional(*d.pistons[i], d.divisionId, n);
    }
  }

  const int last = pc.lastUsedFrame();
  // Numbered from 000, as GrandOrgue's setter numbers them.
  const auto shown = [](int f) {
    return juce::String::formatted("%03d", PlayerCombinations::shownNumber(f));
  };
  // Every frame is there (#1245): the one chosen by its number, and whether it
  // holds a registration; "of" names the last frame that does.
  juce::String frameText;
  if (pc.frame() == 0)
    frameText = last == 0 ? juce::String(TRANS("No frames")) : TRANS("- of %1").replace("%1", shown(last));
  else if (!pc.frameSet(pc.frame()))
    frameText = TRANS("Frame %1, empty").replace("%1", shown(pc.frame()));
  else
    frameText = TRANS("Frame %1 of %2").replace("%1", shown(pc.frame())).replace("%2", shown(std::max(last, pc.frame())));
  frame_.setText(frameText, juce::dontSendNotification);
  // The ten of the level shown: set when the frame holds a registration, lit
  // for the one drawn now.
  const int perLevel = proc_.levelStep();
  const int base = PlayerCombinations::shownNumber(std::max(pc.frame(), 1)) / perLevel * perLevel;
  for (int i = 0; i < perLevel; ++i) {
    const int f = base + i + 1;
    paintPiston(*digits_[static_cast<size_t>(i)], f <= PlayerCombinations::kMaxFrames && pc.frameSet(f),
                pc.frameRecalled() && pc.frame() == f);
  }
  const int hundredBase = PlayerCombinations::shownNumber(std::max(pc.frame(), 1)) / 100 * 100;
  for (size_t i = 0; i < hundred_.size(); ++i) {
    const int f = hundredBase + static_cast<int>(i) + 1;
    paintPiston(*hundred_[i], f <= PlayerCombinations::kMaxFrames && pc.frameSet(f), pc.frameRecalled() && pc.frame() == f);
  }
  stepBack100_.setEnabled(pc.frame() > 1);
  stepForward100_.setEnabled(pc.frame() < PlayerCombinations::kMaxFrames);
  // A divisional leaves the general's place as it is (#1655), unless the
  // divisionals have a level of their own.
  const bool divisionalLast = pc.lastDivisional() > 0 && pc.ownDivisionalLevels() &&
                              (proc_.simpleMode() || proc_.stepperLevels());
  level_.setText(divisionalLast ? TRANS("Level %1, divisional %2")
                                      .replace("%1", juce::String(pc.memoryLevel()))
                                      .replace("%2", juce::String(pc.lastDivisional()))
                 : pc.frameRecalled() ? TRANS("Level %1, general %2")
                                       .replace("%1", juce::String(base / perLevel + 1))
                                       .replace("%2", juce::String(pc.frame() - base -
                                                                    (proc_.levelsFromZero() ? 1 : 0)))
                                 : TRANS("Level %1").replace("%1", juce::String(base / perLevel + 1)),
                 juce::dontSendNotification);
  stepPrev_.setEnabled(pc.frame() > 1);
  stepNext_.setEnabled(pc.frame() < PlayerCombinations::kMaxFrames);
  stepOff_.setEnabled(pc.frame() > 0);
  stepBack10_.setEnabled(levels_ ? pc.frame() > perLevel : pc.frame() > 1);
  stepForward10_.setEnabled(levels_ ? (std::max(pc.frame(), 1) - 1) / perLevel * perLevel + perLevel < PlayerCombinations::kMaxFrames
                                    : pc.frame() < PlayerCombinations::kMaxFrames);

  if (crescendoShown()) {
    const int step = proc_.playerCrescendoStep();
    juce::String text = step == 0 ? TRANS("Closed, %1 set").replace("%1", juce::String(pc.crescendoSetCount()))
                                  : TRANS("Step %1 of %2").replace("%1", juce::String(step))
                                        .replace("%2", juce::String(PlayerCombinations::kCrescendoSteps));
    if (step > 0 && !pc.crescendoSet(step)) text += TRANS(", empty");
    crescendoStep_.setText(text, juce::dontSendNotification);
    crescendoDown_.setEnabled(step > 0);
    crescendoUp_.setEnabled(step < PlayerCombinations::kCrescendoSteps);
    crescendoClear_.setEnabled(step > 0 && pc.crescendoSet(step));
    crescendoFill_.setEnabled(pc.crescendoSetCount() == 0);
  }

  stepLast_.setEnabled(last > 0);
  stepAgain_.setEnabled(pc.frame() >= 1);
  deleteFrame_.setEnabled(pc.frame() >= 1 && last > 0);
  setDelete_.setEnabled(!proc_.combinationSetName().empty());

  const auto& map = proc_.midiMap();
  note_.setText(map.learning()
                    ? TRANS("Now press the control on your console that should do "
                            "this. Right-click the piston again to cancel.")
                : levels_
                    ? TRANS("Press Set, then a general, to store what is drawn. - and + step through the "
                            "generals, the level buttons through the levels. Right-click any piston to map "
                            "it to your console.")
                : proc_.emptyCombinationsClear()
                    ? TRANS("Press Set, then a piston, to store what is drawn. "
                            "A piston never set clears the stops it could set. Right-click any piston "
                            "to map it to your console.")
                    : TRANS("Press Set, then a piston, to store what is drawn. "
                            "A piston never set does nothing. Right-click any piston "
                            "to map it to your console."),
                juce::dontSendNotification);
}

void CombinationsPanel::saveSetAs(const juce::String& name, bool replace) {
  // Another set of that name holds registrations of its own.
  const auto there = proc_.combinationSetCalled(name.toStdString());
  if (!replace && there && *there != proc_.combinationSetName()) {
    juce::AlertWindow::showOkCancelBox(
        juce::MessageBoxIconType::QuestionIcon, TRANS("Save as new set"),
        TRANS("%1 already has registrations. Replace them with the ones in use?").replace("%1", juce::String(*there)),
        TRANS("Replace"), TRANS("Cancel"), this,
        juce::ModalCallbackFunction::create(
            [safe = SafePointer<CombinationsPanel>(this), name, loads = proc_.organLoads()](int result) {
              if (result == 1 && safe != nullptr && safe->proc_.organLoads() == loads) safe->saveSetAs(name, true);
            }));
    return;
  }
  // The player carries on in the new set, rather than having made a backup and
  // kept editing the old one.
  if (!proc_.saveCombinationSetAs(name.toStdString())) return;
  proc_.saveSettings();
  refreshSets();
}

void CombinationsPanel::refreshSets() {
  setNames_ = proc_.combinationSets();
  if (std::find(setNames_.begin(), setNames_.end(), std::string()) == setNames_.end())
    setNames_.insert(setNames_.begin(), std::string());
  setBox_.clear(juce::dontSendNotification);
  int selected = 1;
  for (size_t i = 0; i < setNames_.size(); ++i) {
    const auto& n = setNames_[i];
    setBox_.addItem(n.empty() ? TRANS("(default)") : juce::String(n), static_cast<int>(i) + 1);
    if (n == proc_.combinationSetName()) selected = static_cast<int>(i) + 1;
  }
  setBox_.setSelectedId(selected, juce::dontSendNotification);
}

void askForFrame(MasterpieceProcessor& p) {
  // One at a time, and gone with its answer.
  static juce::Component::SafePointer<juce::AlertWindow> open;
  delete open.getComponent();
  // Every frame is there (#1245): any of them, set or not.
  auto* prompt = new juce::AlertWindow(
      TRANS("Go to a frame"),
      TRANS("A frame number, 000 to %1:")
          .replace("%1", juce::String::formatted("%03d", PlayerCombinations::shownNumber(PlayerCombinations::kMaxFrames))),
      juce::MessageBoxIconType::NoIcon);
  prompt->addTextEditor("frame", "", TRANS("Frame"));
  if (auto* editor = prompt->getTextEditor("frame")) {
    editor->setInputRestrictions(3, "0123456789");
    editor->setKeyboardType(juce::TextInputTarget::numericKeyboard);
  }
  prompt->addButton(TRANS("Go"), 1, juce::KeyPress(juce::KeyPress::returnKey));
  prompt->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
  open = prompt;
  const auto asked = open;
  prompt->enterModalState(true, juce::ModalCallbackFunction::create([&p, asked, alive = p.aliveToken()](int result) {
    // A host can take the plug-in away with the question open.
    const auto there = alive.lock();
    if (result != 1 || asked == nullptr || there == nullptr || !there->load()) return;
    // Typed as shown, from 000.
    const juce::String text = asked->getTextEditorContents("frame").trim();
    if (text.isEmpty()) return;
    const int typed = text.getIntValue() + 1;
    const int to = juce::jmin(typed, PlayerCombinations::kMaxFrames);
    // With Set on, the frame shown is stored into, as its digit does.
    if (to >= 1 && (p.captureMode() || to != p.playerCombinations().frame())) p.stepperGoto(to);
  }), true);
}

void showFrameMenu(MasterpieceProcessor& p, juce::Component& readout) {
  if (settingsHeld(p)) return;
  constexpr auto kind = MidiTargetKind::StepperFrame;
  const auto& map = std::as_const(p).midiMap();
  // A right-click while a learn is armed backs out of it.
  if (map.learning()) {
    p.cancelLearn();
    return;
  }
  juce::PopupMenu menu;
  const auto existing = map.bindingsFor(kind, 0);
  if (existing.empty()) menu.addSectionHeader(TRANS("Not mapped"));
  for (const MidiBinding* b : existing) {
    juce::String line = TRANS("Programs choose the frame");
    if (b->source.channel > 0) line << " " << TRANS("ch %1").replace("%1", juce::String(b->source.channel));
    menu.addSectionHeader(line);
  }
  menu.addSeparator();
  menu.addItem(1, TRANS("Learn frame numbers"));
  menu.addItem(2, TRANS("Clear mapping"), !existing.empty());
  showMenu(menu, juce::PopupMenu::Options().withTargetComponent(&readout), [&p](int choice) {
    if (choice == 1) p.beginLearnAs(kind, 0, MidiTrigger::Momentary);
    if (choice == 2) p.clearObjectMapping(kind, 0);
  });
}

void CombinationsPanel::showMidiMenu(PistonButton& b, MidiTargetKind kind,
                                     Id targetId, bool offerHold) {
  if (settingsHeld(proc_) || combinationsHeld(proc_)) return;
  const auto& map = std::as_const(proc_).midiMap();
  // A right-click while a learn is armed backs out of it.
  if (map.learning()) {
    proc_.cancelLearn();
    return;
  }
  juce::PopupMenu menu;
  const auto existing = map.bindingsFor(kind, targetId);
  const auto sendsAndKeys = MidiEventDialog::sendAndKeyLines(map, kind, targetId);
  const bool mapped = !existing.empty() || !sendsAndKeys.isEmpty();
  if (!mapped) menu.addSectionHeader(TRANS("Not mapped"));
  for (const MidiBinding* binding : existing) menu.addSectionHeader(describe(*binding));
  for (const auto& line : sendsAndKeys) menu.addSectionHeader(line);
  menu.addSeparator();
  if (offerHold) {
    menu.addItem(1, TRANS("Learn: while held"));
    menu.addItem(2, TRANS("Learn: toggle"));
  } else {
    menu.addItem(1, TRANS("Learn"));
  }
  menu.addSeparator();
  // Every message, its channel and device, and a key of the computer
  // keyboard, as the console's switches have (#226).
  menu.addItem(4, TRANS("MIDI window..."));
  menu.addItem(3, TRANS("Clear mapping"), mapped);
  if (kind == MidiTargetKind::PlayerGeneral) {
    menu.addSeparator();
    menu.addItem(5, TRANS("Name..."));
    const int n = static_cast<int>(targetId);
    menu.addItem(6, TRANS("Empty"),
                 proc_.playerCombinations().generalSet(n) || !proc_.playerCombinations().generalName(n).empty());
  } else if (kind == MidiTargetKind::PlayerDivisional) {
    const auto& pc = proc_.playerCombinations();
    const Id div = playerDivisionalDivision(targetId);
    const int n = playerDivisionalPiston(targetId);
    menu.addSeparator();
    menu.addItem(7, TRANS("Name..."));
    menu.addItem(8, TRANS("Empty"), pc.divisionalSet(div, n) || !pc.divisionalName(div, n).empty());
  } else if (kind == MidiTargetKind::PlayerReversible) {
    const auto& pc = proc_.playerCombinations();
    const int n = static_cast<int>(targetId);
    menu.addSeparator();
    menu.addItem(13, TRANS("Name..."));
    menu.addItem(9, TRANS("Empty"), pc.reversibleSet(n) || !pc.reversibleName(n).empty());
  } else if (kind == MidiTargetKind::PlayerScoped) {
    const auto& pc = proc_.playerCombinations();
    const int n = static_cast<int>(targetId);
    menu.addSeparator();
    menu.addItem(14, TRANS("Name..."));
    menu.addItem(12, TRANS("Empty"), pc.scopeSet(n) || !pc.scopedName(n).empty());
  }
  Id digitFrame = 0;  // the level can move while the menu is open
  if (kind == MidiTargetKind::StepperDigit) {
    // This one general of the level shown on its own button, whatever level
    // is shown later (#1408): a console with more buttons than a level.
    const int perLevel = proc_.levelStep();
    const int base = PlayerCombinations::shownNumber(std::max(proc_.playerCombinations().frame(), 1)) / perLevel * perLevel;
    const int frame = base + static_cast<int>(targetId) + 1;
    digitFrame = static_cast<Id>(frame);
    const auto own = map.bindingsFor(MidiTargetKind::StepperFrame, digitFrame);
    menu.addSeparator();
    for (const MidiBinding* binding : own) menu.addSectionHeader(describe(*binding));
    menu.addItem(10, TRANS("Learn level %1").replace("%1", juce::String(base / perLevel + 1)),
                 frame <= PlayerCombinations::kMaxFrames);
    menu.addItem(11, TRANS("Clear level %1").replace("%1", juce::String(base / perLevel + 1)), !own.empty());
  }

  const juce::String name = b.getButtonText();
  showMenu(menu,
      juce::PopupMenu::Options().withTargetComponent(&b),
      [this, kind, targetId, name, digitFrame](int choice) {
        if (choice == 10) {
          proc_.beginLearnAs(MidiTargetKind::StepperFrame, digitFrame, MidiTrigger::Momentary);
          return;
        }
        if (choice == 11) {
          proc_.clearObjectMapping(MidiTargetKind::StepperFrame, digitFrame);
          return;
        }
        switch (choice) {
          case 5:
            nameGeneral(static_cast<int>(targetId));
            break;
          case 6: {
            const int n = static_cast<int>(targetId);
            proc_.clearGeneral(n);
            if (n >= 1 && static_cast<size_t>(n) <= generals_.size()) labelGeneral(*generals_[static_cast<size_t>(n) - 1], n);
            refreshState();
            relayout();
            break;
          }
          case 7:
            nameDivisional(playerDivisionalDivision(targetId), playerDivisionalPiston(targetId));
            break;
          case 8:
            proc_.clearDivisional(playerDivisionalDivision(targetId), playerDivisionalPiston(targetId));
            refreshState();
            relayout();
            break;
          case 9:
            proc_.clearReversible(static_cast<int>(targetId));
            refreshState();
            relayout();
            break;
          case 12:
            proc_.clearScoped(static_cast<int>(targetId));
            refreshState();
            relayout();
            break;
          case 13: {
            const int n = static_cast<int>(targetId);
            askName(TRANS("Name of reversible %1").replace("%1", juce::String(n)),
                    TRANS("A name shown on the button, such as Tirasse I / P. Empty shows its number."),
                    proc_.playerCombinations().reversibleName(n),
                    [this, n](const juce::String& s) { proc_.setReversibleName(n, s); });
            break;
          }
          case 14: {
            const int n = static_cast<int>(targetId);
            askName(TRANS("Name of scoped piston %1").replace("%1", juce::String(n)),
                    TRANS("A name shown on the piston, such as Appel Anches. Empty shows its number."),
                    proc_.playerCombinations().scopedName(n),
                    [this, n](const juce::String& s) { proc_.setScopedName(n, s); });
            break;
          }
          case 4:
            MidiEventDialog::show(proc_, kind, targetId, name);
            break;
          case 1:
            proc_.beginLearnAs(kind, targetId, MidiTrigger::Momentary);
            break;
          case 2:
            proc_.beginLearnAs(kind, targetId, MidiTrigger::Toggle);
            break;
          case 3:
            proc_.clearObjectMapping(kind, targetId);
            break;
          default:
            break;
        }
      });
}

bool CombinationsPanel::crescendoShown() const {
  return !simple_ && combinationsShown() && proc_.playerCrescendoControl() != 0;
}

bool CombinationsPanel::namedGenerals() const {
  const auto& pc = proc_.playerCombinations();
  for (int n = 1; n <= pc.generalCount(); ++n)
    if (!pc.generalName(n).empty()) return true;
  return false;
}

int CombinationsPanel::scaled(int px) const {
  static constexpr int kPercent[] = {100, 140, 180};
  return px * kPercent[std::clamp(proc_.pistonSize(), 0, MasterpieceProcessor::kMaxViewSize)] / 100;
}
int CombinationsPanel::generalW() const { return scaled(namedGenerals() ? kNamedPistonW : kPistonW); }
int CombinationsPanel::generalH() const { return scaled(namedGenerals() ? kNamedRow : kRow); }
int CombinationsPanel::generalsPerRow() const { return namedGenerals() ? kNamedPerRow : kPerRow; }
int CombinationsPanel::generalRows(int count) const {
  const int per = generalsPerRow();
  return (count + per - 1) / per;
}

void CombinationsPanel::labelGeneral(juce::Button& b, int n) const {
  const juce::String own(juce::CharPointer_UTF8(proc_.playerCombinations().generalName(n).c_str()));
  const juce::String text = own.isEmpty() ? juce::String(n) : own;
  if (b.getButtonText() != text) b.setButtonText(text);
  const juce::String tip = own.isEmpty() ? TRANS("General %1").replace("%1", juce::String(n))
                                         : TRANS("General %1: %2").replace("%1", juce::String(n)).replace("%2", own);
  if (b.getTooltip() != tip) b.setTooltip(tip);
}

void CombinationsPanel::nameGeneral(int n) {
  const juce::String now(juce::CharPointer_UTF8(proc_.playerCombinations().generalName(n).c_str()));
  namePrompt_ = std::make_unique<juce::AlertWindow>(
      TRANS("Name of general %1").replace("%1", juce::String(n)),
      TRANS("A name shown on the piston, such as Tutti or Plenum. Empty shows its number."),
      juce::MessageBoxIconType::NoIcon);
  namePrompt_->addTextEditor("name", now, TRANS("Name"));
  namePrompt_->addButton(TRANS("Save"), 1);
  namePrompt_->addButton(TRANS("Cancel"), 0);
  answerName([this, n](const juce::String& name) {
    proc_.setGeneralName(n, name);
    if (static_cast<size_t>(n) <= generals_.size()) labelGeneral(*generals_[static_cast<size_t>(n) - 1], n);
  });
}

bool CombinationsPanel::namedReversibles() const {
  const auto& pc = proc_.playerCombinations();
  for (int n = 1; n <= pc.reversibleCount(); ++n)
    if (!pc.reversibleName(n).empty()) return true;
  return false;
}
int CombinationsPanel::reversiblesPerRow() const { return namedReversibles() ? kNamedPerRow : kReversiblesPerRow; }

bool CombinationsPanel::namedScoped() const {
  const auto& pc = proc_.playerCombinations();
  for (int n = 1; n <= pc.scopedCount(); ++n)
    if (!pc.scopedName(n).empty()) return true;
  return false;
}
int CombinationsPanel::scopedPerRow() const { return namedScoped() ? kNamedPerRow : kScopedPerRow; }

void CombinationsPanel::labelReversible(juce::Button& b, int n) const {
  const juce::String own(juce::CharPointer_UTF8(proc_.playerCombinations().reversibleName(n).c_str()));
  const juce::String text = own.isEmpty() ? juce::String(n) : own;
  if (b.getButtonText() != text) b.setButtonText(text);
  const juce::String tip =
      own.isEmpty() ? TRANS("Reversible %1: with Set, stores the stops drawn; then draws them, and at the next press "
                            "pushes them in").replace("%1", juce::String(n))
                    : TRANS("Reversible %1: %2").replace("%1", juce::String(n)).replace("%2", own);
  if (b.getTooltip() != tip) b.setTooltip(tip);
}

void CombinationsPanel::labelScoped(juce::Button& b, int n) const {
  const juce::String own(juce::CharPointer_UTF8(proc_.playerCombinations().scopedName(n).c_str()));
  const juce::String text = own.isEmpty() ? juce::String(n) : own;
  if (b.getButtonText() != text) b.setButtonText(text);
  const juce::String tip =
      own.isEmpty() ? TRANS("Scoped piston %1: with Set scope, takes the controls drawn as its scope; with Set, "
                            "stores them; then moves them and leaves every other control alone").replace("%1", juce::String(n))
                    : TRANS("Scoped piston %1: %2").replace("%1", juce::String(n)).replace("%2", own);
  if (b.getTooltip() != tip) b.setTooltip(tip);
}

void CombinationsPanel::askName(const juce::String& title, const juce::String& hint, const std::string& now,
                                std::function<void(const juce::String&)> save) {
  namePrompt_ = std::make_unique<juce::AlertWindow>(title, hint, juce::MessageBoxIconType::NoIcon);
  namePrompt_->addTextEditor("name", juce::String(juce::CharPointer_UTF8(now.c_str())), TRANS("Name"));
  namePrompt_->addButton(TRANS("Save"), 1);
  namePrompt_->addButton(TRANS("Cancel"), 0);
  answerName([this, save = std::move(save)](const juce::String& name) {
    save(name);
    refreshState();
  });
}

void CombinationsPanel::answerName(std::function<void(const juce::String&)> save) {
  // A host can take the plug-in's window away with the question open.
  namePrompt_->enterModalState(true, juce::ModalCallbackFunction::create(
                                         [safe = SafePointer<CombinationsPanel>(this), save = std::move(save)](int result) {
                                           if (safe == nullptr) return;
                                           if (result == 1 && safe->namePrompt_ != nullptr) {
                                             save(safe->namePrompt_->getTextEditorContents("name"));
                                             safe->relayout();
                                           }
                                           safe->namePrompt_.reset();
                                         }));
}

void CombinationsPanel::relayout() {
  const int w = std::max(getWidth(), preferredWidth());
  setSize(w, preferredHeight(w));
  resized();
  if (onWidthChanged) onWidthChanged();
}

int CombinationsPanel::divisionalW() const {
  return scaled(proc_.playerCombinations().anyDivisionalNamed() ? kNamedPistonW : kPistonW);
}
int CombinationsPanel::divisionalH() const {
  return scaled(proc_.playerCombinations().anyDivisionalNamed() ? kNamedRow : kRow);
}
int CombinationsPanel::divisionalsPerRow() const {
  const int count = std::max(1, proc_.playerCombinations().divisionalCount());
  return proc_.playerCombinations().anyDivisionalNamed() ? std::min(count, kNamedPerRow) : count;
}
int CombinationsPanel::divisionalRows() const {
  const int per = divisionalsPerRow();
  return (std::max(1, proc_.playerCombinations().divisionalCount()) + per - 1) / per;
}

void CombinationsPanel::labelDivisional(juce::Button& b, Id divisionId, int n) const {
  const juce::String own(juce::CharPointer_UTF8(proc_.playerCombinations().divisionalName(divisionId, n).c_str()));
  const juce::String text = own.isEmpty() ? juce::String(n) : own;
  if (b.getButtonText() != text) b.setButtonText(text);
  const juce::String tip = own.isEmpty() ? TRANS("Divisional %1").replace("%1", juce::String(n))
                                         : TRANS("Divisional %1: %2").replace("%1", juce::String(n)).replace("%2", own);
  if (b.getTooltip() != tip) b.setTooltip(tip);
}

void CombinationsPanel::nameDivisional(Id divisionId, int n) {
  const auto& pc = proc_.playerCombinations();
  const juce::String now(juce::CharPointer_UTF8(pc.divisionalName(divisionId, n).c_str()));
  juce::String division;
  for (const auto& d : pc.divisions())
    if (d.divisionId == divisionId) division = juce::String(juce::CharPointer_UTF8(d.name.c_str()));
  namePrompt_ = std::make_unique<juce::AlertWindow>(
      TRANS("Name of divisional %1 of %2").replace("%1", juce::String(n)).replace("%2", division),
      TRANS("A name shown on the piston, such as Cornet or Plein jeu. Empty shows its number."),
      juce::MessageBoxIconType::NoIcon);
  namePrompt_->addTextEditor("name", now, TRANS("Name"));
  namePrompt_->addButton(TRANS("Save"), 1);
  namePrompt_->addButton(TRANS("Cancel"), 0);
  answerName([this, divisionId, n](const juce::String& name) {
    proc_.setDivisionalName(divisionId, n, name);
    refreshState();
  });
}

// ------------------------------------------------------ CombinationsWindow

CombinationsWindow::CombinationsWindow(MasterpieceProcessor& p)
    : juce::DocumentWindow(TRANS("Combinations"), kBackground,
                           juce::DocumentWindow::closeButton),
      proc_(p),
      panel_(std::make_unique<CombinationsPanel>(p)) {
  setUsingNativeTitleBar(true);
  setResizable(true, false);
  viewport_.setViewedComponent(panel_.get(), false);
  // Sideways too, on a screen narrower than a long row of divisionals.
  viewport_.setScrollBarsShown(true, true);
  viewport_.setScrollBarThickness(CalloutGrip::kScrollBar);
  // The same slim, dark bar as the stop list: JUCE's default blue thumb reads
  // as a control beside an organ console.
  auto& bar = viewport_.getVerticalScrollBar();
  bar.setColour(juce::ScrollBar::thumbColourId, juce::Colour(0xff4c5464));
  bar.setColour(juce::ScrollBar::trackColourId, kBackground);
  bar.setColour(juce::ScrollBar::backgroundColourId, kBackground);
  // Above every other window, for a player who works the pistons with the
  // mouse while another program is in front (#130). Off, it stays above the
  // console only while Masterpiece is in front.
  onTop_.setColour(juce::ToggleButton::textColourId, juce::Colour(0xffb9c2d0));
  onTop_.onClick = [this] {
    proc_.setCombinationsOnTop(onTop_.getToggleState());
    if (isVisible()) showFloating(*this, true, onTopNow());
  };
  content_.addAndMakeVisible(onTop_);
  setOff_.setColour(juce::ToggleButton::textColourId, juce::Colour(0xffb9c2d0));
  setOff_.setTooltip(TRANS("After a piston has stored a combination, Set turns off, so the next "
                           "press recalls it: pistons here, on the console and over MIDI"));
  setOff_.onClick = [this] { proc_.setSetOffAfterStore(setOff_.getToggleState()); };
  content_.addAndMakeVisible(setOff_);
  // On consoles where the bass and melody couplers belong to the hands, the
  // pistons neither store nor recall them.
  leaveBass_.setColour(juce::ToggleButton::textColourId, juce::Colour(0xffb9c2d0));
  leaveBass_.setTooltip(TRANS("The pistons and the sequencer neither store nor recall the bass and melody "
                              "couplers, which stay as the player set them. The cancels still push them in."));
  leaveBass_.onClick = [this] { proc_.setLeaveBassAndMelody(leaveBass_.getToggleState()); };
  content_.addAndMakeVisible(leaveBass_);
  // A lit piston that stays lit through the stops and couplers moved by hand,
  // so the player sees which general is in use (#1117).
  stayLit_.setColour(juce::ToggleButton::textColourId, juce::Colour(0xffb9c2d0));
  stayLit_.setTooltip(TRANS("A piston stays lit until another piston or a cancel is pressed, "
                            "whatever stops and couplers are moved by hand meanwhile."));
  stayLit_.onClick = [this] { proc_.setPistonsStayLit(stayLit_.getToggleState()); };
  content_.addAndMakeVisible(stayLit_);
  emptyClears_.setColour(juce::ToggleButton::textColourId, juce::Colour(0xffb9c2d0));
  emptyClears_.setTooltip(TRANS("A piston never set clears the stops it could set: an empty general the whole "
                                "organ, an empty divisional its division. Off, it leaves the stops drawn."));
  emptyClears_.onClick = [this] { proc_.setEmptyCombinationsClear(emptyClears_.getToggleState()); };
  content_.addAndMakeVisible(emptyClears_);
  show_.addItem(TRANS("Combinations and sequencer"), 1);
  show_.addItem(TRANS("Combinations only"), 2);
  show_.addItem(TRANS("Sequencer only"), 3);
  show_.onChange = [this] {
    proc_.setCombinationsView(show_.getSelectedId() - 1);
    panel_->showView();
  };
  content_.addAndMakeVisible(show_);
  refreshToggles();
  content_.addAndMakeVisible(viewport_);
  content_.layout = [this] {
    auto r = content_.getLocalBounds();
    auto row = r.removeFromTop(26).reduced(8, 2);
    onTop_.setBounds(row.removeFromRight(150));
    setOff_.setBounds(row.removeFromRight(260));
    leaveBass_.setBounds(row);
    auto second = r.removeFromTop(26).reduced(8, 2);
    show_.setBounds(second.removeFromLeft(240));
    second.removeFromLeft(12);
    emptyClears_.setBounds(second.removeFromRight(std::min(second.getWidth() / 2, 290)));
    stayLit_.setBounds(second);
    viewport_.setBounds(r);
  };
  setContentNonOwned(&content_, false);
  const int w = neededWidth();
  setSize(w, std::min(panel_->preferredHeight(w) + 52, 640));
  fitToScreen(*this);
  panel_->onWidthChanged = [this] { widenToFit(); };
  placing_ = false;
  // Off the screen until shown (showFloating). Built hidden, it is still a
  // desktop window: on Linux, setUsingNativeTitleBar and setResizable above
  // recreate it, and recreating brings it to the front, which maps the X11
  // window however hidden the component is -- the window came up by itself
  // at every start. On iOS a hidden window keeps a UIKit window that takes
  // every touch. A window that is not on the desktop is neither.
  removeFromDesktop();
}

void CombinationsWindow::resized() {
  juce::DocumentWindow::resized();
  const int visible = viewport_.getMaximumVisibleWidth();
  if (visible > 0 && !proc_.organLoading()) {
    const int w = std::max(visible, panel_->preferredWidth());
    panel_->setSize(w, panel_->preferredHeight(w));
  }
  remember();
}

int CombinationsWindow::neededWidth() const {
  // The boxes' row: each box its text and its tick, as resized() lays them.
  const juce::Font font(juce::FontOptions(15.0f));
  auto box = [&font](const juce::ToggleButton& b) {
    return juce::GlyphArrangement::getStringWidthInt(font, b.getButtonText()) + 34;
  };
  const int boxes = 16 + box(leaveBass_) + std::max(260, box(setOff_)) + std::max(150, box(onTop_));
  const int second = 16 + 240 + 12 + box(stayLit_) + std::max(290, box(emptyClears_));
  int w = std::max({boxes, second, panel_->preferredWidth() + viewport_.getScrollBarThickness()});
  const auto& displays = juce::Desktop::getInstance().getDisplays();
  const auto* d = displays.getDisplayForRect(getScreenBounds());
  if (d == nullptr) d = displays.getPrimaryDisplay();
  if (d != nullptr) w = std::min(w, d->userArea.getWidth());
  return w;
}

void CombinationsWindow::widenToFit() {
  if (kMobile) return;
  const int w = neededWidth();
  // Sizing is not the player moving it: a load rebuilds the panel before the
  // window is placed, and remembering then saved it closed, so a window left
  // open stayed shut.
  const bool wasPlacing = placing_;
  placing_ = true;
  setResizeLimits(w, 160, 16384, 16384);
  if (getWidth() < w) {
    setSize(w, getHeight());
    keepOnScreen(*this);
  }
  placing_ = wasPlacing;
  if (open_) remember();
}

void CombinationsWindow::moved() {
  juce::DocumentWindow::moved();
  remember();
}

void CombinationsWindow::closeButtonPressed() { showOrHide(false); }

#if JUCE_LINUX
namespace {
// MP_PLAIN_MINIMISE=1 leaves a minimised window as the compositor left it,
// to show the fault on a test machine.
bool plainMinimise() {
  static const bool plain = juce::SystemStats::getEnvironmentVariable("MP_PLAIN_MINIMISE", {}) == "1";
  return plain;
}
}  // namespace

void CombinationsWindow::minimisationStateChanged(bool) { minimiseWatch_.timerCallback(); }

void CombinationsWindow::MinimiseWatch::timerCallback() {
  if (window == nullptr || !window->open_) {
    stopTimer();
    return;
  }
  const bool nowAway = window->isOnDesktop() && window->isMinimised();
  if (nowAway == away || plainMinimise()) return;
  away = nowAway;
  if (away) {
    home = window->getPosition();
    window->placing_ = true;
    window->setTopLeftPosition(kParked, kParked);
  } else {
    comeBack();
  }
}

void CombinationsWindow::MinimiseWatch::comeBack() {
  window->setTopLeftPosition(home);
  window->placing_ = false;
  away = false;
}
#endif

void CombinationsWindow::showOrHide(bool show) {
 #if JUCE_LINUX
  minimiseWatch_.window = this;
  if (minimiseWatch_.away) minimiseWatch_.comeBack();
 #endif
  open_ = show;
  if (show) refreshToggles();
  showFloating(*this, show, onTopNow());
  remember();
 #if JUCE_LINUX
  if (show)
    minimiseWatch_.startTimer(250);
  else
    minimiseWatch_.stopTimer();
 #endif
}

// The three choices are the program's, and the settings file is read at start
// after the console -- and so this window -- has been built (Main.cpp). Read
// here every time the window comes up, the boxes say what is really in force:
// a box that kept its built-in state showed "Set turns off after storing" off
// at every start while the choice was on, and ticking it then turned the
// choice off for good (#591).
void CombinationsWindow::refreshToggles() {
  onTop_.setToggleState(proc_.combinationsOnTop(), juce::dontSendNotification);
  setOff_.setToggleState(proc_.setOffAfterStore(), juce::dontSendNotification);
  leaveBass_.setToggleState(proc_.leaveBassAndMelody(), juce::dontSendNotification);
  stayLit_.setToggleState(proc_.pistonsStayLit(), juce::dontSendNotification);
  emptyClears_.setToggleState(proc_.emptyCombinationsClear(), juce::dontSendNotification);
  show_.setSelectedId(proc_.combinationsView() + 1, juce::dontSendNotification);
  panel_->showView();
}

void CombinationsWindow::place(juce::Rectangle<int> besideThis, bool openFirstTime) {
  const auto& saved = proc_.combinationsWindowPlace();
  placing_ = true;
 #if JUCE_LINUX
  // Placed anew while minimised: the watch parks it again from here.
  minimiseWatch_.away = false;
 #endif
  if (saved.w > 0) {
    juce::Rectangle<int> r(saved.x, saved.y, saved.w, saved.h);
    // Only where a display still is: a window restored onto a monitor that
    // has since been unplugged is a window nobody can reach.
    const auto& displays = juce::Desktop::getInstance().getDisplays();
    if (rememberWindowPlaces() && displays.getDisplayForRect(r) != nullptr &&
        displays.getTotalBounds(true).intersects(r))
      setBounds(r);
    else
      centreWithSize(saved.w, saved.h);
    keepOnScreen(*this);
  } else if (!besideThis.isEmpty()) {
    // Tall enough for this organ's divisions, as far as the screen allows,
    // and along the bottom right of the main window, where it covers the
    // least of a console.
    const int w = getWidth();
    setSize(w, juce::jmin(panel_->preferredHeight(w) + getTitleBarHeight() + 8,
                          besideThis.getHeight() - 40));
    setBounds(besideThis.getRight() - getWidth() - 20,
              besideThis.getBottom() - getHeight() - 20, getWidth(), getHeight());
  }
  // A width kept from before this organ's pistons, or from an older version,
  // grows to show them whole.
  widenToFit();
  open_ = saved.w > 0 ? saved.open : openFirstTime;
  if (open_) refreshToggles();
  // Opened with the organ, while the program is still coming to the front:
  // where "above" cannot change later (Linux), it opens above.
  if (open_ != isVisible()) showFloating(*this, open_, onTopNow() || !kLiveOnTop);
  placing_ = false;
  remember();
}

void CombinationsWindow::remember() {
  if (placing_ || getWidth() <= 0) return;
  MasterpieceProcessor::WindowPlace p;
  const auto b = getBounds();
  p.x = b.getX();
  p.y = b.getY();
  p.w = b.getWidth();
  p.h = b.getHeight();
  p.open = open_;
  const auto& old = proc_.combinationsWindowPlace();
  if (old.x == p.x && old.y == p.y && old.w == p.w && old.h == p.h && old.open == p.open)
    return;
  proc_.setCombinationsWindowPlace(p);
}

} // namespace mp::ui
