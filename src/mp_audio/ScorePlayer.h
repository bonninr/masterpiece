// Plays a score from the score panel through the organ.
//
// The panel turns each staff's notes into events on the channel of the
// manual the player gave that staff, and hands them over sorted. Each block,
// the events that fall in it are merged into the block's MIDI, at the same
// point as the recorder's playback, so a score drives exactly the path a live
// console does: couplers, the drawn keys and Panic all see it.
//
// Idle, process() is one atomic load. The message thread swaps the event list
// under a spin lock the audio thread only ever tries: a block that finds it
// held plays nothing new and carries on in the next.
#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace mp {

class ScorePlayer {
public:
  struct Event {
    double seconds = 0.0;
    // 1..16: a MIDI channel. 17..32: a direct slot, the keyboard named for it
    // in play(): a manual no channel reaches (#1319).
    uint8_t channel = 1;
    uint8_t note = 60;
    bool on = true;
  };
  // A stretch of the score the playing takes longer over than written, as
  // under a fermata: its time runs `times` slower there. The position keeps to
  // the score's own time, which the cursor and the marks go by.
  struct Hold {
    double from = 0.0, to = 0.0;  // seconds of the score
    double times = 2.0;
  };
  static constexpr int kFirstDirect = 17;
  static constexpr int kDirectSlots = 16;
  // A note for a direct slot's keyboard, handed to the processor each block.
  struct DirectNote {
    int keyboard = 0;
    uint8_t note = 60;
    bool on = true;
  };

  void prepare(double sampleRate);

  // Message thread. `events` sorted by time, note-offs before note-ons at the
  // same moment (orderEvents() does it). Starts at `fromSeconds`. `direct`
  // names the keyboard of each direct slot, channel 17 first. `holds` in
  // order, each past the end of the one before.
  void play(std::vector<Event> events, double fromSeconds, std::array<int, kDirectSlots> direct = {},
            std::vector<Hold> holds = {});
  // Stops; the keys it holds are let go in the next block.
  void stop();
  bool isPlaying() const { return playing_.load(std::memory_order_acquire); }
  // Where the playing is, in seconds of the score.
  double positionSeconds() const { return position_.load(std::memory_order_acquire); }
  // Length of the list handed to play(), in seconds.
  double lengthSeconds() const { return length_.load(std::memory_order_acquire); }

  // How fast the score plays against its own tempo marks: 1 as written, 0.5
  // at half speed (#1012). The marks still act: a ritardando slows the
  // playing as written, scaled by this. Any thread; heard from the next block.
  static constexpr double kMinSpeed = 0.25, kMaxSpeed = 4.0;
  void setSpeed(double speed) {
    speed_.store(std::clamp(speed, kMinSpeed, kMaxSpeed), std::memory_order_relaxed);
  }
  double speed() const { return speed_.load(std::memory_order_relaxed); }

  // Sorts as play() wants: by time, note-offs first at the same moment, so a
  // repeated note sounds again.
  static void orderEvents(std::vector<Event>& events);

  // Audio thread, once per block, after the recorder.
  void process(juce::MidiBuffer& midi, int numSamples);
  // Audio thread, right after process(): the block's notes for direct slots,
  // in order; the list is empty afterwards.
  template <typename F>
  void takeDirect(F&& play) {
    for (int i = 0; i < directCount_; ++i) play(direct_[static_cast<size_t>(i)]);
    directCount_ = 0;
  }

private:
  void releaseHeld(juce::MidiBuffer& midi);
  // A note on a channel or a direct slot; false when the block's direct list
  // is full, and the event waits for the next block.
  bool send(juce::MidiBuffer& midi, int channel, int note, bool on, int offset);

  juce::SpinLock lock_;
  // Guarded by lock_.
  std::vector<Event> events_;
  std::vector<Hold> holds_;
  std::array<int, kDirectSlots> slots_{};
  // Audio thread: the block's direct notes, taken by the processor. Room for
  // every direct key at once, so a release always fits in one block.
  std::array<DirectNote, kDirectSlots * 128> direct_{};
  int directCount_ = 0;
  double startAt_ = 0.0;
  bool restart_ = false;
  bool stopRequested_ = false;

  // Audio thread only.
  double sampleRate_ = 48000.0;
  // Where the playing is, in samples of the score as written: a block moves
  // it on by its length times the speed. Whole numbers at speed 1.
  double pos_ = 0.0;
  std::atomic<double> speed_{1.0};
  size_t index_ = 0;
  size_t hold_ = 0;  // the first hold whose end is still to come
  // How many of the playing's notes hold each key, by channel and note: two
  // staves given the same manual share keys, and a key goes up only when the
  // last of them lets go.
  std::array<uint8_t, (16 + kDirectSlots) * 128> held_{};
  int heldCount_ = 0;

  std::atomic<bool> active_{false};   // the audio thread has work: playing or releasing
  std::atomic<bool> playing_{false};  // what the panel shows
  std::atomic<double> position_{0.0};
  std::atomic<double> length_{0.0};
};

} // namespace mp
