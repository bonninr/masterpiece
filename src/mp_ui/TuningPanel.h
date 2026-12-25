// Temperament, pitch and transposer: the tuning a player changes between
// pieces, over the organ's own. Opened from the top bar's Tuning button, whose
// label always says what is in force, so the panel itself can stay closed.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "../mp_audio/MasterpieceProcessor.h"

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace mp::ui {

class TuningPanel : public juce::Component, private juce::Timer {
public:
  explicit TuningPanel(MasterpieceProcessor& p);
  ~TuningPanel() override;
  void resized() override;
  void paint(juce::Graphics& g) override;

  // One line for the top bar: "Werckmeister III · A 415 · +2".
  static juce::String summary(const MasterpieceProcessor& p);

private:
  void timerCallback() override;
  void refresh();
  void fillTemperaments();
  void showMidiMenu();
  // A Scala file, a Hauptwerk temperament file, or a Hauptwerk package (#1718).
  void loadTemperamentFile(const juce::File& f);
  void chooseTemperament(const std::string& choice, const juce::String& shown);
  // The twelve values under the temperament, in place of the rows below.
  void showCents(bool on);
  void saveCents();
  void showRows();
  // The fader's middle: the pitch a button set, or the nearest of them.
  void centrePitchOn(double hz);
  void setPitch(double hz);
  void typePitch(const juce::String& text);
  int nameWidth(int width) const;
  bool buttonsBelow(int width) const;

  MasterpieceProcessor& proc_;
  juce::Label temperamentLabel_, pitchLabel_, transposeLabel_;
  juce::ComboBox temperament_;
  std::vector<std::string> choices_;  // by item id - 1
  juce::TextButton scala_{TRANS("From file...")};
  juce::TextButton midi_{"MIDI"};
  std::unique_ptr<juce::FileChooser> chooser_;

  // A list of cents of the player's own.
  juce::TextButton edit_{TRANS("Edit...")}, save_{TRANS("Save")}, delete_{TRANS("Delete")}, cancel_{TRANS("Cancel")};
  juce::TextEditor name_;
  juce::Label nameLabel_, centsHint_;
  std::array<juce::Label, 12> centsNames_;
  std::array<juce::TextEditor, 12> cents_;
  bool editing_ = false;

  // Cents from pitchCentre_, the pitch in the box; which note keeps it.
  juce::Slider pitch_{juce::Slider::LinearHorizontal, juce::Slider::NoTextBox};
  double pitchCentre_ = 440.0;
  juce::ComboBox fixedNote_;
  juce::Label pitchHz_, pitchNote_;
  juce::TextButton native_, a392_{"392"}, a415_{"415"}, a440_{"440"}, a442_{"442"}, a466_{"466"};

  juce::TextButton down_{"-"}, up_{"+"}, zero_{"0"};
  juce::Label transposeValue_;

  // Unevenness: pipe detune, wind sway and pipe drift, in cents.
  juce::Label unevennessLabel_, detuneLabel_, swayLabel_, driftLabel_;
  juce::Slider detune_{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};
  juce::Slider sway_{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};
  juce::Slider drift_{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};

  juce::Label windLabel_;
  juce::ComboBox wind_;

  // Pipe wind flow: the air every pipe draws, 0 to 500% (D#1616).
  juce::Label flowLabel_;
  juce::Slider flow_{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};
  juce::TextButton flowReset_;

  // Wind darkening: how far the wind moves the harmonics, 0 to 500%.
  juce::Label darkLabel_;
  juce::Slider dark_{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};
  juce::TextButton darkReset_;
  juce::Label note_;
};

} // namespace mp::ui
