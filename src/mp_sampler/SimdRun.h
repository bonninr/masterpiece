// The engine's inner loop for the frames where nothing happens but playing.
//
// Most of a voice's life is a straight run: the key is held, the cursor is
// well inside the resident sample and short of the loop end, no crossfade is
// running and no tremulant is moving the pitch. For those frames the engine
// only interpolates and mixes, and that is the part a CPU's vector unit can
// do several frames at a time. Everything else -- loop wraps, crossfades,
// release fades, streamed tails, the tremulant -- stays on the ordinary
// per-frame path, which is also the whole engine on a CPU without them.
//
// The vector code gives the same answer as the per-frame reader: positions
// advance one frame at a time exactly as there, and the interpolation uses
// the same operations in the same order, without fused multiply-adds. So the
// choice changes the speed and not the sound.
//
// JUCE-free, like the rest of mp_sampler.
#pragma once

#include <vector>
#include <cstdint>

namespace mp {

struct Pcm24;
struct Pcm20;

namespace simd {

enum class Isa {
  None,  // the per-frame path only
  Sse2,  // every x86-64 processor: four frames at a time, for those without AVX2
  Avx2,  // x86-64 with AVX2, checked when the program starts
  Neon,  // ARM: always present on 64-bit, and required by the 32-bit build
};

// What this machine offers, unless MASTERPIECE_SIMD=0 is set in the
// environment, which forces the per-frame path for comparison.
Isa detect();
const char* isaName(Isa isa);
// Every unit this machine can run, whatever detect() would choose: what the
// equivalence test compares against the per-frame path.
std::vector<Isa> available();

// The frames the vector code needs on either side of a tap: a run may use
// the positions from 1 to resident - kRunMargin.
constexpr int64_t kRunMargin = 4;

// Render `frames` frames starting at out[..][start], reading from the
// resident storage at `cursor` and stepping by `ratio`, each output added at
// `env`. Returns the cursor after the run. The caller guarantees every
// position in the run satisfies base + 1 <= pos < base + held - kRunMargin,
// where `held` is the frames `data` holds. Channel
// counts above two fall back to the per-frame path on NEON; the caller asks
// runSupports() first.
//
// `linear` reads every interpolated frame with two taps, x0 + t * (x1 - x0),
// in place of four-point Hermite; a run at exactly the recorded pitch is a
// plain copy either way.
//
// `base` is the frame `data` starts at. It is zero for a sample held whole;
// a coded sample is read from the blocks a voice has decoded, and those
// start further in. The cursor stays the position in the whole sample, so a
// coded sample sums its positions exactly as the same sample held as PCM.
bool runSupports(Isa isa, int bufChannels);
double renderRun(Isa isa, const float* data, int bufChannels, double cursor, double ratio,
                 float env, float* const* out, int numChannels, int start, int frames,
                 int64_t base = 0, bool linear = false);
double renderRun(Isa isa, const int16_t* data, int bufChannels, double cursor, double ratio,
                 float env, float* const* out, int numChannels, int start, int frames,
                 int64_t base = 0, bool linear = false);
double renderRun(Isa isa, const Pcm24* data, int bufChannels, double cursor, double ratio,
                 float env, float* const* out, int numChannels, int start, int frames,
                 int64_t base = 0, bool linear = false);
double renderRun(Isa isa, const Pcm20* data, int bufChannels, double cursor, double ratio,
                 float env, float* const* out, int numChannels, int start, int frames,
                 int64_t base = 0, bool linear = false);

// The same run with the step and the level given for every frame, for a voice
// a tremulant is moving: ratios[j] is how far the cursor moves after frame j,
// envs[j] the level frame j is added at. Both hold `frames` entries. The
// positions are summed a frame at a time, as above, so the caller can sum the
// same steps and know where every frame reads.
double renderRunPerFrame(Isa isa, const float* data, int bufChannels, double cursor,
                         const double* ratios, const float* envs, float* const* out,
                         int numChannels, int start, int frames, int64_t base = 0, bool linear = false);
double renderRunPerFrame(Isa isa, const int16_t* data, int bufChannels, double cursor,
                         const double* ratios, const float* envs, float* const* out,
                         int numChannels, int start, int frames, int64_t base = 0, bool linear = false);
double renderRunPerFrame(Isa isa, const Pcm24* data, int bufChannels, double cursor,
                         const double* ratios, const float* envs, float* const* out,
                         int numChannels, int start, int frames, int64_t base = 0, bool linear = false);
double renderRunPerFrame(Isa isa, const Pcm20* data, int bufChannels, double cursor,
                         const double* ratios, const float* envs, float* const* out,
                         int numChannels, int start, int frames, int64_t base = 0, bool linear = false);

// One step for the whole run and a level for every frame: a voice whose level
// moves across the block -- the wind, a fader, an attack's emphasis -- at a
// pitch that does not. The positions are cursor + j * ratio summed a frame at
// a time, as renderRun's.
double renderRunLevels(Isa isa, const float* data, int bufChannels, double cursor, double ratio,
                       const float* envs, float* const* out, int numChannels, int start,
                       int frames, int64_t base = 0, bool linear = false);
double renderRunLevels(Isa isa, const int16_t* data, int bufChannels, double cursor, double ratio,
                       const float* envs, float* const* out, int numChannels, int start,
                       int frames, int64_t base = 0, bool linear = false);
double renderRunLevels(Isa isa, const Pcm24* data, int bufChannels, double cursor, double ratio,
                       const float* envs, float* const* out, int numChannels, int start,
                       int frames, int64_t base = 0, bool linear = false);
double renderRunLevels(Isa isa, const Pcm20* data, int bufChannels, double cursor, double ratio,
                       const float* envs, float* const* out, int numChannels, int start,
                       int frames, int64_t base = 0, bool linear = false);

// The grid a voice's step and position are kept on, 2^-28 of a frame: sums on
// it are exact, which is what lets a run make its positions all at once
// (SimdRun.cpp, exactRun). A step moves by under 4e-9 of itself, a hundred
// thousandth of a cent.
inline double onGrid(double x) {
  constexpr double kGrid = 268435456.0;
  return x > 0.0 && x < 16777216.0 ? static_cast<double>(static_cast<int64_t>(x * kGrid + 0.5)) / kGrid : x;
}

// Whether `frames` steps of `ratio` from `cursor` are exact: both on the
// grid and every position under 2^24 frames. cursor + j * ratio is then the
// number the per-frame reader reaches by adding the step j times.
inline bool gridExact(double cursor, double ratio, int frames) {
  constexpr double kGrid = 268435456.0;
  const double c = cursor * kGrid, r = ratio * kGrid;
  return ratio > 0.0 && cursor >= 0.0 && cursor < 16777216.0 && ratio < 16777216.0 && c == static_cast<double>(static_cast<int64_t>(c)) &&
         r == static_cast<double>(static_cast<int64_t>(r)) &&
         cursor + static_cast<double>(frames + 8) * ratio < 16777216.0;
}

}  // namespace simd
}  // namespace mp
