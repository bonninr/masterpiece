#include "TuningPanel.h"
#include "LockUi.h"
#include "FineCents.h"
#include "MidiEventDialog.h"
#include "Mobile.h"
#include "MixerStrip.h"

#include "../mp_core/Temperament.h"
#include "Styles.h"
#include "TextRoom.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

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

constexpr int kWideWidth = 580, kPanelHeight = 452, kRowHeight = 28;

// The panel's width: a phone held upright is narrower than the wide layout,
// and the call-out draws its border, 20 a side, around the panel.
int widthForScreen() {
  if (!kMobile) return kWideWidth;
  const auto* d = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
  return d == nullptr ? kWideWidth : juce::jlimit(300, kWideWidth, d->userArea.getWidth() - 40);
}

// The pitches organs were built to, a semitone apart, as A in Hz.
constexpr double kFrench = 391.995, kChamber = 415.305, kModern = 440.0, kConcert = 442.0, kChoir = 466.164;
// The C below, in equal temperament: a major sixth.
double cOf(double a) { return a * std::pow(2.0, -9.0 / 12.0); }

constexpr const char* kNoteNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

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
  styleHeading(pitchLabel_, TRANS("Pitch"));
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

  addAndMakeVisible(edit_);
  edit_.setTooltip(TRANS("Type the twelve notes of a temperament, in cents from equal temperament"));
  edit_.onClick = [this] { showCents(true); };
  addChildComponent(nameLabel_);
  nameLabel_.setText(TRANS("Name"), juce::dontSendNotification);
  nameLabel_.setColour(juce::Label::textColourId, kText);
  addChildComponent(name_);
  name_.setTitle(TRANS("Name"));
  name_.setInputRestrictions(40);
  for (size_t i = 0; i < cents_.size(); ++i) {
    addChildComponent(centsNames_[i]);
    centsNames_[i].setText(kNoteNames[i], juce::dontSendNotification);
    centsNames_[i].setJustificationType(juce::Justification::centred);
    centsNames_[i].setColour(juce::Label::textColourId, kText);
    addChildComponent(cents_[i]);
    cents_[i].setTitle(kNoteNames[i]);
    cents_[i].setInputRestrictions(8, "+-0123456789.,");
    cents_[i].setSelectAllWhenFocused(true);
    cents_[i].onReturnKey = [this] { saveCents(); };
  }
  addChildComponent(centsHint_);
  centsHint_.setColour(juce::Label::textColourId, kTextDim);
  centsHint_.setText(TRANS("Cents from equal temperament"), juce::dontSendNotification);
  addChildComponent(save_);
  addChildComponent(delete_);
  addChildComponent(cancel_);
  save_.onClick = [this] { saveCents(); };
  cancel_.onClick = [this] { showCents(false); };
  delete_.onClick = [this] {
    const std::string gone = proc_.temperamentChoice();
    proc_.deleteTemperament(gone);
    showCents(false);
    chooseTemperament("", {});
  };

  addAndMakeVisible(fixedNote_);
  fixedNote_.addItem("C", 1);
  fixedNote_.addItem("A", 2);
  fixedNote_.setTitle(TRANS("Fixed note"));
  fixedNote_.setTooltip(TRANS("The note that keeps its pitch in every temperament. C is the historical starting "
                              "note; A suits an ensemble that tunes to A."));
  fixedNote_.onChange = [this] {
    proc_.setPitchFromA(fixedNote_.getSelectedId() == 2);
    refresh();
  };
  addAndMakeVisible(pitch_);
  pitch_.setTitle(TRANS("Pitch"));
  pitch_.setTooltip(TRANS("Fine around the pitch chosen below: 25 cents either way take most of the travel. Any "
                          "pitch can be typed in the box. Saved for this organ; heard from the next note."));
  setFineCents(pitch_, 100.0);
  pitch_.setDoubleClickReturnValue(true, 0.0);
  styleFader(pitch_, {-100.0, -25.0, -10.0, 0.0, 10.0, 25.0, 100.0}, 0.0);
  pitch_.onValueChange = [this] { setPitch(pitchCentre_ * std::pow(2.0, pitch_.getValue() / 1200.0)); };
  addAndMakeVisible(pitchHz_);
  pitchHz_.setEditable(true);
  pitchHz_.setTitle(TRANS("Pitch"));
  pitchHz_.setJustificationType(juce::Justification::centred);
  pitchHz_.setColour(juce::Label::textColourId, kText);
  pitchHz_.setColour(juce::Label::outlineColourId, kTextDim);
  pitchHz_.onTextChange = [this] { typePitch(pitchHz_.getText()); };
  addAndMakeVisible(pitchNote_);
  pitchNote_.setColour(juce::Label::textColourId, kTextDim);
  const double native = proc_.nativePitchHz();
  native_.setButtonText(TRANS("Original (%1)").replace("%1", juce::String(native, 1)));
  const std::pair<juce::TextButton*, double> levels[] = {{&native_, native},    {&a392_, kFrench},  {&a415_, kChamber},
                                                         {&a440_, kModern},     {&a442_, kConcert}, {&a466_, kChoir}};
  const juce::String names[] = {TRANS("The organ's own pitch"), TRANS("French opera pitch"),
                                TRANS("German chamber pitch"),  TRANS("Modern pitch"),
                                TRANS("Modern orchestra pitch"), TRANS("German choir pitch")};
  for (size_t i = 0; i < 6; ++i) {
    auto [button, hz] = levels[i];
    addAndMakeVisible(*button);
    button->setTooltip(names[i] + ": C " + juce::String(cOf(hz), 1) + ", A " + juce::String(hz, 1));
    button->onClick = [this, hz = hz] {
      pitchCentre_ = hz;
      setPitch(hz);
    };
  }
  centrePitchOn(proc_.masterPitchHz());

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
                         "harmonics, darker and brighter, with fewer voices on a small computer."));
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
  addAndMakeVisible(darkLabel_);
  darkLabel_.setColour(juce::Label::textColourId, kText);
  darkLabel_.setText(TRANS("Wind darkening"), juce::dontSendNotification);
  addAndMakeVisible(dark_);
  dark_.setRange(0.0, 100.0 * MasterpieceProcessor::kMaxWindDarkening, 5.0);
  dark_.setDoubleClickReturnValue(true, 100.0);
  styleFader(dark_, fader::evenTicks(0.0, 100.0 * MasterpieceProcessor::kMaxWindDarkening), 100.0);
  dark_.textFromValueFunction = flow_.textFromValueFunction;
  dark_.valueFromTextFunction = flow_.valueFromTextFunction;
  dark_.setTooltip(TRANS("How much darker the pipes sound while their wind sags, as a share of the organ's own "
                         "figures. A larger share softens the high stops at full organ. Works with Sound "
                         "realism at Most realistic. Saved for this organ."));
  dark_.onValueChange = [this] { proc_.setWindDarkening(static_cast<float>(dark_.getValue() / 100.0)); };
  addAndMakeVisible(darkReset_);
  darkReset_.setButtonText(TRANS("Reset"));
  darkReset_.setTooltip(TRANS("Back to 100%, the organ's own figures."));
  darkReset_.onClick = [this] { proc_.setWindDarkening(1.0f); };

  addAndMakeVisible(note_);
  note_.setColour(juce::Label::textColourId, kTextDim);
  note_.setJustificationType(juce::Justification::topLeft);

  const int width = widthForScreen();
  setSize(width, buttonsBelow(width) ? kPanelHeight + kRowHeight : kPanelHeight);
  refresh();
  startTimerHz(4);
}

TuningPanel::~TuningPanel() { stopTimer(); }

void TuningPanel::fillTemperaments() {
  choices_.clear();
  temperament_.clear(juce::dontSendNotification);
  choices_.push_back("");
  temperament_.addItem(TRANS("Original temperament"), 1);
  const auto add = [this](const std::string& choice, const juce::String& shown) {
    choices_.push_back(choice);
    temperament_.addItem(shown, static_cast<int>(choices_.size()));
  };
  // The library by kind; its own order is the one buttons step through.
  const auto kindOf = [](const std::string& name) {
    if (name.find("Meantone") != std::string::npos || name.find("Silbermann") != std::string::npos) return 1;
    for (const char* modified : {"Schlick", "Continuo", "Rameau", "D'Alembert", "Rousseau", "Cavallo", "Young I"})
      if (name.find(modified) != std::string::npos && name != "Young II") return 2;
    return name == "Equal" || name == "Pythagorean" ? 0 : 3;
  };
  for (const int kind : {0, 1, 2, 3}) {
    if (kind == 1) temperament_.addSectionHeading(TRANS("Meantone"));
    if (kind == 2) temperament_.addSectionHeading(TRANS("Modified meantone"));
    if (kind == 3) temperament_.addSectionHeading(TRANS("Circulating"));
    for (const auto& t : temperamentLibrary())
      if (kindOf(t.name) == kind) add(t.name, juce::String(t.name));
  }
  // The player's own, and the one in force when only this organ's settings
  // hold it: an organ brought from another computer.
  auto own = proc_.savedTemperaments();
  if (const auto& c = proc_.temperamentChoice(); c.rfind("cents:", 0) == 0 && std::find(own.begin(), own.end(), c) == own.end())
    own.push_back(c);
  if (!own.empty()) temperament_.addSectionHeading(TRANS("Saved"));
  for (const auto& c : own) add(c, juce::String::fromUTF8(c.substr(6, c.find('|') - 6).c_str()));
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
  // A console button or the remote may have moved the pitch.
  const double hz = proc_.masterPitchHz();
  if (!pitch_.isMouseButtonDown()) {
    if (std::abs(1200.0 * std::log2(hz / pitchCentre_)) > 100.0) centrePitchOn(hz);
    pitch_.setValue(1200.0 * std::log2(hz / pitchCentre_), juce::dontSendNotification);
  }
  const bool fromA = proc_.pitchFromA();
  fixedNote_.setSelectedId(fromA ? 2 : 1, juce::dontSendNotification);
  if (!pitchHz_.isBeingEdited())
    pitchHz_.setText(juce::String(fromA ? hz : cOf(hz), 1) + " Hz", juce::dontSendNotification);
  // Both notes as they sound: the one not fixed moves with the temperament.
  const auto sounding = proc_.soundingTemperament().centsOffset12;
  const double cMoved = sounding.size() == 12 ? sounding[0] : 0.0, aMoved = sounding.size() == 12 ? sounding[9] : 0.0;
  const double cents = 1200.0 * std::log2(hz / proc_.nativePitchHz());
  pitchNote_.setText("C " + juce::String(cOf(hz) * std::pow(2.0, cMoved / 1200.0), 1) + "   A " +
                         juce::String(hz * std::pow(2.0, aMoved / 1200.0), 1) + "   " +
                         (std::abs(cents) < 0.05
                              ? TRANS("The organ's own pitch")
                              : TRANS("%1 cents from the organ's own").replace("%1", juce::String(cents, 1))),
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
  if (!dark_.isMouseButtonDown())
    dark_.setValue(100.0 * proc_.windDarkening(), juce::dontSendNotification);
  const bool harmonics = proc_.windRealism() >= 3;
  for (juce::Component* c : std::initializer_list<juce::Component*>{&darkLabel_, &dark_}) c->setEnabled(harmonics);
  darkReset_.setEnabled(harmonics && proc_.windDarkening() != 1.0f);
  down_.setEnabled(proc_.transpose() > -12);
  up_.setEnabled(proc_.transpose() < 12);
}

void TuningPanel::centrePitchOn(double hz) {
  pitchCentre_ = hz;
  double nearest = 100.0;
  for (const double level : {proc_.nativePitchHz(), kFrench, kChamber, kModern, kChoir})
    if (const double away = std::abs(1200.0 * std::log2(hz / level)); away < nearest) {
      nearest = away;
      pitchCentre_ = level;
    }
}

void TuningPanel::setPitch(double hz) {
  // The organ's own pitch is "no change", not a setting that happens to
  // equal it: a later organ with another pitch must not inherit a number.
  proc_.setMasterPitchHz(std::abs(hz - proc_.nativePitchHz()) < 0.01 ? 0.0 : hz);
  refresh();
}

void TuningPanel::typePitch(const juce::String& text) {
  const double typed = text.replaceCharacter(',', '.').retainCharacters("0123456789.").getDoubleValue();
  const double native = proc_.nativePitchHz();
  // The fixed note's pitch; an A typed while C is fixed, or a C while A is,
  // is taken for what it is: the two are far apart.
  double a = proc_.pitchFromA() ? typed : typed / cOf(1.0);
  if (a > native * 1.34) a = typed;
  if (a < native * 0.75) a = typed / cOf(1.0);
  if (typed > 0.0 && a >= native * 0.75 && a <= native * 1.34) {
    centrePitchOn(a);
    setPitch(a);
  }
  refresh();
}

void TuningPanel::showCents(bool on) {
  editing_ = on;
  if (on) {
    std::string name;
    std::array<double, 12> cents{};
    const std::string& now = proc_.temperamentChoice();
    const bool own = now.rfind("cents:", 0) == 0 && parseCents(now.substr(6), name, cents);
    if (!own) {
      name = TRANS("My temperament").toStdString();
      // From C, as the lists are printed, whichever note is fixed.
      if (const auto t = proc_.soundingTemperament(); t.centsOffset12.size() == 12)
        for (size_t i = 0; i < 12; ++i) cents[i] = t.centsOffset12[i] - t.centsOffset12[0];
    }
    name_.setText(juce::String::fromUTF8(name.c_str()), false);
    for (size_t i = 0; i < 12; ++i) cents_[i].setText(juce::String(cents[i], 2), false);
    const auto& saved = proc_.savedTemperaments();
    delete_.setEnabled(own && std::find(saved.begin(), saved.end(), now) != saved.end());
  }
  showRows();
}

void TuningPanel::showRows() {
  for (juce::Component* c : std::initializer_list<juce::Component*>{&nameLabel_, &name_, &centsHint_, &save_, &delete_, &cancel_})
    c->setVisible(editing_);
  for (size_t i = 0; i < 12; ++i) {
    centsNames_[i].setVisible(editing_);
    cents_[i].setVisible(editing_);
  }
  for (juce::Component* c : std::initializer_list<juce::Component*>{
           &unevennessLabel_, &detuneLabel_, &detune_, &swayLabel_, &sway_, &driftLabel_, &drift_, &windLabel_, &wind_,
           &flowLabel_, &flow_, &flowReset_, &darkLabel_, &dark_, &darkReset_})
    c->setVisible(!editing_);
  resized();
}

void TuningPanel::saveCents() {
  const auto name = name_.getText().trim();
  std::array<double, 12> cents{};
  for (size_t i = 0; i < 12; ++i) {
    const auto text = cents_[i].getText().trim().replaceCharacter(',', '.');
    cents[i] = text.getDoubleValue();
    if (text.isEmpty() || std::abs(cents[i]) > 100.0) {
      cents_[i].grabKeyboardFocus();
      note_.setText(TRANS("%1 needs a value from -100 to 100").replace("%1", kNoteNames[i]), juce::dontSendNotification);
      return;
    }
  }
  if (name.isEmpty()) {
    name_.grabKeyboardFocus();
    return;
  }
  const std::string choice = "cents:" + formatCents(name.toStdString(), cents);
  note_.setText({}, juce::dontSendNotification);
  proc_.saveTemperament(choice);
  showCents(false);
  chooseTemperament(choice, name);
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
  if (std::find(choices_.begin(), choices_.end(), choice) == choices_.end()) fillTemperaments();
  refresh();
}

void TuningPanel::paint(juce::Graphics& g) { g.fillAll(tone(kBackground)); }

// The temperament chosen above, the two that step through the list, and the
// transposer: each with what it is mapped to, Learn, Clear and the MIDI window.
void TuningPanel::showMidiMenu() {
  if (settingsHeld(proc_)) return;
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
      {MidiTargetKind::Temperament, temperamentTarget(MasterpieceProcessor::temperamentKey(proc_.temperamentChoice())),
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

// The column of the names, as wide as the longest.
int TuningPanel::nameWidth(int width) const {
  return columnFor({&temperamentLabel_, &pitchLabel_, &transposeLabel_, &detuneLabel_, &swayLabel_, &driftLabel_,
                    &windLabel_, &darkLabel_, &flowLabel_},
                   110, width < kWideWidth ? 130 : 200);
}

// The temperament's buttons on a row of their own: in a narrow window, and
// where long words would leave its list too little.
bool TuningPanel::buttonsBelow(int width) const {
  const int buttons = roomFor(edit_, 64, kRowHeight - 4) + roomFor(scala_, 100, kRowHeight - 4) + 54 + 3 * 6;
  return width < kWideWidth || width - 24 - nameWidth(width) - buttons < 170;
}

void TuningPanel::resized() {
  auto r = getLocalBounds().reduced(12);
  constexpr int kRow = kRowHeight, kGap = 8;
  // Narrow: the pitch buttons start at the left edge.
  const bool narrow = getWidth() < kWideWidth, below = buttonsBelow(getWidth());
  const int label = nameWidth(getWidth());

  auto row = r.removeFromTop(kRow);
  temperamentLabel_.setBounds(row.removeFromLeft(label));
  if (below) {
    temperament_.setBounds(row.reduced(0, 2));
    row = r.removeFromTop(kRow);
  }
  midi_.setBounds(row.removeFromRight(54).reduced(0, 2));
  row.removeFromRight(6);
  scala_.setBounds(row.removeFromRight(roomFor(scala_, 100, kRow - 4)).reduced(0, 2));
  row.removeFromRight(6);
  edit_.setBounds(row.removeFromRight(roomFor(edit_, 64, kRow - 4)).reduced(0, 2));
  row.removeFromRight(6);
  if (!below) temperament_.setBounds(row.reduced(0, 2));
  r.removeFromTop(kGap);

  row = r.removeFromTop(kRow);
  pitchLabel_.setBounds(row.removeFromLeft(label));
  fixedNote_.setBounds(row.removeFromLeft(56).reduced(0, 2));
  row.removeFromLeft(6);
  pitchHz_.setBounds(row.removeFromRight(80).reduced(0, 2));
  row.removeFromRight(6);
  pitch_.setBounds(row);
  row = r.removeFromTop(kRow);
  if (!narrow) row.removeFromLeft(label);
  const int each = narrow ? juce::jmin(48, (row.getWidth() - 20) / 7) : row.getWidth() >= 140 + 4 + 5 * (52 + 4) ? 52 : 46;
  const int left = row.getWidth() - 5 * (each + 4) - 4;
  native_.setBounds(row.removeFromLeft(narrow ? left : juce::jmin(140, left)).reduced(0, 2));
  row.removeFromLeft(4);
  for (auto* b : {&a392_, &a415_, &a440_, &a442_, &a466_}) {
    b->setBounds(row.removeFromLeft(each).reduced(0, 2));
    row.removeFromLeft(4);
  }
  row = r.removeFromTop(22);
  row.removeFromLeft(label);
  pitchNote_.setBounds(row);
  r.removeFromTop(kGap);

  row = r.removeFromTop(kRow);
  transposeLabel_.setBounds(row.removeFromLeft(label));
  down_.setBounds(row.removeFromLeft(32).reduced(0, 2));
  transposeValue_.setBounds(row.removeFromLeft(48));
  up_.setBounds(row.removeFromLeft(32).reduced(0, 2));
  row.removeFromLeft(8);
  zero_.setBounds(row.removeFromLeft(32).reduced(0, 2));
  r.removeFromTop(kGap);

  if (editing_) {
    row = r.removeFromTop(kRow);
    nameLabel_.setBounds(row.removeFromLeft(label));
    name_.setBounds(row.reduced(0, 2));
    centsHint_.setBounds(r.removeFromTop(22));
    for (size_t line = 0; line < 2; ++line) {
      auto names = r.removeFromTop(18);
      auto values = r.removeFromTop(kRow);
      const int w = names.getWidth() / 6;
      for (size_t i = line * 6; i < line * 6 + 6; ++i) {
        centsNames_[i].setBounds(names.removeFromLeft(w));
        cents_[i].setBounds(values.removeFromLeft(w).reduced(2));
      }
    }
    r.removeFromTop(4);
    row = r.removeFromTop(kRow);
    save_.setBounds(row.removeFromLeft(roomFor(save_, 90, kRow - 4)).reduced(0, 2));
    row.removeFromLeft(6);
    cancel_.setBounds(row.removeFromLeft(roomFor(cancel_, 90, kRow - 4)).reduced(0, 2));
    delete_.setBounds(row.removeFromRight(roomFor(delete_, 90, kRow - 4)).reduced(0, 2));
    note_.setBounds(r);
    return;
  }
  unevennessLabel_.setBounds(r.removeFromTop(kRow));
  for (auto [name, slider] : {std::pair{&detuneLabel_, &detune_}, std::pair{&swayLabel_, &sway_},
                              std::pair{&driftLabel_, &drift_}}) {
    row = r.removeFromTop(kRow);
    name->setBounds(row.removeFromLeft(label));
    slider->setBounds(row.reduced(0, 2));
  }
  row = r.removeFromTop(kRow);
  windLabel_.setBounds(row.removeFromLeft(label));
  wind_.setBounds(row.reduced(0, 2));
  const auto withReset = [&](juce::Label& name, juce::Slider& slider, juce::TextButton& reset) {
    row = r.removeFromTop(kRow);
    name.setBounds(row.removeFromLeft(label));
    reset.setBounds(row.removeFromRight(roomFor(reset, 64, kRow - 4)).reduced(0, 2));
    row.removeFromRight(8);
    slider.setBounds(row.reduced(0, 2));
  };
  withReset(darkLabel_, dark_, darkReset_);
  withReset(flowLabel_, flow_, flowReset_);
  r.removeFromTop(kGap);

  note_.setBounds(r);
}

} // namespace mp::ui
