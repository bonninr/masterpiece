// The Mixer tab's channel strips: a mixing desk's fader with a scale in
// decibels, a lamp meter beside it, mute and solo, the level as a number and
// the strip's name below. One strip per rank, division, group and output pair.
// And the desk fader's look for every other fader that changes the sound.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "Styles.h"

#include <functional>
#include <vector>

namespace mp {

// A mixing desk's fader: a dark slot and a ribbed cap with a line across its
// middle, in the slider's thumb colour. Ticks from the slider's "ticks"
// property, its "unity" tick longer and brighter, with their numbers where
// there is room. The value box at the fader's end shows the exact value, light
// on black, and takes a typed one.
class FaderLook : public ui::FollowingLook {
public:
  FaderLook();
  void drawLinearSlider(juce::Graphics& g, int x, int y, int w, int h, float sliderPos, float minPos,
                        float maxPos, juce::Slider::SliderStyle style, juce::Slider& s) override;
  // A small potentiometer: a dark knob with a light pointer, its travel as an
  // arc around it, lit up to the value.
  void drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float startAngle,
                        float endAngle, juce::Slider& s) override;
  int getSliderThumbRadius(juce::Slider& s) override;
  juce::PopupMenu::Options getOptionsForComboBoxPopupMenu(juce::ComboBox& box, juce::Label& label) override;
  juce::Label* createSliderTextBox(juce::Slider& s) override;
  // A box on a strip: a small font and a narrow arrow, so a name such as
  // "Default" fits the strip's width.
  juce::Font getComboBoxFont(juce::ComboBox& box) override;
  void drawComboBox(juce::Graphics& g, int w, int h, bool down, int buttonX, int buttonY, int buttonW, int buttonH,
                    juce::ComboBox& box) override;
  void positionComboBoxText(juce::ComboBox& box, juce::Label& label) override;
  static constexpr int kComboArrow = 12;

  // The cap's size along the travel and across it, on a mixer strip.
  // Small caps, so the scale and the meter keep the room (#1020).
  static constexpr int kCapLength = 22, kCapWidth = 16;
  // The flat bar every fader outside a mixer strip has (#1188).
  static constexpr int kPlainCapLength = 6;
  static constexpr int kCapLengthHorizontal = 10;
  // One look for every fader, kept for the program's life.
  static FaderLook& shared();
  // The length of a slider's cap along its travel.
  static int capLength(const juce::Slider& s);
};

// The cap lines' colours: grey for a channel, amber for a division, cyan for a
// group, red for an output and the master.
namespace fader {
inline const juce::Colour kChannel{0xffe6e6e6}, kDivision{0xfff0b030}, kGroup{0xff4fc3d9}, kMaster{0xffe0483c};
// For a fader with no level that stands for "as it was".
inline constexpr double kNoUnity = 1.0e300;
// Five ticks from lo to hi, evenly.
inline std::vector<double> evenTicks(double lo, double hi) {
  return {lo, lo + (hi - lo) * 0.25, lo + (hi - lo) * 0.5, lo + (hi - lo) * 0.75, hi};
}
}  // namespace fader

// Gives a slider the desk fader's look: ticks at `ticks`, in the slider's own
// values, `unity` the long one, and the cap's line in `colour`.
void styleFader(juce::Slider& s, const std::vector<double>& ticks, double unity,
                juce::Colour colour = fader::kChannel);

// A column of lamps lit to a level. 2 dB a lamp from -50 dBFS to full scale:
// green to -18, amber above. An output's meter shows red from -6, where its
// signal comes near full scale; a balance meter stops at amber. The highest
// lamp of the last moment is held a little while.
class StripMeter : public juce::Component, public juce::SettableTooltipClient {
public:
  StripMeter();
  // A linear level, 1 is full scale. Repaints only when a lamp changes.
  void setLevel(float level);
  void setShowsClipping(bool on) { showsClipping_ = on; }
  void paint(juce::Graphics& g) override;

  static constexpr int kLamps = 26;
  static constexpr float kFloorDb = -50.0f, kStepDb = 2.0f;
  // How many lamps a level lights.
  static int lampsFor(float level);

private:
  int lit_ = 0, held_ = 0, holdTicks_ = 0;
  bool showsClipping_ = false;
};

class ChannelStrip : public juce::Component {
public:
  enum class Kind { Rank, Division, Group, Pair };
  ChannelStrip(Kind kind, const juce::String& name, const juce::String& tooltip);
  ~ChannelStrip() override;

  // The level's value, 0..kTop of the live levels; the readout follows.
  void setLevel(int value);
  int level() const;
  void setMeter(float level) { meter_.setLevel(level); }
  void setMuted(bool on) { mute.setToggleState(on, juce::dontSendNotification); }
  void setSoloed(bool on) { solo.setToggleState(on, juce::dontSendNotification); }
  // A control above the readout, such as a rank's pair; the strip shows it
  // and lays it out, the caller keeps it.
  void setTopControl(juce::Component* c);
  // Narrow: the scale's ticks without numbers, the readout without its unit.
  void setNarrow(bool on);
  const juce::String& name() const { return name_; }
  // A name the player gives: a double-click on it types a new one (#1188).
  void setRenamable(std::function<void(const juce::String&)> renamed);
  void editName() { label_.showEditor(); }
  // The master volume's strip: the level and its meter, without mute and
  // solo.
  void setMaster();

  std::function<void(int)> onLevel;
  std::function<void(bool)> onMute, onSolo;
  // A right-click anywhere on the strip, for the strip's own menu.
  std::function<void()> onMenu;

  juce::Slider fader{juce::Slider::LinearVertical, juce::Slider::NoTextBox};
  juce::TextButton mute{"M"}, solo{"S"};
  juce::TextButton midi;

  void paint(juce::Graphics& g) override;
  void resized() override;

  // Sized to the small fader cap: more strips in view.
  static constexpr int kWidth = 72, kNarrowWidth = 44;
  static constexpr int kMinHeight = 300;
  static int widthFor(bool narrow) { return narrow ? kNarrowWidth : kWidth; }
  // Where 0 dB stands on the travel, from the bottom: three quarters up, as on
  // a desk, the boost above it and the cut below.
  static constexpr double kUnityAt = 0.75;
  // The travel under 0 dB, as a desk's fader has it (#1195): the 10 dB under
  // 0 dB, where a balance is set, take the most room, and each 10 dB further
  // down less, to -40 dB just above the bottom; the bottom is silence. Only
  // where the cap stands changes: the live level's steps, what MIDI sends
  // and what is saved stay the same.
  static constexpr double kTravelDb[] = {0.0, -10.0, -20.0, -30.0, -40.0};
  static constexpr double kTravelAt[] = {kUnityAt, 0.48, 0.28, 0.14, 0.04};
  // A live level's place on the travel, 0 the bottom and 1 the top, and the
  // level at a place, not yet rounded to a step.
  static double travelOf(double value);
  static double valueAt(double proportion);

private:
  void showValue();
  Kind kind_;
  juce::String name_;
  juce::Label value_, label_;
  StripMeter meter_;
  juce::Component* top_ = nullptr;
  juce::Rectangle<int> scale_;
  bool narrow_ = false;
  struct MenuClick final : juce::MouseListener {
    explicit MenuClick(ChannelStrip& s) : strip(s) {}
    void mouseDown(const juce::MouseEvent& e) override {
      if (e.mods.isPopupMenu() && strip.onMenu) strip.onMenu();
    }
    ChannelStrip& strip;
  } menuClick_{*this};
};

}  // namespace mp
