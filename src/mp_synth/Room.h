// The church the synthetic pipes stand in.
//
// A synthetic pipe is dry, and most sample sets were recorded with the room
// around them. Each pipe sends a share of its sound into a generated room:
// noise that dies away band by band, as a large church does, convolved by the
// program's own engine.
//
// There is a room for each of the mixer's buses that has such pipes, so that
// the swell box, the EQ and the output of the pipes are those of their room.
// The pipes of a bus are rendered by many threads, in any order, and each adds
// to the room's sums of the block. The room plays once they are all in it, on
// the audio thread, and goes on until it is silent.
#pragma once

#include "../mp_audio/PartitionedConvolver.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace mp::synth {

// A room of `seconds` (the time to fall 60 dB in the middle of the keyboard),
// two channels that have nothing in common. A steady tone comes out of it as
// loud as it went in.
struct RoomResponse {
  std::vector<float> left, right;
  static RoomResponse make(double seconds, double rate);
};

// The two sides of a recording, made from one sound.
//
// In the samples of twelve of fifteen organs the left and the right of a pipe
// have little in common: every harmonic is louder on one side or the other, 5
// dB off the middle as often as not, and out of step. The place of the pipe
// hardly shows. One set by its level between two speakers would stand among
// them like a point.
//
// So the sound starts as the middle of the two sides, with no difference
// between them. Six times one is turned into the other a little, now this way,
// now that, and the difference is held back a few milliseconds in between. What
// a harmonic loses on one side it gains on the other, so a stop stays as even
// as it was voiced. The bass stays in the middle, and nothing comes late.
class Widener {
public:
  static constexpr int kSteps = 6;
  static constexpr double kSeconds = 0.0139;  // to its last echo

  // The message thread, while nothing sounds.
  void prepare(double rate);
  // The audio thread: `middle` holds the sound, `side` nothing. After it their
  // sum is the left and their difference the right. `likeness` is how much the
  // sides have in common above the bass: 1 all of it, 0 nothing. A new one
  // comes in over the block.
  void play(float* middle, float* side, int frames, float likeness) noexcept;
  void reset() noexcept;

private:
  float made_ = -1.0f;             // the likeness the turn below is for
  float cos_ = 1.0f, sin_ = 0.0f;  // of one step's turn
  std::array<std::vector<float>, kSteps> held_;
  std::array<size_t, kSteps> at_{};
};

class Room {
public:
  Room();
  ~Room();
  Room(const Room&) = delete;
  Room& operator=(const Room&) = delete;

  // ---- the message thread ----
  // For blocks of up to `frames`; nothing sounds meanwhile.
  void prepare(double rate, int frames);
  // A room to play from the next block on.
  void set(const RoomResponse& response);
  // What the two sides have in common, of the pipes and of the church: 1 all
  // of it, 0 nothing.
  void setLikeness(float likeness) noexcept { likeness_.store(likeness, std::memory_order_relaxed); }

  // ---- the render threads ----
  // The bus it belongs to, -1 while it is silent and free.
  int bus() const noexcept { return bus_.load(std::memory_order_acquire); }
  void settle(int bus) noexcept { bus_.store(bus, std::memory_order_release); }
  // A part of the block's sums: what is heard of the pipes themselves, and what
  // the church gets of them. In whole numbers, so that they come out the same
  // whichever thread adds first.
  struct Lane {
    std::atomic<bool> busy{false};
    int filled = 0;  // frames in it
    std::vector<int32_t> direct, church;
  };
  // A sample of 1 in them: enough for a sum 54 dB over full scale.
  static constexpr float kOne = 4194304.0f;
  // One to add to, up to frame `to` of the block. Null for a block longer than
  // the room was made for.
  Lane* open(int to) noexcept;
  static void close(Lane* lane) noexcept {
    if (lane != nullptr) lane->busy.store(false, std::memory_order_release);
  }

  // ---- the audio thread, with no pipe being rendered ----
  // The pipes of the block and their room. Every other bus has the two sides
  // changed over.
  void play(float* const* out, int channels, int frames) noexcept;
  // Silence at once.
  void reset() noexcept;

private:
  static constexpr int64_t kLongAgo = int64_t{1} << 40;

  void take() noexcept;
  // One of the lanes' sums, all of them together. False for silence.
  bool gather(std::vector<int32_t> Lane::*sum, int frames, float* into) noexcept;
  void playChurch(int frames, float likeness) noexcept;

  int frames_ = 0;
  std::atomic<float> likeness_{1.0f};
  Widener widener_;
  // A render thread holds one for as long as it renders a pipe.
  std::array<Lane, 16> lanes_;
  std::atomic<int> bus_{-1};

  std::unique_ptr<PartitionedConvolver> now_, before_;
  int fade_ = 0;  // frames left of the change from `before_`
  float alike_ = -1.0f;  // the likeness the church last played with
  // Frames since the last sound of the pipes, and since the last that went into
  // the church.
  int64_t directQuiet_ = kLongAgo, churchQuiet_ = kLongAgo;
  int64_t widenerFrames_ = 0;
  std::vector<int32_t> sum_;
  std::vector<float> middle_, side_, left_, right_, oldLeft_, oldRight_;

  // The next room, handed over; and the one it replaced, handed back.
  std::atomic<PartitionedConvolver*> next_{nullptr}, done_{nullptr};
};

}  // namespace mp::synth
