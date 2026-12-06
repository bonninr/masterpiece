// SPDX-License-Identifier: GPL-3.0-only
// Window > Performance check (#1422): the check of PerformanceCheck.h run on
// the loaded organ, its table, a button to apply the best settings and one
// to copy the report.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "../mp_audio/MasterpieceProcessor.h"
#include "../mp_audio/PerformanceCheck.h"

#include <memory>
#include <vector>

namespace mp::ui {

// The check's rig: the processor. Keys go in as drawn keys pressed on
// screen, the counters are the status line's.
class ProcessorPerfRig final : public PerformanceCheck::Rig {
public:
  explicit ProcessorPerfRig(MasterpieceProcessor& p);
  PerfSetup save() override;
  void fullOrgan() override;
  void apply(const PerfSetup& s) override;
  int keyCount() const override { return static_cast<int>(keys_.size()); }
  void hold(int keys) override;
  int64_t lateBlocks() const override { return proc_.lateBlocksTotal(); }
  int voices() const override { return proc_.soundingVoices(); }
  int voiceLimit() const override { return proc_.voicePool(); }
  void restore() override;
  double speed() override { return processorSpeed(); }
  std::string heat() override;
  // An organ loaded under the check: its registration and keys forgotten,
  // the settings alone put back.
  void organChanged();
  // The options this computer offers.
  static std::vector<PerformanceCheck::Option> available();

  // At most this many keys: the drawn keys' queue holds 256 presses and
  // releases between two blocks.
  static constexpr int kMaxKeys = 120;

private:
  struct Key {
    Id keyboard = 0;
    int note = 0;
  };
  MasterpieceProcessor& proc_;
  std::vector<Key> keys_;
  int down_ = 0;
  bool saved_ = false;
  PerfSetup setup_;
  EngineSwitch engine_;
  bool autoVoices_ = false;
  std::vector<std::pair<Id, bool>> stops_, switches_;
};

// The report to copy: the computer, the organ, the table, the best setup.
juce::String perfCheckReport(const MasterpieceProcessor& p, const PerformanceCheck& c);
// Sets the best setup as the player's settings, saved.
void applyPerfSetup(MasterpieceProcessor& p, const PerfSetup& s);

class PerformanceCheckPanel : public juce::Component, private juce::Timer {
public:
  explicit PerformanceCheckPanel(MasterpieceProcessor& p);
  ~PerformanceCheckPanel() override;
  void resized() override;
  void paint(juce::Graphics& g) override;
  void startCheck();
  void stopCheck();
  bool checking() const { return check_ != nullptr && check_->running(); }

private:
  void timerCallback() override;
  void showResult();

  MasterpieceProcessor& proc_;
  ProcessorPerfRig rig_;
  std::unique_ptr<PerformanceCheck> check_;
  int loadsAtStart_ = 0;
  juce::Label intro_, status_;
  juce::TextButton start_, apply_, copy_;
  juce::TextEditor table_;
};

class PerformanceCheckWindow : public juce::DocumentWindow {
public:
  explicit PerformanceCheckWindow(MasterpieceProcessor& p);
  void closeButtonPressed() override;
};

}  // namespace mp::ui
