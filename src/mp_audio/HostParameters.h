// The parameters a plugin host automates and recalls (#1465): a fixed pool,
// the same on every organ, each slot renamed after what it reaches on the
// organ loaded.
//
// - Registration: 256 on/off slots, the stops, couplers and tremulants a
//   combination holds, in the order the combinations list them.
// - Swells: 8 continuous slots, the shoes of the organ's boxes, and one for
//   the crescendo.
// - Pistons: generals 1 to 64, pressed when a slot goes from off to on, and
//   the general cancel.
// - Ranks: level, pan and tuning for 200 ranks, in id order.
// - Outputs: the level of 16 output pairs.
// - Transpose and the room's level.
//
// A slot's id never changes, so a host project recalls by slot. A slot with
// nothing behind it on this organ is named "unused" and does nothing.
//
// The host sets a value from any thread; it is kept and marked, and nothing
// else happens until the block ends. A block with marked slots hands them to
// the message thread, which applies them all at once through the processor's
// own setters, as the window does. A slot the host leaves alone costs nothing.
// The other way, a timer brings the slots in line with the organ, so a stop
// drawn on the console or recalled by a piston reaches the host too.
//
// Settings that rebuild the organ (sample format, storage, loading) are not
// here.
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "../mp_core/OrganModel.h"

#include <atomic>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace mp {

class MasterpieceProcessor;

class HostParameters final : private juce::Timer, private juce::AsyncUpdater {
public:
  static constexpr int kRegistration = 256;
  static constexpr int kSwells = 8;
  static constexpr int kGenerals = 64;
  static constexpr int kRanks = 200;
  static constexpr int kPairs = 16;

  enum class Kind { Switch, Swell, Crescendo, General, Cancel, RankLevel, RankPan, RankTuning, PairLevel,
                    Transpose, Reverb };

  class Parameter;

  // Adds the pool to `proc`, after the parameters it already has.
  explicit HostParameters(MasterpieceProcessor& proc);
  ~HostParameters() override;

  int size() const { return static_cast<int>(slots_.size()); }
  Parameter& parameter(int slot) { return *slots_[static_cast<size_t>(slot)]->param; }
  // -1 for an id that is not in the pool.
  int slotOf(const juce::String& id) const;

  // Each block, on the audio thread: one load of a flag when no slot moved.
  void onBlock() {
    if (anyDirty_.load(std::memory_order_acquire)) triggerAsyncUpdate();
  }

  // The values the host project keeps, and back: the registration and the
  // levels, by slot id. Read back before the organ is in, they wait for it,
  // and with `organ`, the project's, still `awaited` they alone are kept: the
  // console shows another one, or none.
  void saveState(juce::XmlElement& state, const juce::File& organ, bool awaited) const;
  void restoreState(const juce::XmlElement& state, const juce::File& organ);

  // Message thread. What the timer does: names the slots after a new organ,
  // applies what the host set, then reads the organ back into the slots.
  void update();

private:
  struct Slot {
    Parameter* param = nullptr;  // owned by the processor
    Kind kind = Kind::Switch;
    int number = 0;              // the slot's place in its kind, from 0
    // What it reaches on the organ loaded; `bound` false for none.
    bool bound = false;
    Id id = 0;                   // a stop, switch, control or rank
    bool stop = false;           // a registration slot's element is a stop
    int index = -1;              // a live level's index
    int low = 0, high = 127;     // a control's travel
    bool pressed = false;        // a piston's last value, for its edges
    std::atomic<bool> dirty{false};
  };

  void timerCallback() override { update(); }
  void handleAsyncUpdate() override { update(); }
  void markDirty(int slot);
  void bind();
  void applyDirty();
  void applyPending();
  void readOrgan();
  // A level slot's fader on the organ.
  int levelOf(const Slot& s) const;
  void setLevel(const Slot& s, int value);
  // The organ's value for a slot, 0 to 1; nothing for a piston.
  std::optional<float> organValue(const Slot& s) const;

  MasterpieceProcessor& proc_;
  std::vector<std::unique_ptr<Slot>> slots_;
  std::map<juce::String, int> byId_;
  std::atomic<bool> anyDirty_{false};
  int boundFor_ = -1;  // organLoads() the names are for
  // And how many outputs and generals there were: both change with the organ open.
  int boundPairs_ = -1, boundGenerals_ = -1;
  struct Pending {
    juce::File organ;
    int loads = 0;                // organLoads() when they were read
    std::map<int, float> values;  // slot -> value
    bool aside = false;           // its organ could not be read
  };
  std::optional<Pending> pending_;
  juce::CriticalSection pendingLock_;  // restoreState comes from any thread

  friend class Parameter;
  JUCE_DECLARE_NON_COPYABLE(HostParameters)
};

class HostParameters::Parameter final : public juce::AudioProcessorParameterWithID {
public:
  Parameter(HostParameters& owner, int slot, const juce::String& id, Kind kind, float defaultValue);

  float getValue() const override { return value_.load(std::memory_order_relaxed); }
  void setValue(float v) override;
  float getDefaultValue() const override { return default_; }
  juce::String getName(int maximumLength) const override;
  juce::String getLabel() const override { return {}; }
  juce::String getText(float value, int maximumLength) const override;
  float getValueForText(const juce::String& text) const override;
  int getNumSteps() const override;
  bool isDiscrete() const override;
  bool isBoolean() const override;

  Kind kind() const { return kind_; }
  void rename(const juce::String& name);
  // The organ's value, shown to the host without being applied back.
  void show(float v);
  // Kept without marking it for the organ: a restored value waiting for it.
  void hold(float v) { value_.store(v, std::memory_order_relaxed); }

private:
  HostParameters& owner_;
  const int slot_;
  const Kind kind_;
  const float default_;
  std::atomic<float> value_;
  mutable juce::SpinLock nameLock_;
  juce::String name_{"unused"};
};

}  // namespace mp
