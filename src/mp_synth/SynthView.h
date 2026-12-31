// The Synthetic stops window: the organ's panels, their stops, and the sound
// editor for the ranks of a stop.
//
// What only changes the sound is heard while it is moved and saved a moment
// later. Panels and stops added or taken away wait for "Load the changes".
#pragma once

#include "SynthExtension.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

namespace mp::synth {

class SynthView final : public juce::Component, private juce::Timer {
public:
  SynthView(SynthExtension& own, MasterpieceProcessor& proc, std::function<void()> reopen);
  ~SynthView() override;

  void resized() override;

  // ---- for the tests and the manual's pictures ----
  // Adds a preset's panel on the keyboard that suits it, as its menu entry does.
  void addPanel(const PresetPanel* preset, const std::string& style);
  void select(int panel, int stop, int rank = 0);
  const PanelSet& panels() const;
  bool changesToLoad() const;

private:
  class Content;
  void timerCallback() override;

  juce::Viewport viewport_;
  std::unique_ptr<Content> content_;
};

}  // namespace mp::synth
