// First-run wizard: how much of the program to show, then the three things
// that stop a new installation making a sound, in the order they stop it.
//
// This is not a tour. Every step is a decision the program genuinely cannot
// make for the player, and each one is skippable because a player who already
// knows their rig should not be made to click through it:
//
//   0. Simple or Advanced      how many settings the menus show; switched
//                              later under Settings > General > Display mode
//   1. the style               the window and button styles, shown at once
//                              (#1751); also in Settings > General
//   2. the audio device        nothing is audible without one
//   3. the MIDI input          and which channel plays which manual, which no
//                              organ file can guess
//   4. sound realism       how much the wind moves each pipe, and what
//                              that costs in voices; also in the tuning panel
//   5. an organ                the sample set lives wherever the player put it,
//                              or the Test Sound organ, generated here (#882)
//
// Shown once, when there is no global settings file yet, and reachable again
// afterwards — a rig changes, and "run it again" should not mean deleting
// configuration to trick the program into offering it.
#pragma once
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "../mp_audio/MasterpieceProcessor.h"
#include "CombinationsWindow.h"
#include "Styles.h"

#include <array>
#include <functional>
#include <memory>

namespace mp::ui {

class WizardPanel : public juce::Component {
public:
  // `keyboardsOnly`: the MIDI step alone, for an installation from before a
  // MIDI device played only what is set for it (#942). Its channels are
  // filled in as the organs numbered them up to 0.9, the pedal on 1 and the
  // first manual on 2, and saved on Done.
  WizardPanel(MasterpieceProcessor& proc, juce::AudioDeviceManager& devices, bool keyboardsOnly = false);
  // The size the program opens it at, wide enough for its lists in every language.
  static constexpr int kWidth = 680, kHeight = 520;

  void resized() override;
  void paint(juce::Graphics& g) override;

  // Called when the wizard finishes or is skipped, so the caller can record
  // that it has been offered and need not appear again unasked.
  std::function<void()> onFinished;
  // Asks the host to open an organ, because the file dialog and what happens
  // after a load belong to the application, not to this panel.
  std::function<void()> onOpenOrgan;
  // Loads an organ the wizard made: the Test Sound organ.
  std::function<void(const juce::File&)> onLoadOrgan;
  // Asks the host to run the performance check once the first organ plays,
  // and keep the best settings.
  std::function<void()> onCheckPerformance;

  // Whether this installation has been through the wizard. A file the player
  // has never had is the only honest signal of a first run.
  static bool isFirstRun(const MasterpieceProcessor& proc);
  // Whether to ask for the keyboards' channels once: an installation set up
  // before 0.10, with a MIDI input open and no default channels, whose
  // console has played no manual since (#942). Asked once, whatever the
  // answer.
  static bool needsKeyboardStep(const MasterpieceProcessor& proc);

private:
  bool keyboardsOnly_ = false;
  // Keyboards only: the channels shown, saved as the default console.
  void keepChannels();
  void showStep(int step);
  // Closes the wizard; with `testSound`, the Test Sound organ is created and
  // loaded after it.
  void finish(bool testSound);

  MasterpieceProcessor& proc_;
  juce::AudioDeviceManager& devices_;

  int step_ = 0;
  juce::Label title_;
  // What a step shows under its title. It scrolls in a window too low for it,
  // a phone on its side.
  struct StepPage final : juce::Component {
    std::function<void()> onChildSized;
    void childBoundsChanged(juce::Component*) override {
      if (onChildSized) onChildSized();
    }
  };
  StepPage page_;
  juce::Viewport view_;
  bool laying_ = false;
  // Lays the step out at this width and gives the height it takes. `close`
  // leaves no spare room around its texts.
  int layStep(int width, bool close);
  juce::Label body_;
  // Step 0: Simple, Standard or Advanced.
  juce::ToggleButton simple_{TRANS("Simple")};
  juce::ToggleButton standard_{TRANS("Standard")};
  juce::ToggleButton advanced_{TRANS("Advanced")};
  // Step 1: the styles (#1751) and the buttons' shapes, with pistons to
  // show the round ones. The other parts are in Settings > General.
  juce::Label presetHeading_, shapeHeading_;
  std::vector<std::unique_ptr<juce::TextButton>> presetChoices_, shapeChoices_;
  PistonLook pistonLook_;
  std::array<juce::TextButton, 4> samplePistons_;
  void choosePreset(size_t index);
  void chooseShape(size_t index);
  // Keeps and shows `parts`, with the choices that match them lit.
  void useStyle(const StyleParts& parts);
  void lightStyleChoices(const StyleParts& parts);
  void lookAndFeelChanged() override;
  // Step 2 embeds JUCE's own device selector rather than reimplementing it:
  // the list of drivers, rates and buffer sizes is the operating system's
  // answer, and a second opinion about it would only ever be wrong.
  std::unique_ptr<juce::AudioDeviceSelectorComponent> audio_;
  juce::Label midiHeading_;
  std::vector<std::unique_ptr<juce::ToggleButton>> midiInputs_;
  juce::Label midiNone_;
  // The channel each keyboard comes in on, for every organ with none saved:
  // the same setting as Settings > MIDI > Default channels (#679).
  static constexpr int kRoles = 6;
  juce::Label channelsHeading_;
  std::array<juce::Label, kRoles> roleLabels_;
  std::array<juce::ComboBox, kRoles> roleChannels_;
  // And the device each one comes from, or any device (#942).
  std::array<juce::ComboBox, kRoles> roleDevices_;
  void showRoleDevices();
  // Step 4: sound realism, the wind's three steps with what each costs.
  static constexpr int kSounds = 3;
  std::array<juce::ToggleButton, kSounds> sounds_;
  std::array<juce::Label, kSounds> soundNotes_;
  juce::TextButton openOrgan_{TRANS("Choose an organ...")};
  juce::Label organStatus_;
  // Ticked from the start on a phone or tablet, where a sample set takes
  // longest to bring in.
  juce::ToggleButton testSound_{TRANS("Create the Test Sound organ")};
  juce::Label testSoundNote_;
  // The performance check runs on the first organ loaded and
  // keeps the best settings. Every platform, phones and tablets too.
  juce::Label checkPerfNote_;

  juce::TextButton back_{TRANS("Back")};
  juce::TextButton next_{TRANS("Next")};
  juce::TextButton skip_{TRANS("Skip setup")};
  juce::Label progress_;
};

// Generates the Test Sound organ in the program's "Test Sound" folder on every core,
// with a progress bar and a Cancel button, and gives `done` its definition
// file, or an empty file when it was cancelled or failed. The first time, the
// organ's settings start with its room as the reverb. Runs on the message
// thread; `done` does too.
void createTestSound(MasterpieceProcessor& proc, std::function<void(const juce::File&)> done);

}  // namespace mp::ui
