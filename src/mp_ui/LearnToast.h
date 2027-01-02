// A brief note that a MIDI learn took (#1508): "Principal 8 <- Note C2 (36)
// ch 2" over the console. It grows in, holds, then fades away on its own; it
// takes no clicks, so the player goes on playing or learning the next stop.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace mp::ui {

class LearnToast final : public juce::Component, private juce::Timer {
public:
  LearnToast();
  // Shows `text`, centred near the top of `area` (the parent's coordinates).
  void show(const juce::String& text, juce::Rectangle<int> area);
  void paint(juce::Graphics& g) override;

  // The toast's look at `ms` after it appeared: its scale and opacity.
  // 0 opacity once it has gone.
  static float scaleAt(double ms);
  static float alphaAt(double ms);
  static constexpr double kGrowMs = 220.0, kHoldMs = 1500.0, kFadeMs = 800.0;

private:
  void timerCallback() override;
  void apply();
  juce::String text_;
  double shownAt_ = 0.0;
};

}  // namespace mp::ui
