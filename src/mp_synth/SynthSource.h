// The synthetic pipes, as the voice engine sees them: a PipeSource that plays
// PipeVoices.
//
// The engine's pool may hold tens of thousands of slots; this source keeps a
// smaller pool of its own, made only once an organ has synthetic pipes, and
// each slot that plays one borrows a voice from it.
//
// A pipe's figures come from a table the message thread replaces whole. A
// voice that sounds takes the new figures up as it plays, so the sound editor
// is heard on a key held down.
#pragma once

#include "PipeVoice.h"
#include "Room.h"

#include "../mp_sampler/PipeSource.h"

#include <array>
#include <atomic>
#include <memory>
#include <vector>

namespace mp::synth {

// A pipe as it is to sound.
struct VoicedPipe {
  PipeParams params;
  float gain = 0.0f;    // on the figures as they stand
  float reverb = 0.0f;  // how much of what is heard is the room: 0 to 1
};

// The pipes of one rank, in the order of their keys. Their ids run on from
// `firstPipe`, one a key.
struct VoicedRank {
  Id firstPipe = 0;
  std::vector<VoicedPipe> pipes;
};

class SynthSource final : public PipeSource {
public:
  static constexpr int kVoices = 4096;
  // Each rank's pipe ids lie in a stretch of 128 of its own.
  static constexpr int kIdsPerRank = 128;
  // Rooms, one a bus with synthetic pipes. Where there are more buses, the
  // others share the church of their outputs, and their pipes stand in the
  // middle.
  static constexpr int kRooms = 6;
  static constexpr float kWidest = 0.95f;

  SynthSource();
  ~SynthSource() override;

  // ---- the message thread ----
  // The organ's synthetic pipes. The engine stands still meanwhile, and
  // nothing sounds.
  void setRanks(std::vector<VoicedRank> ranks);
  // New figures for the pipes there are, while they play. Ranks and pipes stay
  // the same ones, in the same order.
  void revoice(std::vector<VoicedRank> ranks);
  bool empty() const { return firstIds_.empty(); }
  // How long the rooms ring, in seconds; heard at once, on what sounds too.
  void setReverbSeconds(double seconds);
  double reverbSeconds() const { return reverbSeconds_; }
  // How wide the pipes and their church are heard: 0 in the middle, 1 all
  // around. At once too.
  void setWidth(float width);
  // Synthetic pipes sounding now.
  int sounding() const;

  // ---- PipeSource ----
  void prepare(double sampleRate, int slots, int maxFrames) override;
  bool start(int slot, const Pipe& pipe, const PipeLayer& layer, uint64_t noteId) noexcept override;
  void release(int slot, int tailMs) noexcept override;
  void drop(int slot) noexcept override;
  void dropAll() noexcept override;
  bool render(int slot, float* sound, int frames, const Block& block) noexcept override;
  void place(int slot, const float* sound, float* const* out, int channels, int frames, int at, int bus) noexcept override;
  int rooms() const noexcept override { return static_cast<int>(rooms_.size()); }
  int roomBus(int room) const noexcept override { return rooms_[static_cast<size_t>(room)]->bus(); }
  void playRoom(int room, float* const* out, int channels, int frames) noexcept override {
    rooms_[static_cast<size_t>(room)]->play(out, channels, frames);
  }

private:
  struct Table {
    std::vector<VoicedPipe> pipes;  // every rank's, one after another
  };
  struct Rank {
    Id firstId = 0;
    int32_t first = 0;  // in the table
    int32_t count = 0;
  };
  // What is heard of a pipe itself, and what the church gets of it.
  struct Gains {
    float direct = 0.0f, church = 0.0f;
    bool operator==(const Gains&) const = default;
  };
  struct Voice {
    PipeVoice pipe;
    int32_t at = 0;        // its pipe in the table
    uint32_t version = 0;  // of the table it plays from
    uint32_t seed = 0;
    Gains now, next;    // it plays from the one to the other in a block
    float tail = 0.0f;  // seconds
    bool begun = false, released = false, over = false;
  };

  static std::unique_ptr<Table> tableOf(std::vector<VoicedRank>& ranks);
  void allocate();
  // Takes the voice's figures from the table of now.
  void takeFigures(Voice& v) noexcept;
  void giveBack(int slot) noexcept;

  void makeRooms();
  Room* roomOn(int bus) noexcept;

  double rate_ = 48000.0;
  int slots_ = 0, maxFrames_ = 0;
  WindNoise wind_;
  double reverbSeconds_ = 3.0;
  float width_ = 0.0f;
  RoomResponse response_;
  double responseSeconds_ = 0.0, responseRate_ = 0.0;
  std::vector<std::unique_ptr<Room>> rooms_;
  std::atomic<bool> settling_{false};  // a thread is taking a room for a bus

  // Sorted by id, for the pipe a start names.
  std::vector<Id> firstIds_;
  std::vector<Rank> ranks_;

  // The table, and how many threads are reading it: one let go is freed once
  // no reader is left.
  std::unique_ptr<Table> own_;
  std::atomic<const Table*> table_{nullptr};
  std::atomic<uint32_t> version_{0};
  std::atomic<int> readers_{0};

  std::vector<Voice> voices_;
  std::vector<int32_t> voiceOf_;  // by slot; -1 for none
  // One bit a voice, set while it is free. The audio thread takes them, any
  // render thread gives them back.
  std::array<std::atomic<uint64_t>, kVoices / 64> free_{};
  size_t lookFrom_ = 0;
};

}  // namespace mp::synth
