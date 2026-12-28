#pragma once

#include "CombinationsWindow.h"

#include <array>
#include <functional>
#include <memory>

namespace mp::ui {

// The strip under the console (View > Player bar): the setter, the
// combination digits, the steps, General Cancel, the frame and Record, large
// enough for a finger, so a touch console keeps them in reach in every view
// (klangpost, D#1721). Show scope and Set scope join them while the player
// has scoped pistons or either is on, lit as they are (#1778). The buttons
// are fixed; each answers a right-click or a long press with its MIDI menu,
// as the combinations window's do.
// Record (klangpost, D#1721): a round red icon on a plain button; the button
// red with the stop square while a take is made. Its text, Record or Stop, is
// what a screen reader says.
class RecordButton : public PistonButton {
public:
  using PistonButton::PistonButton;
  bool recording = false;
  void paintButton(juce::Graphics& g, bool highlighted, bool down) override;
};

// A bar button's colours: `set` for one that can be pressed to effect, `lit`
// while what it stands for is on, red rather than amber when that captures.
void paintBarButton(juce::TextButton& b, bool set, bool lit, bool capture = false);
// Record while idle and while a take is made: its colours, word and symbol.
void showRecording(RecordButton& b, bool recording);
// The MIDI menu of a bar button: learn, the MIDI window, clear.
void showBarMidiMenu(MasterpieceProcessor& proc, PistonButton& b, MidiTargetKind kind, Id id);

// A round piston; a long name makes it a pill.
class RoundButton : public PistonButton {
public:
  using PistonButton::PistonButton;
  void paintButton(juce::Graphics& g, bool highlighted, bool down) override;
};

// The crescendo pedal's step, "Cr 05", in a dark box as the frame's.
class StepReadout : public juce::Component, public juce::SettableTooltipClient {
public:
  void setStep(int step);
  // The height of its text in the room it has.
  float textHeight() const;
  int step() const { return step_; }
  void paint(juce::Graphics& g) override;

private:
  int step_ = -1;
};

// A small arrow that closes the player bar, or opens it from the status line.
class BarArrow : public juce::Button {
public:
  explicit BarArrow(bool up) : juce::Button({}), up_(up) {}
  void paintButton(juce::Graphics& g, bool highlighted, bool down) override;

private:
  bool up_;
};

class PlayerBar : public juce::Component, private juce::Timer {
public:
  explicit PlayerBar(MasterpieceProcessor& p);
  ~PlayerBar() override;

  // Its height in a window that high: a finger's size on a small screen, and
  // larger pistons where the console has room to give (D#1721).
  static constexpr int kHeight = 48;
  static constexpr int kTallHeight = 56;
  static int heightIn(int windowHeight) { return windowHeight >= 900 ? kTallHeight : kHeight; }

  // A line for the status bar: the file a take was saved to.
  std::function<void(const juce::String&)> onStatus;

  // The arrow at its right end was pressed.
  std::function<void()> onClose;

  // The frame readout as the top bar has it; the editor copies it here.
  void showFrame(const FrameLabel& from);

  // Labels, lit states and what is enabled, from the processor now.
  void refresh();

  void paint(juce::Graphics& g) override;
  void resized() override;
  void visibilityChanged() override;

  // For a test.
  PistonButton& setButton() { return set_; }
  PistonButton& digit(int i) { return *digits_[static_cast<size_t>(i)]; }
  PistonButton& prevButton() { return prev_; }
  PistonButton& nextButton() { return next_; }
  PistonButton& backButton() { return back_; }
  PistonButton& forwardButton() { return forward_; }
  PistonButton& cancelButton() { return cancel_; }
  RecordButton& recordButton() { return record_; }
  PistonButton& showScopeButton() { return showScope_; }
  PistonButton& setScopeButton() { return setScope_; }
  FrameLabel& frame() { return frame_; }
  StepReadout& crescendo() { return crescendo_; }
  juce::Button& closeButton() { return close_; }

private:
  void timerCallback() override { refresh(); }
  void midiMenu(PistonButton& b, MidiTargetKind kind, Id id) { showBarMidiMenu(proc_, b, kind, id); }

  MasterpieceProcessor& proc_;
  RoundButton set_{TRANS("Set")};
  std::array<std::unique_ptr<PistonButton>, 10> digits_;
  RoundButton prev_{"-"};
  RoundButton next_{"+"};
  RoundButton back_{"-10"};
  RoundButton forward_{"+10"};
  RoundButton cancel_{TRANS("GC")};
  FrameLabel frame_;
  StepReadout crescendo_;
  BarArrow close_{false};
  PistonButton showScope_{TRANS("Show scope")};
  PistonButton setScope_{TRANS("Set scope")};
  RecordButton record_{TRANS("Record")};
  bool levels_ = false;
  int perLevel_ = 10;
};

} // namespace mp::ui
