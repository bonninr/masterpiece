// SPDX-License-Identifier: GPL-3.0-only
// Window > Performance check (#1422): the check of PerformanceCheck.h run on
// the loaded organ, its table, a button to apply the best settings and one
// to copy the report.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "../mp_audio/MasterpieceProcessor.h"
#include "../mp_audio/PerformanceCheck.h"
#include "../mp_audio/SystemConditions.h"
#include <juce_audio_devices/juce_audio_devices.h>

#include <memory>
#include <set>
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
  int stopCount() const override { return static_cast<int>(order_.size()); }
  void drawStops(int n) override;
  int64_t lateBlocks() const override { return proc_.lateBlocksTotal() + (extraLate_ ? extraLate_() : 0); }
  // Late blocks counted elsewhere as well: the sound card's own (#1685).
  void addLateSource(std::function<int64_t()> f) { extraLate_ = std::move(f); }
  int voices() const override { return proc_.soundingVoices(); }
  // The pool the check runs with: lifted past the player's limit
  // (fullOrgan), as far as the memory free allows.
  int voiceLimit() const override { return std::min(proc_.voicePool(), proc_.voiceEngine().poolSize()); }
  void restore() override;
  double speed() override { return processorSpeed(); }
  std::string heat() override;
  int logicalProcessors() const override { return MasterpieceProcessor::usableProcessors(); }
  int threadsNow() const override { return proc_.renderThreadCount(); }
  // An organ loaded under the check: its registration and keys forgotten,
  // the settings alone put back.
  void organChanged();
  // The options this computer offers, the likeliest gain for its system
  // first, so a check stopped early has measured those. `firstStart`: the
  // wizard's check, which leaves the effects as they are.
  static std::vector<PerformanceCheck::Option> available(bool firstStart = false);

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
  // Each stop as the player left it: its knob out, and whether it spoke.
  struct StopThen { Id id = 0; bool out = false; bool speaking = false; };
  std::vector<StopThen> stops_;
  std::vector<std::pair<Id, bool>> switches_;
  // The stops drawStops() draws, a division's at a time in turn: the first
  // few stops sound on every manual, as the chord does.
  std::vector<Id> order_;
  std::function<int64_t()> extraLate_;
};

// The switches a stop waits on besides its own knob, among `candidates`:
// ventils, Anches, a blower (#1581). Each gates two stops or more through the
// organ's wiring; tremulants stay out.
std::vector<Id> stopGateSwitches(const OrganModel& model, const std::set<Id>& candidates);

// The report to copy: the computer, the organ, the table, the best setup.
juce::String perfCheckReport(const MasterpieceProcessor& p, const PerformanceCheck& c);
// Sets the best setup as the player's settings, saved. `effects`: the bypass
// of the effects too, which is the organ's.
void applyPerfSetup(MasterpieceProcessor& p, const PerfSetup& s, bool effects = true);
// The voices the best run sounded, as the player's polyphony limit, saved:
// the limit the computer reached when a late block ended it, and never
// lower than the limit already set when the chord ran out of keys first.
// The limit set, or 0 when it stays as it was.
int applyPerfVoices(MasterpieceProcessor& p, const PerformanceCheck::Run& best);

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
  // A check under way ends: the registration and the settings are back.
  void stop();
  void closeButtonPressed() override;
};

// The first-start check (#1422): the bench organ (TestSound.h) generated and
// loaded in an engine of its own, which renders in the sound card's own calls
// at zero volume (#1685), or at the device's pace on a thread of its own when
// the player turns that off or no card plays; the check plays it, and the best setup goes to the
// player's engine, at the end or when stopped, the best so far. The player's
// organ, registration and keys stay as they are, and any organ can be
// loaded, whatever its definition says of its keys.
// The program's audio devices: set by the standalone program, none in a
// plugin, where the host owns the device. The automatic setup never changes
// them.
void setAudioDevices(juce::AudioDeviceManager* devices);
juce::AudioDeviceManager* audioDevices();

// Automatic setup: the engine settings that give the most voices, measured
// on a generated organ at the pace of the device. Silent throughout. The
// driver, the device and the buffer stay as the player set them: trying
// them changed sound drivers under the player and caused problems.
class BenchCheck : private juce::Timer {
public:
  explicit BenchCheck(MasterpieceProcessor& player);
  ~BenchCheck() override;
  void start();
  // Stopped: the best measured so far applied.
  void stop();
  bool running() const { return phase_ != Phase::Idle && phase_ != Phase::Done; }
  // Each change of what it does, in words, on the message thread.
  std::function<void(const juce::String&)> onStatus;
  std::function<void()> onDone;
  // The conditions, whenever they change: a warning when other programs keep
  // the processor busy or it runs hot, else how busy and warm it was.
  std::function<void(const juce::String& text, bool warning)> onConditions;
  const PerformanceCheck* check() const { return check_.get(); }
  MasterpieceProcessor* bench() const { return bench_.get(); }
  // How far it is, 0 to 1, and the seconds left; -1 while it prepares or
  // once it is done.
  double progress() const { return progress_; }
  int secondsLeft() const { return secondsLeft_; }
  // Whether the check changed the engine settings, and
  // putting back what was there before it started.
  bool changed() const { return changed_; }
  void restorePrevious();
  // Whether the run under way plays through the sound card.
  bool throughCard() const { return card_ != nullptr; }
  bool smallOrganForTest = false;

private:
  // Waiting: for an organ that loads into the player's engine.
  enum class Phase { Idle, Preparing, Waiting, Measuring, Done };
  void estimate(int64_t nowMs);
  void launch();
  void sampleConditions();
  void timerCallback() override;
  void prepared(const juce::File& organ, const juce::String& error);
  void measure();
  void endMeasuring();
  void removeBench();
  void finish();
  void say(const juce::String& s) { if (onStatus) onStatus(s); }

  MasterpieceProcessor& player_;
  Phase phase_ = Phase::Idle;
  juce::File folder_;  // the bench organ's
  std::unique_ptr<MasterpieceProcessor> bench_;
  std::unique_ptr<ProcessorPerfRig> rig_;
  std::unique_ptr<PerformanceCheck> check_;
  std::unique_ptr<juce::Thread> preparer_, pacer_;
  std::unique_ptr<juce::AudioIODeviceCallback> card_;
  void detachCard();
  std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
  std::atomic<bool> cancelled_{false};
  std::vector<int64_t> runMs_;
  int64_t measureStartMs_ = 0, runStartMs_ = 0;
  double progress_ = 0.0;
  int secondsLeft_ = -1;
  ProcessorBusy busy_;
  int busyPercent_ = -1;
  double hottest_ = -1.0;
  bool macHot_ = false;
  int64_t lastHeatMs_ = 0;
  PerfSetup previous_;
  int previousPolyphony_ = 0;
  bool changed_ = false;
};

// A small window for the first-start check: what it does, and Stop.
class BenchCheckWindow : public juce::DocumentWindow {
public:
  explicit BenchCheckWindow(MasterpieceProcessor& p);
  ~BenchCheckWindow() override;
  void start();
  void closeButtonPressed() override;
  bool running() const;
};

}  // namespace mp::ui
