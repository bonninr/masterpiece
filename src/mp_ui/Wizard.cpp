#include "Wizard.h"
#include "Styles.h"

#include "ManualDialog.h"
#include "Mobile.h"
#include "TextRoom.h"

#include "../mp_audio/DataFolder.h"
#include "../mp_core/TestSound.h"

namespace mp::ui {
namespace {
constexpr int kSteps = 6;
constexpr int kStyleStep = 1, kAudioStep = 2, kMidiStep = 3, kSoundStep = 4, kOrganStep = 5;
constexpr int kRow = 28;

// The room's share of the sound when the Test Sound organ first loads.
constexpr float kTestSoundReverbMix = 0.5f;

class TestSoundThread : public juce::ThreadWithProgressWindow {
public:
  TestSoundThread(MasterpieceProcessor& proc, juce::File folder, std::function<void(const juce::File&)> done)
      : juce::ThreadWithProgressWindow(TRANS("Creating the Test Sound organ"), true, true),
        proc_(proc), folder_(std::move(folder)), done_(std::move(done)) {}

  void run() override {
    result_ = mp::writeTestSound(folder_.getFullPathName().toStdString(), {}, [this](double p) {
      setProgress(p);
      return !threadShouldExit();
    });
  }

  void threadComplete(bool cancelled) override {
    juce::File organ;
    if (result_.ok) {
      organ = juce::File(juce::String::fromUTF8(result_.organFile.u8string().c_str()));
      // Its own room as the reverb, the first time only: after that the
      // organ's settings are the player's. Named once the definition is
      // there: the name comes from the organ's own name and id.
      const juce::File settings = proc_.settingsFileFor(organ);
      if (!settings.existsAsFile()) {
        const juce::File room(juce::String::fromUTF8(result_.roomFile.u8string().c_str()));
        settings.getParentDirectory().createDirectory();
        settings.replaceWithText("reverb 1 " + juce::String(kTestSoundReverbMix) + " " +
                                 room.getFullPathName() + "\n");
      }
    } else if (!cancelled && !threadShouldExit()) {
      juce::Logger::writeToLog("Test Sound organ not created: " + juce::String(result_.error));
      juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                             TRANS("Test Sound organ not created"),
                                             juce::String::fromUTF8(result_.error.c_str()));
    }
    if (done_) done_(organ);
    delete this;
  }

private:
  MasterpieceProcessor& proc_;
  juce::File folder_;
  std::function<void(const juce::File&)> done_;
  mp::TestSoundResult result_;
};
}  // namespace

void createTestSound(MasterpieceProcessor& proc, std::function<void(const juce::File&)> done) {
  // A folder of its own: "Organs" is the same folder as the per-organ
  // settings ("organs") wherever names ignore case.
  const juce::File folder = mp::dataFolder().getChildFile("Test Sound");
  folder.createDirectory();
  (new TestSoundThread(proc, folder, std::move(done)))->launchThread();
}

bool WizardPanel::isFirstRun(const MasterpieceProcessor& proc) {
  // No global settings file means the program has never been configured here.
  // Deliberately not a "seen the wizard" flag of its own: one more piece of
  // state to get out of step with reality, for no extra information.
  return !proc.globalSettingsFile().existsAsFile();
}

bool WizardPanel::needsKeyboardStep(const MasterpieceProcessor& proc) {
  if (isFirstRun(proc) || proc.consoleAsked() || !proc.defaultConsole().empty()) return false;
  // ALSA's own "Midi Through" port is on every Linux system and is no keyboard.
  for (const auto& in : juce::MidiInput::getAvailableDevices())
    if (proc.midiInputEnabled(in.name) && !in.name.startsWithIgnoreCase("Midi Through")) return true;
  return false;
}

WizardPanel::WizardPanel(MasterpieceProcessor& proc,
                         juce::AudioDeviceManager& devices, bool keyboardsOnly)
    : keyboardsOnly_(keyboardsOnly), proc_(proc), devices_(devices) {
  // Each label in the standard colours; the style moves them as it draws.
  auto style = [](juce::Label& l, float size, juce::Colour colour) {
    l.setColour(juce::Label::textColourId, colour);
    l.setFont(juce::Font(juce::FontOptions(size)));
    l.setJustificationType(juce::Justification::topLeft);
  };
  addAndMakeVisible(view_);
  view_.setViewedComponent(&page_, false);
  view_.setScrollBarsShown(true, false);
  addAndMakeVisible(title_);
  style(title_, 20.0f, juce::Colours::white);
  page_.addAndMakeVisible(body_);
  style(body_, 13.0f, juce::Colours::lightgrey);
  addAndMakeVisible(progress_);
  style(progress_, 12.0f, juce::Colours::grey);

  // 0 inputs, 2 outputs: an organ plays, it does not record, and offering an
  // input channel list here would be three more choices that change nothing.
  audio_ = std::make_unique<juce::AudioDeviceSelectorComponent>(
      devices_, 0, 0, 1, MasterpieceProcessor::kMaxOutputChannels, /*showMidiInputOptions*/ false,
      /*showMidiOutputSelector*/ false, /*showChannelsAsStereoPairs*/ true,
      /*hideAdvancedOptions*/ false);
  page_.addChildComponent(*audio_);

  // The display mode comes first: it decides what every later screen and
  // menu shows.
  for (const auto& [b, mode] : std::initializer_list<std::pair<juce::ToggleButton*, DisplayMode>>{
           {&simple_, DisplayMode::Simple}, {&standard_, DisplayMode::Standard}, {&advanced_, DisplayMode::Advanced}}) {
    b->setRadioGroupId(1);
    page_.addChildComponent(*b);
    b->setToggleState(proc_.displayMode() == mode, juce::dontSendNotification);
    b->onClick = [this, b = b, mode = mode] { if (b->getToggleState()) proc_.setDisplayMode(mode); };
  }

  page_.addChildComponent(midiHeading_);
  style(midiHeading_, 13.0f, juce::Colours::lightgrey);
  midiHeading_.setText(TRANS("MIDI inputs"),
                       juce::dontSendNotification);
  page_.addChildComponent(midiNone_);
  style(midiNone_, 13.0f, juce::Colours::grey);
  midiNone_.setMinimumHorizontalScale(1.0f);
  midiNone_.setText(
      TRANS("No MIDI inputs found. You can still play with the mouse on the "
            "on-screen keyboard, and plug a console in later."),
      juce::dontSendNotification);

  page_.addChildComponent(channelsHeading_);
  style(channelsHeading_, 13.0f, juce::Colours::lightgrey);
  channelsHeading_.setText(TRANS("Default channels"), juce::dontSendNotification);
  const auto& def = proc_.defaultConsole();
  for (int role = 0; role < kRoles; ++role) {
    auto& label = roleLabels_[static_cast<size_t>(role)];
    auto& box = roleChannels_[static_cast<size_t>(role)];
    style(label, 13.0f, juce::Colours::lightgrey);
    label.setText(role == 0 ? TRANS("Pedal") : TRANS("Manual %1").replace("%1", juce::String(role)),
                  juce::dontSendNotification);
    label.setJustificationType(juce::Justification::centredRight);
    page_.addChildComponent(label);
    box.addItem("-", 1);
    for (int c = 1; c <= 16; ++c) box.addItem(juce::String(c), c + 1);
    const auto it = def.find(role);
    // Keyboards only: the channels each keyboard played on up to 0.9, kept on Done.
    box.setSelectedId(it != def.end() ? it->second + 1 : keyboardsOnly_ ? role + 2 : 1,
                      juce::dontSendNotification);
    box.onChange = [this, role, &box] {
      proc_.setDefaultConsoleChannel(role, box.getSelectedId() - 1);
      showRoleDevices();
    };
    page_.addChildComponent(box);
    auto& device = roleDevices_[static_cast<size_t>(role)];
    device.setTooltip(TRANS("The MIDI device this keyboard comes from. Any device: every device sending on "
                            "the channel plays it."));
    device.onChange = [this, role, &device] {
      proc_.setDefaultConsoleDevice(role, ManualDialog::deviceInBox(device, proc_));
    };
    page_.addChildComponent(device);
  }
  showRoleDevices();

  for (const auto& in : juce::MidiInput::getAvailableDevices()) {
    auto b = std::make_unique<juce::ToggleButton>(in.name);
    b->setToggleState(devices_.isMidiInputDeviceEnabled(in.identifier),
                      juce::dontSendNotification);
    const auto id = in.identifier;
    const auto name = in.name;
    auto* raw = b.get();
    // The choice is the player's, kept as Settings > MIDI keeps it (#637):
    // closing the device alone lasted until the retry opened it again.
    b->onClick = [this, id, name, raw] {
      devices_.setMidiInputDeviceEnabled(id, raw->getToggleState());
      proc_.setMidiInputEnabled(name, raw->getToggleState());
    };
    page_.addChildComponent(*b);
    midiInputs_.push_back(std::move(b));
  }

  {
    const juce::String names[kSounds] = {TRANS("Fastest"), TRANS("Balanced"), TRANS("Most realistic")};
    const juce::String notes[kSounds] = {
        TRANS("The wind moves each pipe's level. Every pipe plays its samples as recorded."),
        TRANS("The wind also moves each pipe's pitch, a little flat while its chest sags. Tremulants keep a "
              "clean treble. Nearly as many voices as Fastest."),
        TRANS("The wind also moves each pipe's harmonics, darker while its chest sags and brighter while "
              "it rises. Fewer voices on a small computer.")};
    for (int i = 0; i < kSounds; ++i) {
      auto& b = sounds_[static_cast<size_t>(i)];
      b.setButtonText(names[i]);
      b.setRadioGroupId(2);
      b.setToggleState(proc_.windRealism() == i + 1, juce::dontSendNotification);
      b.onClick = [this, i] {
        if (sounds_[static_cast<size_t>(i)].getToggleState()) proc_.setWindRealism(i + 1);
      };
      page_.addChildComponent(b);
      auto& n = soundNotes_[static_cast<size_t>(i)];
      style(n, 13.0f, juce::Colours::grey);
      n.setMinimumHorizontalScale(1.0f);
      n.setText(notes[i], juce::dontSendNotification);
      page_.addChildComponent(n);
    }
  }

  page_.addChildComponent(openOrgan_);
  // Choosing an organ is the wizard's last question: the wizard closes and the
  // organ chooser opens, so the console is in view while the organ loads (#591).
  openOrgan_.onClick = [this] {
    auto open = onOpenOrgan;  // finish() may delete this panel
    finish(false);
    if (open) open();
  };
  page_.addChildComponent(organStatus_);
  style(organStatus_, 12.0f, juce::Colours::grey);
  page_.addChildComponent(testSound_);
  testSound_.setToggleState(kMobile, juce::dontSendNotification);
  page_.addChildComponent(testSoundNote_);
  style(testSoundNote_, 13.0f, juce::Colours::grey);
  testSoundNote_.setMinimumHorizontalScale(1.0f);
  testSoundNote_.setText(TRANS("A small organ generated on this device in a few seconds, to check the audio and "
                               "MIDI setup before a sample set is installed. One manual, one stop and a swell "
                               "pedal, in a large stone room. Created and loaded on Finish."),
                         juce::dontSendNotification);
  page_.addChildComponent(checkPerfNote_);
  style(checkPerfNote_, 13.0f, juce::Colours::grey);
  checkPerfNote_.setMinimumHorizontalScale(1.0f);
  checkPerfNote_.setText(TRANS("Once the first organ loads, Masterpiece measures this computer on a generated "
                               "organ, silently, for one or two minutes, and sets the engine settings that give the "
                               "most voices. Your audio settings stay as they are. Also in Settings > Audio > Device."),
                         juce::dontSendNotification);

  addAndMakeVisible(back_);
  // The style step (#1751): every choice applies at once, so the setup
  // window itself shows it.
  page_.addChildComponent(presetHeading_);
  presetHeading_.setText(TRANS("Style"), juce::dontSendNotification);
  page_.addChildComponent(shapeHeading_);
  shapeHeading_.setText(TRANS("Buttons"), juce::dontSendNotification);
  const auto choice = [this](std::vector<std::unique_ptr<juce::TextButton>>& out, const juce::String& name,
                             int group, std::function<void()> click) {
    auto b = std::make_unique<juce::TextButton>(name);
    b->setRadioGroupId(group);
    b->setClickingTogglesState(true);
    // The chosen one clear in every style; lightStyleChoices sets its face.
    b->onClick = std::move(click);
    page_.addChildComponent(*b);
    out.push_back(std::move(b));
  };
  const auto presets = stylePresets();
  for (size_t i = 0; i < presets.size(); ++i)
    choice(presetChoices_, presets[i].name, 7101, [this, i] { choosePreset(i); });
  const auto shapes = buttonShapeChoices();
  for (size_t i = 0; i < shapes.size(); ++i)
    choice(shapeChoices_, shapes[i].name, 7102, [this, i] { chooseShape(i); });
  lightStyleChoices(StyleParts::fromString(proc_.styleSetting()));
  for (size_t i = 0; i < samplePistons_.size(); ++i) {
    samplePistons_[i].setButtonText(juce::String(static_cast<int>(i) + 1));
    samplePistons_[i].setLookAndFeel(&pistonLook_);
    samplePistons_[i].setTooltip(TRANS("General pistons in this style"));
    page_.addChildComponent(samplePistons_[i]);
  }

  back_.onClick = [this] { showStep(step_ - 1); };
  addAndMakeVisible(next_);
  next_.onClick = [this] {
    if (keyboardsOnly_) keepChannels();
    if (keyboardsOnly_ || step_ + 1 >= kSteps) finish(testSound_.getToggleState() && !keyboardsOnly_);
    else showStep(step_ + 1);
  };
  addAndMakeVisible(skip_);
  // Skipping is a first-class answer. A player who knows their rig should not
  // have to click through three screens to reach an organ. The Test Sound
  // box keeps its say: ticked on a phone or tablet, the organ is made anyway.
  skip_.onClick = [this] { finish(testSound_.getToggleState() && !keyboardsOnly_); };
  if (keyboardsOnly_) {
    back_.setVisible(false);
    progress_.setVisible(false);
    skip_.setButtonText(TRANS("Not now"));
  }

  // The audio device's list grows with the type and the device chosen.
  page_.onChildSized = [this] {
    if (!laying_ && step_ == kAudioStep) resized();
  };
  showStep(keyboardsOnly_ ? kMidiStep : 0);
}

void WizardPanel::keepChannels() {
  for (int role = 0; role < kRoles; ++role)
    if (const int channel = roleChannels_[static_cast<size_t>(role)].getSelectedId() - 1; channel >= 1)
      proc_.setDefaultConsoleChannel(role, channel);
  // The organ loaded now plays by them too, unless it has its own.
  proc_.applyDefaultConsoleNow();
}

void WizardPanel::choosePreset(size_t index) {
  const auto presets = stylePresets();
  if (index < presets.size()) useStyle(presets[index].parts);
}

void WizardPanel::chooseShape(size_t index) {
  const auto shapes = buttonShapeChoices();
  if (index >= shapes.size()) return;
  auto parts = StyleParts::fromString(proc_.styleSetting());
  parts.buttons = shapes[index].key;
  useStyle(parts);
}

void WizardPanel::useStyle(const StyleParts& parts) {
  proc_.setStyleSetting(parts.toString());
  applyStyle(parts, proc_.textFontSetting());
  lightStyleChoices(parts);
}

void WizardPanel::lightStyleChoices(const StyleParts& parts) {
  const auto presets = stylePresets();
  for (auto* list : {&presetChoices_, &shapeChoices_})
    for (auto& b : *list) b->setColour(juce::TextButton::buttonOnColourId, chosenColour());
  for (size_t i = 0; i < presetChoices_.size() && i < presets.size(); ++i)
    presetChoices_[i]->setToggleState(presets[i].parts == parts, juce::dontSendNotification);
  const auto shapes = buttonShapeChoices();
  for (size_t i = 0; i < shapeChoices_.size() && i < shapes.size(); ++i)
    shapeChoices_[i]->setToggleState(parts.buttons == shapes[i].key, juce::dontSendNotification);
}

void WizardPanel::showStep(int step) {
  step_ = juce::jlimit(0, kSteps - 1, step);

  for (auto* b : {&simple_, &standard_, &advanced_}) b->setVisible(step_ == 0);
  audio_->setVisible(step_ == kAudioStep);
  midiHeading_.setVisible(step_ == kMidiStep && !midiInputs_.empty());
  midiNone_.setVisible(step_ == kMidiStep && midiInputs_.empty());
  for (auto& b : midiInputs_) b->setVisible(step_ == kMidiStep);
  channelsHeading_.setVisible(step_ == kMidiStep);
  for (auto& c : roleLabels_) c.setVisible(step_ == kMidiStep);
  for (auto& c : roleChannels_) c.setVisible(step_ == kMidiStep);
  for (auto& c : roleDevices_) c.setVisible(step_ == kMidiStep);
  presetHeading_.setVisible(step_ == kStyleStep);
  shapeHeading_.setVisible(step_ == kStyleStep);
  for (auto& b : presetChoices_) b->setVisible(step_ == kStyleStep);
  for (auto& b : shapeChoices_) b->setVisible(step_ == kStyleStep);
  for (auto& b : samplePistons_) b.setVisible(step_ == kStyleStep);
  for (auto& b : sounds_) b.setVisible(step_ == kSoundStep);
  for (auto& n : soundNotes_) n.setVisible(step_ == kSoundStep);
  openOrgan_.setVisible(step_ == kOrganStep);
  organStatus_.setVisible(step_ == kOrganStep);
  testSound_.setVisible(step_ == kOrganStep);
  testSoundNote_.setVisible(step_ == kOrganStep);
  checkPerfNote_.setVisible(step_ == kOrganStep && automaticSetupOffered());

  switch (step_) {
    case 0:
      title_.setText(TRANS("Display mode"), juce::dontSendNotification);
      body_.setText(
          TRANS("Simple: the main settings, with presets.\nStandard: also the ones players change most.\n"
                "Advanced: every setting.\n\nAlso in Settings > General."),
          juce::dontSendNotification);
      break;
    case kStyleStep:
      title_.setText(TRANS("Style"), juce::dontSendNotification);
      body_.setText(TRANS("The look of every window and of the buttons. A click shows it at once. High contrast "
                          "suits low vision.\n\nAlso in Settings > General."),
                    juce::dontSendNotification);
      break;
    case kAudioStep:
      title_.setText(TRANS("Audio device"), juce::dontSendNotification);
      body_.setText(
          TRANS("Output device and buffer size. 128 samples suit most computers; 256 if the sound crackles.\n\n"
                "Also in Settings > Audio > Device."),
          juce::dontSendNotification);
      break;
    case kMidiStep:
      // The devices there are now: one ticked a moment ago is listed too.
      showRoleDevices();
      if (keyboardsOnly_) {
        title_.setText(TRANS("Keyboard channels"), juce::dontSendNotification);
        body_.setText(
            TRANS("A MIDI device plays a manual only once a channel is set for it. Up to version 0.9 each "
                  "keyboard played on the organ's own channel: the pedal on 1, the first manual on 2, and "
                  "so on, as filled in below.\n\nDone keeps these channels for every organ without its own. "
                  "Also in Settings > MIDI > Keyboards."),
            juce::dontSendNotification);
        next_.setButtonText(TRANS("Done"));
        resized();
        view_.setViewPosition(0, 0);
        return;
      }
      title_.setText(TRANS("MIDI configuration"), juce::dontSendNotification);
      body_.setText(
          TRANS("MIDI channel and device of the pedal and each manual, for every organ without "
                "its own. A keyboard with no channel plays from no MIDI device.\n\n"
                "Also in Settings > MIDI > Keyboards."),
          juce::dontSendNotification);
      break;
    case kSoundStep:
      title_.setText(TRANS("Sound realism"), juce::dontSendNotification);
      body_.setText(TRANS("How much the wind of a chest moves its pipes while it sags and rises. Each step "
                          "sounds closer to a real organ.\n\n"
                          "Also in the tuning panel on the top bar."),
                    juce::dontSendNotification);
      break;
    default:
      title_.setText(TRANS("Organ"), juce::dontSendNotification);
      body_.setText(
          TRANS("Definition file or package. The first load of a large set takes longer."),
          juce::dontSendNotification);
      organStatus_.setText(
          proc_.organModel().organName.empty()
              ? TRANS("No organ loaded yet")
              : TRANS("Loaded: %1").replace("%1", juce::String(proc_.organModel().organName)),
          juce::dontSendNotification);
      break;
  }

  back_.setEnabled(step_ > 0);
  next_.setButtonText(step_ + 1 >= kSteps ? TRANS("Finish") : TRANS("Next"));
  progress_.setText(TRANS("Step %1 of %2")
                        .replace("%1", juce::String(step_ + 1))
                        .replace("%2", juce::String(kSteps)),
                    juce::dontSendNotification);
  resized();
  view_.setViewPosition(0, 0);
}

void WizardPanel::showRoleDevices() {
  const auto& def = proc_.defaultConsole();
  const auto& devices = proc_.defaultConsoleDevices();
  for (int role = 0; role < kRoles; ++role) {
    auto& device = roleDevices_[static_cast<size_t>(role)];
    const auto dev = devices.find(role);
    ManualDialog::fillDeviceBox(device, proc_, dev == devices.end() ? std::string() : dev->second);
    // The box opens once the keyboard has a channel.
    device.setEnabled(def.count(role) != 0 || roleChannels_[static_cast<size_t>(role)].getSelectedId() > 1);
  }
}

void WizardPanel::finish(bool testSound) {
  // Writing the defaults is what makes this a first run that has happened.
  // An installation set up here has been asked for its channels.
  // Keyboards only: the defaults stay as the player left them.
  proc_.setConsoleAsked();
  // The organ loaded already, from the command line, plays by the channels
  // set here at once, unless it has its own: they reached it only at the
  // next start.
  if (!keyboardsOnly_) {
    proc_.applyDefaultConsoleNow();
    proc_.saveGlobalDefaults();
  }
  if (onFinished) onFinished();
  // Skipped or finished, the first organ is measured, on every platform.
  if (!keyboardsOnly_ && automaticSetupOffered() && onCheckPerformance) onCheckPerformance();
  // Held here: closing the dialog deletes this panel.
  auto load = onLoadOrgan;
  auto& proc = proc_;
  if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
    dw->closeButtonPressed();
  if (testSound)
    createTestSound(proc, [load](const juce::File& organ) {
      if (organ != juce::File() && load) load(organ);
    });
}

void WizardPanel::paint(juce::Graphics& g) {
  g.fillAll(windowBackground());
}

void WizardPanel::lookAndFeelChanged() { repaint(); }

void WizardPanel::resized() {
  const juce::ScopedValueSetter<bool> laying(laying_, true);
  auto r = getLocalBounds().reduced(16);

  auto footer = r.removeFromBottom(kRow + 8);
  const int skip = roomFor(skip_, 116, kRow + 4) + 4;
  if (!keyboardsOnly_ && footer.getWidth() < 3 * 110 + skip) {
    // A phone held upright: all of them narrower by the same share.
    layAcross(footer.reduced(0, 2), 4, {{&progress_, 110}, {&skip_, skip}, {&back_, 110}, {&next_, 110}});
  } else {
    progress_.setBounds(footer.removeFromLeft(110));
    next_.setBounds(footer.removeFromRight(110).reduced(2, 2));
    back_.setBounds(footer.removeFromRight(110).reduced(2, 2));
    skip_.setBounds(footer.removeFromRight(skip).reduced(2, 2));
  }

  title_.setBounds(r.removeFromTop(32));
  view_.setBounds(r);
  // In a low window the step closes up first, and scrolls where that is still
  // too much.
  int width = r.getWidth();
  int height = layStep(width, false);
  if (height > r.getHeight()) height = layStep(width, true);
  if (height > r.getHeight()) {
    width -= view_.getScrollBarThickness();
    height = layStep(width, true);
  }
  page_.setSize(width, juce::jmax(height, r.getHeight()));
}

int WizardPanel::layStep(int width, bool close) {
  juce::Rectangle<int> r(0, 0, width, 100000);
  const bool narrow = width < 480;  // a phone held upright
  // A text at its usual height, or more where its lines need it.
  const auto text = [&](juce::Label& l, int usual, int indent) {
    const int lines = linesHeight(l, width - indent);
    l.setBounds(r.removeFromTop(close ? lines : juce::jmax(usual, lines)).withTrimmedLeft(indent));
  };
  const auto upTo = [](int w, juce::Rectangle<int> row) { return row.withWidth(juce::jmin(w, row.getWidth())); };
  text(body_, 96, 0);
  r.removeFromTop(8);

  if (step_ == 0) {
    for (auto* b : {&simple_, &standard_, &advanced_}) {
      b->setBounds(upTo(300, r.removeFromTop(kRow).withTrimmedLeft(12)));
      r.removeFromTop(4);
    }
    return r.getY() - 4;
  }
  if (step_ == kStyleStep) {
    // Two grids of choices, and pistons to show the round styles.
    const auto grid = [&r](std::vector<std::unique_ptr<juce::TextButton>>& choices, int columns) {
      const int w = r.getWidth() / columns;
      for (size_t i = 0; i < choices.size(); i += static_cast<size_t>(columns)) {
        auto row = r.removeFromTop(kRow);
        for (size_t j = i; j < std::min(choices.size(), i + static_cast<size_t>(columns)); ++j)
          choices[j]->setBounds(row.removeFromLeft(w).reduced(2, 1));
        r.removeFromTop(2);
      }
    };
    auto head = r.removeFromTop(kRow);
    for (auto it = samplePistons_.rbegin(); it != samplePistons_.rend(); ++it)
      it->setBounds(head.removeFromRight(kRow + 4).reduced(2));
    presetHeading_.setBounds(head);
    grid(presetChoices_, narrow ? 3 : 5);
    r.removeFromTop(6);
    shapeHeading_.setBounds(r.removeFromTop(kRow));
    grid(shapeChoices_, narrow ? 3 : 4);
    return r.getY();
  }
  if (step_ == kAudioStep) {
    // It takes the height it needs by itself.
    audio_->setBounds(r.withHeight(audio_->getHeight()));
    return audio_->getBottom();
  }
  if (step_ == kMidiStep) {
    // The channels first, two to a row with their devices, then the inputs,
    // which can be many.
    channelsHeading_.setBounds(r.removeFromTop(kRow));
    const int across = narrow ? 1 : 2, each = (r.getWidth() - 12) / across;
    for (int role = 0; role < kRoles; role += across) {
      auto line = r.removeFromTop(kRow).withTrimmedLeft(12);
      for (int k = role; k < role + across && k < kRoles; ++k) {
        auto cell = line.removeFromLeft(each);
        roleLabels_[static_cast<size_t>(k)].setBounds(cell.removeFromLeft(72));
        cell.removeFromLeft(4);
        roleChannels_[static_cast<size_t>(k)].setBounds(cell.removeFromLeft(56).reduced(0, 1));
        cell.removeFromLeft(4);
        roleDevices_[static_cast<size_t>(k)].setBounds(cell.withTrimmedRight(12).reduced(0, 1));
      }
      r.removeFromTop(2);
    }
    r.removeFromTop(8);
    if (midiInputs_.empty()) {
      text(midiNone_, 60, 0);
      return r.getY();
    }
    midiHeading_.setBounds(r.removeFromTop(kRow));
    for (auto& b : midiInputs_) {
      b->setBounds(r.removeFromTop(kRow).withTrimmedLeft(12));
      r.removeFromTop(2);
    }
    return r.getY();
  }
  if (step_ == kSoundStep) {
    for (int i = 0; i < kSounds; ++i) {
      sounds_[static_cast<size_t>(i)].setBounds(upTo(300, r.removeFromTop(kRow).withTrimmedLeft(12)));
      text(soundNotes_[static_cast<size_t>(i)], 40, 36);
      r.removeFromTop(6);
    }
    return r.getY();
  }
  openOrgan_.setBounds(upTo(200, r.removeFromTop(kRow + 4)));
  r.removeFromTop(8);
  organStatus_.setBounds(r.removeFromTop(kRow));
  r.removeFromTop(close ? 4 : 16);
  testSound_.setBounds(upTo(320, r.removeFromTop(kRow)));
  text(testSoundNote_, 72, 24);
  r.removeFromTop(8);
  text(checkPerfNote_, 56, 0);
  return r.getY();
}

}  // namespace mp::ui
