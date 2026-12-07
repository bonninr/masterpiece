// Live pipes inside Masterpiece's voice engine.
//
// Mastersynth builds Masterpiece's VoiceEngine.cpp from a copy with five calls
// added (cmake/EngineOverlay.cmake); everything those calls do lives here.
// A pipe of the live organ (setOrgan) starts, releases and renders through a
// ms::PipeVoice held per voice slot, and every other pipe plays its samples
// as in Masterpiece. The engine's own wind, tremulant, levels, voicing,
// enclosures, shelves and mixer act on a live pipe as on a sampled one.
//
// Real-time rules: prepare() and setOrgan() run with the audio stopped and
// own all memory; started(), released(), isLive() and render() run on the
// audio threads, one slot on one thread at a time, and neither allocate nor lock.
#pragma once

#include <memory>
#include <unordered_map>

#include "PipeVoice.h"

namespace mp {
struct Voice;
}

namespace mastersynth::live {

// The organ's live pipes, by Masterpiece pipe id.
struct Organ {
  struct Pipe {
    ms::PipeParams params;
    float norm = 1.0f;  // brings the pipe's sustain to -20 dBFS rms at unit gain
  };
  std::unordered_map<int, Pipe> pipes;
};

// Makes the pipe parameters ready and sets `norm` for each.
void normalise(Organ& organ);
// The organ the engines start live pipes from; null for none.
void setOrgan(std::shared_ptr<const Organ> organ);

// ---- called from the engine (VoiceEngine.cpp, through the overlay) ----
void prepare(const void* engine, double sampleRate, int slots);
void started(const void* engine, int slot, mp::Voice& v, int pipeId, double ratio, unsigned long long noteId);
bool released(const void* engine, int slot);
bool isLive(const void* engine, int slot);
// Adds the pipe to out at `gain`, its pitch `pitch` (the voice's ratio and the
// wind's), and the tremulant's ramps as the engine computed them for the
// block. False once the pipe has died away.
bool render(const void* engine, int slot, float* const* out, int channels, int frames, float gain, double pitch,
            bool tremMoving, float tremPhase, float ampDepth, float ampStep, double tremRatio, double tremRatioStep);

}  // namespace mastersynth::live
