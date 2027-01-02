// SPDX-License-Identifier: GPL-3.0-only
// Virtual LCD panels (#1649): a console's displays on the screen, for testing
// a display setup without the hardware. Each panel shows the Hauptwerk LCD
// message for its display number, two lines of 16 characters in the message's
// colour, from every message Masterpiece sends to its MIDI output. The panel
// list is kept with the organ. The output carries the display lines only
// while this window shows.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "../mp_audio/MasterpieceProcessor.h"

#include <map>
#include <memory>
#include <vector>

namespace mp::ui {

class VirtualDisplaysPanel : public juce::Component, private juce::Timer {
public:
  explicit VirtualDisplaysPanel(MasterpieceProcessor& p);
  ~VirtualDisplaysPanel() override;
  void paint(juce::Graphics& g) override;
  void resized() override;

  // The colour a panel draws a message's colour code in; 0 is a dark panel.
  static juce::Colour textColour(int colour);
  // The panel's two 16-character lines from a message's 32 characters.
  static std::pair<juce::String, juce::String> lines(const std::string& text);
  // Shows one display's message; true when the panel changed.
  bool showLine(MasterpieceProcessor::DisplayLine line);

private:
  void timerCallback() override;
  void follow(bool on);
  void rebuild();
  void addPanel();
  void removePanel(size_t index);
  void renumber(size_t index, int id);
  juce::Rectangle<int> panelBounds(size_t index) const;

  MasterpieceProcessor& proc_;
  bool on_ = false;
  std::vector<int> ids_;
  std::map<int, MasterpieceProcessor::DisplayLine> shown_;
  juce::TextButton add_;
  juce::Label hint_;
  std::vector<std::unique_ptr<juce::Label>> numbers_;
  std::vector<std::unique_ptr<juce::TextButton>> removes_;
};

class VirtualDisplaysWindow : public juce::DocumentWindow {
public:
  explicit VirtualDisplaysWindow(MasterpieceProcessor& p);
  void closeButtonPressed() override;
};

}  // namespace mp::ui
