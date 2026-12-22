#include "TuningPanel.h"
#include "MidiEventDialog.h"
#include "Mobile.h"
#include "MixerStrip.h"

#include "../mp_core/Temperament.h"
#include "Styles.h"

#include <cmath>

namespace mp::ui {

namespace {

const juce::Colour kBackground{0xff1b1e24};
const juce::Colour kText{0xffe6e9ef};
const juce::Colour kTextDim{0xff7d8594};

void styleHeading(juce::Label& l, const juce::String& text) {
  l.setText(text, juce::dontSendNotification);
  l.setFont(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
  l.setColour(juce::Label::textColourId, juce::Colours::orange);
}

constexpr int kWideWidth = 520, kPanelHeight = 424, kRowHeight = 28;

// The panel's width: a phone held upright is narrower than the wide layout,
// and the call-out draws its border, 20 a side, around the panel.
int widthForScreen() {
  if (!kMobile) return kWideWidth;
  const auto* d = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
  return d == nullptr ? kWideWidth : juce::jlimit(300, kWideWidth, d->userArea.getWidth() - 40);
}

juce::String signedSemitones(int n) {
  return n > 0 ? "+" + juce::String(n) : juce::String(n);
}

} // namespace

juce::String TuningPanel::summary(const MasterpieceProcessor& p) {
  // Short enough for the band's button: the pitch is always A's, so it is
  // written bare, and whole as a player says it (440), with its tenth only
  // when it has one (415.3). The button's tooltip and the window name each
  // part.
  juce::String s(p.temperamentName());
  const double hz = p.masterPitchHz();
  const double whole = std::round(hz);
  s << "  " << (std::abs(hz - whole) < 0.05 ? juce::String(static_cast<int>(whole)) : juce::String(hz, 1));
  if (p.transpose() != 0) s << "  " << signedSemitones(p.transpose());
  return s;
}

TuningPanel::TuningPanel(MasterpieceProcessor& p) : proc_(p) {
  styleHeading(temperamentLabel_, TRANS("Temperament"));
  styleHeading(pitchLabel_, TRANS("Pitch (A)"));
  styleHeading(transposeLabel_, TRANS("Transpose"));
  for (auto* l : {&temperamentLabel_, &pitchLabel_, &transposeLabel_}) addAndMakeVisible(*l);

  addAndMakeVisible(temperament_);
  fillTemperaments();
  temperament_.onChange = [this] {
    const int i = temperament_.getSelectedId() - 1;
    if (i < 0 || i >= static_cast<int>(choices_.size())) return;
    if (choices_[static_cast<size_t>(i)] != proc_.temperamentChoice())
      proc_.setTemperament(choices_[static_cast<size_t>(i)]);
  };
  addAndMakeVisible(midi_);
  midi_.setTooltip(TRANS("Learn console buttons for the temperament and the transposer"));
  midi_.onClick = [this] { showMidiMenu(); };
  addAndMakeVisible(scala_);
  scala_.setTooltip(TRANS("A temperament from a Scala .scl file, a Hauptwerk temperament file, or a "
                          "Hauptwerk package that holds temperaments"));
  scala_.onClick = [this] {
    // Hauptwerk keeps installed temperaments in its own folder: start there
    // the first time, when it exists.
    juce::File start = proc_.dialogFolder("scala");
    if (start == juce::File()) {
      const juce::File hw("C:/Hauptwerk/HauptwerkSampleSetsAndComponents/Temperaments");
      if (hw.isDirectory()) start = hw;
    }
    chooser_ = std::make_unique<juce::FileChooser>(
        TRANS("A temperament"), start,
        openFilter("*.scl;*.Temperament_Hauptwerk_xml;*.xml;*.rar;*_Hauptwerk_rar"));
    chooser_->launchAsync(juce::FileBrowserComponent::openMode |
                              juce::FileBrowserComponent::canSelectFiles,
                          [this](const juce::FileChooser& fc) {
                            const auto f = pickedFile(fc);
                            if (!f.existsAsFile()) return;
                            proc_.rememberDialogFolder("scala", f);
                            loadTemperamentFile(f);
                          });
  };

  addAndMakeVisible(pitch_);
  pitch_.setTooltip(TRANS("Saved for this organ. Notes played from now on take the change; held notes keep "
                          "their pitch."));
  const double native = proc_.nativePitchHz();
  pitch_.setRange(native * 0.75, native * 1.34, 0.1);
  pitch_.setTextValueSuffix(" Hz");
  pitch_.setNumDecimalPlacesToDisplay(1);
  pitch_.setDoubleClickReturnValue(true, native);
  {
    // The organ's own pitch, and the pitches ensembles tune to, where the
    // range reaches them.
    std::vector<double> marks{native};
    for (double hz : {392.0, 415.0, 430.0, 440.0, 466.0})
      if (hz >= native * 0.75 && hz <= native * 1.34 && std::abs(hz - native) > 1.0) marks.push_back(hz);
    styleFader(pitch_, marks, native);
  }
  pitch_.setValue(proc_.masterPitchHz(), juce::dontSendNotification);
  pitch_.onValueChange = [this] {
    const double v = pitch_.getValue();
    // The organ's own pitch is "no change", not a setting that happens to
    // equal it: a later organ with another pitch must not inherit a number.
    proc_.setMasterPitchHz(std::abs(v - proc_.nativePitchHz()) < 0.05 ? 0.0 : v);
  };
  addAndMakeVisible(pitchNote_);
  pitchNote_.setColour(juce::Label::textColourId, kTextDim);
  native_.setButtonText(TRANS("Original (%1)").replace("%1", juce::String(native, 1)));
  native_.onClick = [this] { proc_.setMasterPitchHz(0.0); };
  a415_.onClick = [this] { proc_.setMasterPitchHz(415.0); };
  a440_.onClick = [this] { proc_.setMasterPitchHz(440.0); };
  a442_.onClick = [this] { proc_.setMasterPitchHz(442.0); };
  for (auto* b : {&native_, &a415_, &a440_, &a442_}) addAndMakeVisible(*b);

  down_.onClick = [this] { proc_.setTranspose(proc_.transpose() - 1); };
  up_.onClick = [this] { proc_.setTranspose(proc_.transpose() + 1); };
  zero_.onClick = [this] { proc_.setTranspose(0); };
  for (auto* b : {&down_, &up_, &zero_}) addAndMakeVisible(*b);
  addAndMakeVisible(transposeValue_);
  transposeValue_.setJustificationType(juce::Justification::centred);
  transposeValue_.setColour(juce::Label::textColourId, kText);

  styleHeading(unevennessLabel_, TRANS("Unevenness"));
  addAndMakeVisible(unevennessLabel_);
  for (auto* l : {&detuneLabel_, &swayLabel_, &driftLabel_}) {
    addAndMakeVisible(*l);
    l->setColour(juce::Label::textColourId, kText);
  }
  detuneLabel_.setText(TRANS("Pipe detune"), juce::dontSendNotification);
  swayLabel_.setText(TRANS("Wind sway"), juce::dontSendNotification);
  driftLabel_.setText(TRANS("Pipe drift"), juce::dontSendNotification);
  for (auto* s : {&detune_, &sway_, &drift_}) {
    addAndMakeVisible(*s);
    s->setRange(0.0, MasterpieceProcessor::kMaxUnevennessCents, 0.1);
    s->setDoubleClickReturnValue(true, 0.0);
    styleFader(*s, fader::evenTicks(0.0, MasterpieceProcessor::kMaxUnevennessCents), 0.0);
    s->textFromValueFunction = [](double v) {
      return v <= 0.0 ? TRANS("Off") : TRANS("%1 cents").replace("%1", juce::String(v, 1));
    };
  }
  detune_.setTooltip(TRANS("Each pipe a little out of tune, by up to this much: the same pipe by the "
                           "same amount at every note. Heard from the next note; off, it costs nothing."));
  sway_.setTooltip(TRANS("A slow, small movement in the pitch of each division, as an organ's wind gives "
                         "it. Heard on the notes started while it is on; off, it costs nothing."));
  detune_.onValueChange = [this] { proc_.setPipeDetuneCents(static_cast<float>(detune_.getValue())); };
  drift_.setTooltip(TRANS("Each pipe's pitch wanders slowly while it sounds, by up to this much, every "
                          "pipe on its own. Heard on the notes started while it is on; off, it costs nothing."));
  sway_.onValueChange = [this] { proc_.setWindSwayCents(static_cast<float>(sway_.getValue())); };
  drift_.onValueChange = [this] { proc_.setPipeDriftCents(static_cast<float>(drift_.getValue())); };
  addAndMakeVisible(windLabel_);
  windLabel_.setText(TRANS("Sound realism"), juce::dontSendNotification);
  addAndMakeVisible(wind_);
  wind_.addItem(TRANS("Fastest"), 1);
  wind_.addItem(TRANS("Balanced"), 2);
  wind_.addItem(TRANS("Most realistic"), 3);
  wind_.setTooltip(TRANS("What the wind of a chest moves in its pipes while it sags and rises. Fastest: their "
                         "level. Balanced: also their pitch, a little flat. Most realistic: also their "
                         "harmonics, darker and brighter. Each step plays fewer voices under a full organ."));
  wind_.onChange = [this] { proc_.setWindRealism(wind_.getSelectedId()); };
  addAndMakeVisible(flowLabel_);
  flowLabel_.setColour(juce::Label::textColourId, kText);
  flowLabel_.setText(TRANS("Pipe wind flow"), juce::dontSendNotification);
  addAndMakeVisible(flow_);
  flow_.setRange(0.0, 100.0 * MasterpieceProcessor::kMaxPipeFlow, 5.0);
  flow_.setDoubleClickReturnValue(true, 100.0);
  styleFader(flow_, fader::evenTicks(0.0, 100.0 * MasterpieceProcessor::kMaxPipeFlow), 100.0);
  flow_.textFromValueFunction = [](double v) { return juce::String(juce::roundToInt(v)) + "%"; };
  flow_.valueFromTextFunction = [](const juce::String& t) { return t.retainCharacters("0123456789.").getDoubleValue(); };
  flow_.setTooltip(TRANS("The air every pipe draws from the wind, as a share of the organ's own figures. A set "
                         "loaded with fewer perspectives than it was recorded with draws less air: its "
                         "producer's figure here brings the wind's movement back. Saved for this organ."));
  flow_.onValueChange = [this] { proc_.setPipeFlow(static_cast<float>(flow_.getValue() / 100.0)); };
  addAndMakeVisible(flowReset_);
  flowReset_.setButtonText(TRANS("Reset"));
  flowReset_.setTooltip(TRANS("Back to 100%, the organ's own figures."));
  flowReset_.onClick = [this] { proc_.setPipeFlow(1.0f); };

  addAndMakeVisible(note_);
  note_.setColour(juce::Label::textColourId, kTextDim);
  note_.setJustificationType(juce::Justification::topLeft);

  const int width = widthForScreen();
  setSize(width, width < kWideWidth ? kPanelHeight + kRowHeight : kPanelHeight);
  refresh();
  startTimerHz(4);
}

TuningPanel::~TuningPanel() { stopTimer(); }

void TuningPanel::fillTemperaments() {
  choices_.clear();
  temperament_.clear(juce::dontSendNotification);
  choices_.push_back("");
  temperament_.addItem(TRANS("Original temperament"), 1);
  for (const auto& t : temperamentLibrary()) {
    choices_.push_back(t.name);
    temperament_.addItem(juce::String(t.name), static_cast<int>(choices_.size()));
  }
  const std::string& now = proc_.temperamentChoice();
  if (now.rfind("scala:", 0) == 0 || now.rfind("hauptwerk:", 0) == 0) {
    choices_.push_back(now);
    temperament_.addItem((now[0] == 's' ? TRANS("Scala: %1") : TRANS("Hauptwerk: %1"))
                             .replace("%1", juce::String(proc_.temperamentName())),
                         static_cast<int>(choices_.size()));
  }
  refresh();
}

void TuningPanel::refresh() {
  const std::string& now = proc_.temperamentChoice();
  for (size_t i = 0; i < choices_.size(); ++i)
    if (choices_[i] == now) temperament_.setSelectedId(static_cast<int>(i) + 1, juce::dontSendNotification);
  temperament_.changeItemText(1, now.empty() ? TRANS("The organ's own (%1)").replace("%1", juce::String(proc_.temperamentName()))
                                             : TRANS("Original temperament"));
  if (!pitch_.isMouseButtonDown())
    pitch_.setValue(proc_.masterPitchHz(), juce::dontSendNotification);
  const double cents = 1200.0 * std::log2(proc_.masterPitchHz() / proc_.nativePitchHz());
  pitchNote_.setText(std::abs(cents) < 0.05 ? TRANS("The organ's own pitch")
                                            : TRANS("%1 cents from the organ's own").replace("%1", juce::String(cents, 1)),
                     juce::dontSendNotification);
  transposeValue_.setText(signedSemitones(proc_.transpose()), juce::dontSendNotification);
  if (!detune_.isMouseButtonDown())
    detune_.setValue(proc_.pipeDetuneCents(), juce::dontSendNotification);
  if (!sway_.isMouseButtonDown())
    sway_.setValue(proc_.windSwayCents(), juce::dontSendNotification);
  if (!drift_.isMouseButtonDown())
    drift_.setValue(proc_.pipeDriftCents(), juce::dontSendNotification);
  wind_.setSelectedId(proc_.windRealism(), juce::dontSendNotification);
  if (!flow_.isMouseButtonDown())
    flow_.setValue(100.0 * proc_.pipeFlow(), juce::dontSendNotification);
  flowReset_.setEnabled(proc_.pipeFlow() != 1.0f);
  down_.setEnabled(proc_.transpose() > -12);
  up_.setEnabled(proc_.transpose() < 12);
}

void TuningPanel::chooseTemperament(const std::string& choice, const juce::String& shown) {
  std::string why;
  if (!proc_.setTemperament(choice, &why))
    note_.setText(TRANS("%1 was not loaded: %2").replace("%1", shown).replace("%2", juce::String(why)),
                  juce::dontSendNotification);
  fillTemperaments();
}

void TuningPanel::loadTemperamentFile(const juce::File& f) {
  const std::string path = f.getFullPathName().toStdString();
  const juce::String lower = f.getFileName().toLowerCase();
  if (lower.endsWith(".scl")) {
    chooseTemperament("scala:" + path, f.getFileName());
    return;
  }
  if (!lower.endsWith(".rar") && !lower.endsWith("_hauptwerk_rar")) {
    chooseTemperament("hauptwerk:" + path, f.getFileName());
    return;
  }
  // A package: the one temperament it holds, or the player's pick of several.
  std::string why;
  const auto found = MasterpieceProcessor::hauptwerkTemperamentsIn(path, why);
  if (found.empty()) {
    note_.setText(TRANS("%1 was not loaded: %2").replace("%1", f.getFileName()).replace("%2", juce::String(why)),
                  juce::dontSendNotification);
    return;
  }
  if (found.size() == 1) {
    chooseTemperament("hauptwerk:" + path + "|" + found.front(), f.getFileName());
    return;
  }
  juce::PopupMenu menu;
  for (size_t i = 0; i < found.size(); ++i) {
    juce::String name = juce::String::fromUTF8(found[i].c_str()).fromLastOccurrenceOf("/", false, false);
    name = name.upToLastOccurrenceOf(".Temperament_Hauptwerk_xml", false, true);
    menu.addItem(static_cast<int>(i) + 1, name);
  }
  juce::Component::SafePointer<TuningPanel> self(this);
  showMenu(menu, juce::PopupMenu::Options().withTargetComponent(&scala_),
           [self, path, found, shown = f.getFileName()](int chosen) {
             if (self == nullptr || chosen <= 0) return;
             self->chooseTemperament("hauptwerk:" + path + "|" + found[static_cast<size_t>(chosen - 1)], shown);
           });
}

void TuningPanel::timerCallback() {
  // Nothing to keep up to date while nobody can see it.
  if (!isShowing()) return;
  // A MIDI piston may have moved any of these while the panel is open.
  const std::string& choice = proc_.temperamentChoice();
  if ((choice.rfind("scala:", 0) == 0 || choice.rfind("hauptwerk:", 0) == 0) &&
      temperament_.getNumItems() == static_cast<int>(temperamentLibrary().size()) + 1)
    fillTemperaments();
  refresh();
}

void TuningPanel::paint(juce::Graphics& g) { g.fillAll(tone(kBackground)); }

// The temperament chosen above, the two that step through the list, and the
// transposer: each with what it is mapped to, Learn, Clear and the MIDI window.
void TuningPanel::showMidiMenu() {
  auto& map = proc_.midiMap();
  if (map.learning()) {
    proc_.cancelLearn();
    return;
  }
  struct Target {
    MidiTargetKind kind;
    Id id;
    juce::String name;
  };
  std::vector<Target> targets{
      {MidiTargetKind::Temperament, temperamentTarget(proc_.temperamentChoice()),
       TRANS("Temperament") + ": " + temperament_.getText()},
      {MidiTargetKind::TemperamentPrev, 0, TRANS("Temperament -")},
      {MidiTargetKind::TemperamentNext, 0, TRANS("Temperament +")},
      {MidiTargetKind::TransposeDown, 0, TRANS("Transpose -")},
      {MidiTargetKind::TransposeUp, 0, TRANS("Transpose +")}};
  juce::PopupMenu menu;
  int item = 1;
  for (const auto& target : targets) {
    juce::PopupMenu sub;
    const auto existing = map.bindingsFor(target.kind, target.id);
    if (existing.empty()) sub.addSectionHeader(TRANS("Not mapped"));
    for (const MidiBinding* b : existing) sub.addSectionHeader(MidiEventDialog::describeBinding(*b));
    sub.addItem(item, TRANS("Learn"));
    sub.addItem(item + 1, TRANS("Clear"), !existing.empty());
    sub.addItem(item + 2, TRANS("MIDI window..."));
    menu.addSubMenu(target.name, sub);
    item += 3;
  }
  juce::Component::SafePointer<TuningPanel> self(this);
  showMenu(menu, juce::PopupMenu::Options().withTargetComponent(&midi_), [self, targets](int chosen) {
    if (self == nullptr || chosen <= 0) return;
    const Target& target = targets[static_cast<size_t>((chosen - 1) / 3)];
    switch ((chosen - 1) % 3) {
      case 0: self->proc_.beginLearn(target.kind, target.id, false); break;
      case 1: self->proc_.setObjectBindings(target.kind, target.id, {}); break;
      default: MidiEventDialog::show(self->proc_, target.kind, target.id, target.name); break;
    }
  });
}

void TuningPanel::resized() {
  auto r = getLocalBounds().reduced(12);
  constexpr int kLabel = 110, kRow = kRowHeight, kGap = 8;
  // Narrow: the temperament's buttons take a row of their own, and the pitch
  // buttons start at the left edge.
  const bool narrow = getWidth() < kWideWidth;

  auto row = r.removeFromTop(kRow);
  temperamentLabel_.setBounds(row.removeFromLeft(kLabel));
  if (narrow) {
    temperament_.setBounds(row.reduced(0, 2));
    row = r.removeFromTop(kRow);
  }
  midi_.setBounds(row.removeFromRight(54).reduced(0, 2));
  row.removeFromRight(6);
  scala_.setBounds(row.removeFromRight(100).reduced(0, 2));
  row.removeFromRight(6);
  if (!narrow) temperament_.setBounds(row.reduced(0, 2));
  r.removeFromTop(kGap);

  row = r.removeFromTop(kRow);
  pitchLabel_.setBounds(row.removeFromLeft(kLabel));
  pitch_.setBounds(row);
  row = r.removeFromTop(kRow);
  if (!narrow) row.removeFromLeft(kLabel);
  native_.setBounds(row.removeFromLeft(140).reduced(0, 2));
  row.removeFromLeft(4);
  for (auto* b : {&a415_, &a440_, &a442_}) {
    b->setBounds(row.removeFromLeft(48).reduced(0, 2));
    row.removeFromLeft(4);
  }
  row = r.removeFromTop(22);
  row.removeFromLeft(kLabel);
  pitchNote_.setBounds(row);
  r.removeFromTop(kGap);

  row = r.removeFromTop(kRow);
  transposeLabel_.setBounds(row.removeFromLeft(kLabel));
  down_.setBounds(row.removeFromLeft(32).reduced(0, 2));
  transposeValue_.setBounds(row.removeFromLeft(48));
  up_.setBounds(row.removeFromLeft(32).reduced(0, 2));
  row.removeFromLeft(8);
  zero_.setBounds(row.removeFromLeft(32).reduced(0, 2));
  r.removeFromTop(kGap);

  unevennessLabel_.setBounds(r.removeFromTop(kRow));
  for (auto [label, slider] : {std::pair{&detuneLabel_, &detune_}, std::pair{&swayLabel_, &sway_},
                                    std::pair{&driftLabel_, &drift_}}) {
    row = r.removeFromTop(kRow);
    label->setBounds(row.removeFromLeft(kLabel));
    slider->setBounds(row.reduced(0, 2));
  }
  row = r.removeFromTop(kRow);
  windLabel_.setBounds(row.removeFromLeft(kLabel));
  wind_.setBounds(row.reduced(0, 2));
  row = r.removeFromTop(kRow);
  flowLabel_.setBounds(row.removeFromLeft(kLabel));
  flowReset_.setBounds(row.removeFromRight(64).reduced(0, 2));
  row.removeFromRight(8);
  flow_.setBounds(row.reduced(0, 2));
  r.removeFromTop(kGap);

  note_.setBounds(r);
}

} // namespace mp::ui
