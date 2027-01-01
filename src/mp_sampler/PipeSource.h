// Pipes that no recording holds.
//
// A pipe of the organ plays its recordings, and the engine reads them from
// memory. A pipe whose layer says `generated` has none: a source makes its
// sound, a block at a time, on the render thread the voice falls to. All the
// rest is the engine's own and the same for both kinds: the voice pool, the
// keys that hold a pipe, the wind, sway, drift and tremulants, the levels and
// the voicing, the swell boxes, the EQ and the outputs.
//
// This is all the engine knows of a source. With none set no layer is
// generated, and nothing here is ever called.
#pragma once

#include "../mp_core/OrganModel.h"

#include <cstdint>

namespace mp {

class PipeSource {
public:
  virtual ~PipeSource() = default;

  // The voice pool was made, or made again: `slots` voices at this rate, in
  // blocks of up to `maxFrames`. Nothing sounds meanwhile, and this may take
  // memory.
  virtual void prepare(double sampleRate, int slots, int maxFrames) = 0;

  // A generated pipe starts in a slot of the pool. Called on the audio thread
  // for every pipe of a chord, so it only notes down what to play: the work a
  // start takes can wait for the slot's first render. False when the source
  // has no such pipe, or no room for it; the pipe is then silent.
  virtual bool start(int slot, const Pipe& pipe, const PipeLayer& layer, uint64_t noteId) noexcept = 0;

  // The key let go: the pipe dies away on its own. `tailMs` is the voicing's
  // longest release for it, 0 for none.
  virtual void release(int slot, int tailMs) noexcept = 0;

  // The slot is wanted for another pipe, or everything stopped at once.
  virtual void drop(int slot) noexcept = 0;
  virtual void dropAll() noexcept = 0;

  // What the engine asks of the pipe for some frames: its pitch, as a factor
  // on its own, and its level, both in straight lines from one to the next.
  struct Block {
    double pitch = 1.0;
    double pitchGrow = 0.0;  // a frame
    float level = 1.0f;
    // level(frame) = level * max(0, 1 + swing * (from + frame * step))
    bool swings = false;
    float swing = 0.0f, from = 0.0f, step = 0.0f;

    float levelAt(int frame) const {
      if (!swings) return level;
      const float e = 1.0f + swing * (from + static_cast<float>(frame) * step);
      return e > 0.0f ? level * e : 0.0f;
    }
  };

  // The pipe's next frames, added to `sound`. On any render thread, a slot on
  // one thread at a time. False once the pipe has died away: the voice is free
  // again when place() has had these frames.
  virtual bool render(int slot, float* sound, int frames, const Block& block) noexcept = 0;

  // The same frames, filtered by the engine as the voicing and the wind ask.
  // The source adds them to `out`, which is a bus of the mixer (busOf()) from
  // frame `at` of its block on, or gives them to a room of that bus.
  virtual void place(int /*slot*/, const float* sound, float* const* out, int channels, int frames, int /*at*/, int /*bus*/) noexcept {
    for (int c = 0; c < channels; ++c)
      for (int i = 0; i < frames; ++i) out[c][i] += sound[i];
  }

  // A bus of the mixer: one of a pair of outputs' own.
  static constexpr int kBusesPerPair = 4096;
  static int busOf(int pair, int bus) { return (pair > 0 ? pair : 0) * kBusesPerPair + (bus > 0 ? bus : 0); }

  // The rooms the pipes stand in, if the source has any. Each belongs to a
  // bus, and the engine adds it there once that bus has its pipes: it passes
  // through the same swell box, EQ and output as they do, and rings on after
  // the last one. On the audio thread, while no voice is rendered.
  virtual int rooms() const noexcept { return 0; }
  // The bus of a room that sounds, -1 for one that is silent.
  virtual int roomBus(int /*room*/) const noexcept { return -1; }
  virtual void playRoom(int /*room*/, float* const* /*out*/, int /*channels*/, int /*frames*/) noexcept {}
};

}  // namespace mp
