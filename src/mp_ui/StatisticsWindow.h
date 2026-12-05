// SPDX-License-Identifier: GPL-3.0-only
// Live statistics (#1421): the computer and the audio engine while the organ
// plays. Each core's load, the render threads' busy share, the block times
// against the time a block may take, the voices by phase, the memory of the
// samples, the program and the computer. The engine counts only while this
// window shows; closed, it costs nothing.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "../mp_audio/MasterpieceProcessor.h"
#include "../mp_audio/SystemStats.h"

#include <array>
#include <vector>

namespace mp::ui {

class StatisticsPanel : public juce::Component, private juce::Timer {
public:
  explicit StatisticsPanel(MasterpieceProcessor& p);
  ~StatisticsPanel() override;
  void paint(juce::Graphics& g) override;

private:
  void timerCallback() override;
  void follow(bool on);

  MasterpieceProcessor& proc_;
  bool on_ = false;
  // The readings before, for the change since; and the blocks since opening.
  SystemStats system_;
  MasterpieceProcessor::LiveReading engine_;
  juce::int64 at_ = 0;
  std::array<int64_t, kLoadBuckets> sinceOpen_{};
  std::array<int64_t, kLoadBuckets> base_{};
  // What is drawn.
  std::vector<float> cores_;
  std::vector<float> workers_;
  std::array<int64_t, kLoadBuckets> recent_{};
  MasterpieceProcessor::LiveReading shown_;
  SystemStats memory_;
};

class StatisticsWindow : public juce::DocumentWindow {
public:
  explicit StatisticsWindow(MasterpieceProcessor& p);
  void closeButtonPressed() override;
};

}  // namespace mp::ui
