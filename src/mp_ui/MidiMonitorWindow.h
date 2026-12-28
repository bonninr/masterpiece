// SPDX-License-Identifier: GPL-3.0-only
// The MIDI monitor (Discussion #1858): each pedal and knob that moves, with
// its value now and the lowest and highest it sent, and under them the last
// messages in and out. A sweep of one control keeps one line.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "../mp_audio/MasterpieceProcessor.h"

#include <deque>
#include <vector>

namespace mp::ui {

class MidiMonitorPanel : public juce::Component, private juce::Timer {
public:
  explicit MidiMonitorPanel(MasterpieceProcessor& p);
  ~MidiMonitorPanel() override;
  void resized() override;
  void paint(juce::Graphics& g) override;

  // A look at what came in since the last one: the timer's, and the tests'.
  void look();
  int controlCount() const { return static_cast<int>(controls_.size()); }
  juce::String controlText(int row) const;
  int lineCount() const { return static_cast<int>(lines_.size()); }
  juce::String lineText(int row) const;  // 0 is the newest
  void clear();

private:
  struct Control {
    MidiWatch::Event last;
    int value = 0, low = 0, high = 0, most = 127;
  };
  struct Line {
    MidiWatch::Event event;
    juce::String time;
    int count = 1;
  };
  struct Rows : juce::ListBoxModel {
    std::function<int()> count;
    std::function<void(int, juce::Graphics&, int, int)> draw;
    int getNumRows() override { return count(); }
    void paintListBoxItem(int row, juce::Graphics& g, int w, int h, bool) override { draw(row, g, w, h); }
  };
  void timerCallback() override;
  void take(const MidiWatch::Event& e);
  juce::String deviceOf(const MidiWatch::Event& e) const;

  MasterpieceProcessor& proc_;
  uint32_t next_ = 0;
  std::vector<Control> controls_;
  std::deque<Line> lines_;  // newest first
  Rows controlRows_, lineRows_;
  juce::ListBox controlList_, lineList_;
  juce::Label controlTitle_, lineTitle_;
  juce::ToggleButton pause_{TRANS("Pause")};
  juce::TextButton clear_{TRANS("Clear")};
};

class MidiMonitorWindow : public juce::DocumentWindow {
public:
  explicit MidiMonitorWindow(MasterpieceProcessor& p);
  void closeButtonPressed() override;
};

}  // namespace mp::ui
