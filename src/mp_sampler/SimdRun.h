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
#include <cmath>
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
// Whether the 256-bit float instructions can be used: AVX, with AVX2 or without
// it, where detect() does not ask for less.
bool avxPresent();
// to[k] = base * max(0, 1 + depth * (phase + (first + k) * step)) * scale: the
// level of `n` frames of a voice from the block's frame `first` on.
void fillLevels(Isa isa, float base, float depth, float phase, float step, int first, int n, float scale, float* to);
// Every unit this machine can run, whatever detect() would choose: what the
// equivalence test compares against the per-frame path.
std::vector<Isa> available();

// How many frames of the sample a frame between two of them is made from: two
// on either side, or four. What four add to a voice whose pitch moves is 36 dB
// under a partial at 8 kHz and 24 dB under one at 12 kHz, at 48 kHz: a hiss
// that comes and goes with the pitch, on a mixture or a reed. Eight leave it
// 70 and 55 dB under. A run at the recorded pitch from a whole frame reads the
// frames as they are, either way.
enum class Taps { Four, Eight };

// The weights of the eight are polynomials of the fraction t, those with the
// least of that hiss over every fraction and up to 14.5 kHz. With u = t - 1/2,
// the tap p frames after the position's next one has the sum, and the tap p
// frames before the position's own the difference, of an even part
// e0 + e1 u^2 and an odd one u (o0 + o1 u^2). Together they are one at every
// fraction, so a level is kept.
struct EightWeights {
  float e0, e1, o0, o1;
};
inline constexpr EightWeights kEight[4] = {
    {0.611500084f, -0.452283651f, 1.2185818f, -0.881039143f},
    {-0.146183193f, 0.595736742f, -0.0946028382f, 0.382300287f},
    {0.0417722575f, -0.172913f, 0.0156534314f, -0.0638319999f},
    {-0.00708916644f, 0.029459903f, -0.00186934334f, 0.00764034642f},
};

// One frame from eight, `x[3]` the position's own and `t` the way to the next:
// the arithmetic every unit runs, in its order. Every 64-bit ARM processor
// has a product and a sum in one step, so there it is always that one; on x86,
// where some have it and some do not, never.
inline float eightTaps(const float* x, float t) {
  const float u = t - 0.5f;
  const float v = u * u;
  float w[8] = {};
#if defined(__aarch64__)
  for (int p = 0; p < 4; ++p) {
    const float e = std::fma(kEight[p].e1, v, kEight[p].e0);
    const float o = std::fma(kEight[p].o1, v, kEight[p].o0);
    w[4 + p] = std::fma(o, u, e);
    w[3 - p] = std::fma(-o, u, e);
  }
  float a = x[0] * w[0], b = x[4] * w[4];
  for (int p = 1; p < 4; ++p) {
    a = std::fma(x[p], w[p], a);
    b = std::fma(x[4 + p], w[4 + p], b);
  }
  return a + b;
#else
  for (int p = 0; p < 4; ++p) {
    const float e = kEight[p].e0 + kEight[p].e1 * v;
    const float o = (kEight[p].o0 + kEight[p].o1 * v) * u;
    w[4 + p] = e + o;
    w[3 - p] = e - o;
  }
  return ((x[0] * w[0] + x[1] * w[1]) + (x[2] * w[2] + x[3] * w[3])) +
         ((x[4] * w[4] + x[5] * w[5]) + (x[6] * w[6] + x[7] * w[7]));
#endif
}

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
// `base` is the frame `data` starts at. It is zero for a sample held whole;
// a coded sample is read from the blocks a voice has decoded, and those
// start further in. The cursor stays the position in the whole sample, so a
// coded sample sums its positions exactly as the same sample held as PCM.
bool runSupports(Isa isa, int bufChannels);

// `count` values of a sample as they are stored, one after another from value
// `first` on, each added to `sum` as float(value) * level: a sample's two
// channels stay side by side there, left, right, left, right. What a run at the
// recorded pitch gives, with the channels parted once for many voices. Reads up
// to kRunMargin frames past the last.
void addPlain(Isa isa, const float* data, int64_t first, int count, float level, float* sum);
void addPlain(Isa isa, const int16_t* data, int64_t first, int count, float level, float* sum);
void addPlain(Isa isa, const Pcm24* data, int64_t first, int count, float level, float* sum);
void addPlain(Isa isa, const Pcm20* data, int64_t first, int count, float level, float* sum);

// `x` into `sum`, and times `tilt` into `tilted`.
void addTwo(Isa isa, const float* x, int count, float tilt, float* sum, float* tilted);

// `count` frames of a sample from frame `first` on as floats, a channel each.
void holdFloats(Isa isa, const float* data, int channels, int64_t first, int count, float* l, float* r);
void holdFloats(Isa isa, const int16_t* data, int channels, int64_t first, int count, float* l, float* r);
void holdFloats(Isa isa, const Pcm24* data, int channels, int64_t first, int count, float* l, float* r);
void holdFloats(Isa isa, const Pcm20* data, int channels, int64_t first, int count, float* l, float* r);

// `count` frames read between the frames of a sample at one step, each added to
// `sum` at one level: what a run gives, for a tail whose step and level rest.
// `at` and `step` are whole frames with 32 bits of fraction. Frame i of the
// sample is x[c][i + kShiftBefore]. Reads kShiftPast frames past the last one
// the taps need, whose values do not matter, and one before the first.
constexpr int kShiftBefore = 3, kShiftPast = 80;
constexpr uint64_t kShiftMost = uint64_t{4} << 32;  // the longest step
void addShifted(Isa isa, const float* const* x, int channels, uint64_t at, uint64_t step, int count, float level,
                float* const* sum, Taps taps);
double renderRun(Isa isa, const float* data, int bufChannels, double cursor, double ratio,
                 float env, float* const* out, int numChannels, int start, int frames,
                 int64_t base = 0, Taps taps = Taps::Four);
double renderRun(Isa isa, const int16_t* data, int bufChannels, double cursor, double ratio,
                 float env, float* const* out, int numChannels, int start, int frames,
                 int64_t base = 0, Taps taps = Taps::Four);
double renderRun(Isa isa, const Pcm24* data, int bufChannels, double cursor, double ratio,
                 float env, float* const* out, int numChannels, int start, int frames,
                 int64_t base = 0, Taps taps = Taps::Four);
double renderRun(Isa isa, const Pcm20* data, int bufChannels, double cursor, double ratio,
                 float env, float* const* out, int numChannels, int start, int frames,
                 int64_t base = 0, Taps taps = Taps::Four);

// The same run with the step and the level given for every frame, for a voice
// a tremulant is moving: ratios[j] is how far the cursor moves after frame j,
// envs[j] the level frame j is added at. Both hold `frames` entries. The
// positions are summed a frame at a time, as above, so the caller can sum the
// same steps and know where every frame reads.
double renderRunPerFrame(Isa isa, const float* data, int bufChannels, double cursor,
                         const double* ratios, const float* envs, float* const* out,
                         int numChannels, int start, int frames, int64_t base = 0, Taps taps = Taps::Four);
double renderRunPerFrame(Isa isa, const int16_t* data, int bufChannels, double cursor,
                         const double* ratios, const float* envs, float* const* out,
                         int numChannels, int start, int frames, int64_t base = 0, Taps taps = Taps::Four);
double renderRunPerFrame(Isa isa, const Pcm24* data, int bufChannels, double cursor,
                         const double* ratios, const float* envs, float* const* out,
                         int numChannels, int start, int frames, int64_t base = 0, Taps taps = Taps::Four);
double renderRunPerFrame(Isa isa, const Pcm20* data, int bufChannels, double cursor,
                         const double* ratios, const float* envs, float* const* out,
                         int numChannels, int start, int frames, int64_t base = 0, Taps taps = Taps::Four);

// One step for the whole run and a level for every frame: a voice whose level
// moves across the block -- the wind, a fader, an attack's emphasis -- at a
// pitch that does not. The positions are cursor + j * ratio summed a frame at
// a time, as renderRun's.
double renderRunLevels(Isa isa, const float* data, int bufChannels, double cursor, double ratio,
                       const float* envs, float* const* out, int numChannels, int start,
                       int frames, int64_t base = 0, Taps taps = Taps::Four);
double renderRunLevels(Isa isa, const int16_t* data, int bufChannels, double cursor, double ratio,
                       const float* envs, float* const* out, int numChannels, int start,
                       int frames, int64_t base = 0, Taps taps = Taps::Four);
double renderRunLevels(Isa isa, const Pcm24* data, int bufChannels, double cursor, double ratio,
                       const float* envs, float* const* out, int numChannels, int start,
                       int frames, int64_t base = 0, Taps taps = Taps::Four);
double renderRunLevels(Isa isa, const Pcm20* data, int bufChannels, double cursor, double ratio,
                       const float* envs, float* const* out, int numChannels, int start,
                       int frames, int64_t base = 0, Taps taps = Taps::Four);

// A run whose step moves in a straight line, for a voice a tremulant is moving:
// frame j is at cursor + j * ratio + j * (j - 1) / 2 * grow, so the step after
// frame j is ratio + j * grow. On the grid below every one of those numbers is
// exact, and the run makes its positions all at once; the per-frame reader
// reaches the same ones a step at a time. `grow` zero is renderRunLevels.
double renderRunSweep(Isa isa, const float* data, int bufChannels, double cursor, double ratio,
                      double grow, const float* envs, float* const* out, int numChannels, int start,
                      int frames, int64_t base = 0, Taps taps = Taps::Four);
double renderRunSweep(Isa isa, const int16_t* data, int bufChannels, double cursor, double ratio,
                      double grow, const float* envs, float* const* out, int numChannels, int start,
                      int frames, int64_t base = 0, Taps taps = Taps::Four);
double renderRunSweep(Isa isa, const Pcm24* data, int bufChannels, double cursor, double ratio,
                      double grow, const float* envs, float* const* out, int numChannels, int start,
                      int frames, int64_t base = 0, Taps taps = Taps::Four);
double renderRunSweep(Isa isa, const Pcm20* data, int bufChannels, double cursor, double ratio,
                      double grow, const float* envs, float* const* out, int numChannels, int start,
                      int frames, int64_t base = 0, Taps taps = Taps::Four);

// The grid a voice's step and position are kept on, 2^-28 of a frame: sums on
// it are exact, which is what lets a run make its positions all at once
// (SimdRun.cpp, exactRun). A step moves by under 4e-9 of itself, a hundred
// thousandth of a cent.
inline double onGrid(double x) {
  constexpr double kGrid = 268435456.0;
  return x > 0.0 && x < 16777216.0 ? static_cast<double>(static_cast<int64_t>(x * kGrid + 0.5)) / kGrid : x;
}

// The same for what a step grows by a frame, which has either sign.
inline double growOnGrid(double x) {
  constexpr double kGrid = 268435456.0;
  return x > -16777216.0 && x < 16777216.0
             ? static_cast<double>(static_cast<int64_t>(x * kGrid + (x < 0.0 ? -0.5 : 0.5))) / kGrid
             : x;
}

// Where frame `m` of a sweep is (renderRunSweep).
inline double sweepAt(double cursor, double ratio, double grow, int m) {
  const double k = static_cast<double>(m);
  return cursor + k * ratio + (0.5 * k * (k - 1.0)) * grow;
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

// The same for a sweep.
inline bool sweepExact(double cursor, double ratio, double grow, int frames) {
  const double last = ratio + static_cast<double>(frames) * grow;
  return gridExact(cursor, ratio > last ? ratio : last, frames) && gridExact(cursor, ratio > last ? last : ratio, frames) &&
         growOnGrid(grow) == grow;
}

}  // namespace simd
}  // namespace mp
