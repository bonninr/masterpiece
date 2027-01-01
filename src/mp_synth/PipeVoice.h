// One generated pipe.
//
// The model is the one fitted to real pipes (data/measured-pipes.json):
//   harmonics k = 1..H at level a_k, each rising as 1 - exp(-t / tau_k) with
//   tau_k = tau1 * k^slope; a speech overshoot of the upper ones; a chiff, a
//   band-passed burst of noise; the wind, low-passed noise for as long as the
//   pipe is held; and an onset glide in pitch. Held, the harmonics' levels
//   and the pitch wander a little: a frozen spectrum reads as a synthesiser.
//   Let go, every harmonic decays, the upper ones faster.
//
// Every harmonic keeps the fundamental's phase times its number, so one phase
// is all a voice has to carry, and nothing drifts. The sound is made 64
// frames at a time: the levels move in straight lines inside such a block,
// and it is the same whatever block the device asks for.
//
// Real-time safe: start(), release() and render() allocate nothing and take
// no lock.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace mp::synth {

constexpr int kMaxHarmonics = 48;

struct PipeParams {
  float f0 = 440.0f;  // Hz, the pipe's own pitch
  int harmonics = kMaxHarmonics;
  std::array<float, kMaxHarmonics> hDb{};  // level of each harmonic, dB re the loudest bound
  float tau1 = 0.05f, slope = 0.5f;        // rise time of harmonic 1 (s), growth with k
  float tauMax = 0.0f;                     // cap on every harmonic's rise time (s); 0: none
  float ovDb = 0.0f, ovDecay = 0.05f;      // overshoot at the top (dB), its decay (s)
  float chiffDb = -60.0f, cMul = 4.0f, cQ = 3.0f, cDecay = 0.03f;
  float windDb = -80.0f, wMul = 4.0f;
  float glideCents = 0.0f, glideTau = 0.05f;
  float releaseSeconds = 0.35f;  // decay time of the first harmonic after key off
  float releaseTaper = 0.12f;    // harmonic k stops 1 + taper * (k - 1) times faster
  // Life: the harmonics' level wobble (dB, std), its rate, and the pitch's
  // jitter (cents, std), as measured on real pipes.
  float wobDb = 0.0f, lifeRateHz = 2.6f, jitCents = 0.0f;
  int wobHarmonics = kMaxHarmonics;  // only harmonics up to this one wobble

  bool operator==(const PipeParams&) const = default;
};

// Low-passed noise at the cutoffs the pipes' winds need, a third of an octave
// apart, shared by every voice: a voice that filtered its own spent as long
// on its wind as on its harmonics.
class WindNoise {
public:
  static constexpr int kLength = 1 << 15;  // frames, joined end to start
  static constexpr int kSteps = 27;        // 60 Hz to 24 kHz
  void prepare(double sampleRate);
  double sampleRate() const { return rate_; }
  // The noise nearest to a cutoff; kLength frames and 64 more of its start.
  const float* at(double cutoffHz) const;

private:
  double rate_ = 0.0;
  std::vector<std::vector<float>> bank_;
};

class PipeVoice {
public:
  static constexpr int kBlock = 64;

  // `noise` outlives the voice.
  void prepare(double sampleRate, const WindNoise* noise);
  // Starts the pipe at `gain`. `seed` varies its noise and its life.
  void start(const PipeParams& p, float gain, uint32_t seed);
  // The key let go. `tailSeconds` above 0 is the longest the pipe may ring.
  void release(double tailSeconds = 0.0);
  void stop() { active_ = false; }
  bool active() const { return active_; }
  // New figures for a pipe that sounds, taken up within a few hundredths of a
  // second: the sound editor heard on a held key.
  void revoice(const PipeParams& p, float gain);
  // The pitch as a factor on the pipe's own, from the next 64 frames on.
  void setPitch(double ratio);
  // The next `n` frames, written over `out`. False once the pipe has died
  // away; what is left of `out` is silence.
  bool render(float* out, int n);

  // The level a pipe settles at with a gain of 1 (rms), for matching pipes.
  static float sustainRms(const PipeParams& p, double sampleRate);
  static double riseTau(const PipeParams& p, int i);
  static double releaseTau(const PipeParams& p, int i) { return p.releaseSeconds / (1.0 + p.releaseTaper * i); }

private:
  struct Biquad {
    float b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    float run(float x) {
      const float y = b0 * x + z1;
      z1 = b1 * x - a1 * y + z2;
      z2 = b2 * x - a2 * y;
      return y;
    }
  };
  float noise();
  float gauss() { return (noise() + noise() + noise() + noise()) * 0.5f; }
  void setLevels(const PipeParams& p, float gain);
  void setTimes(const PipeParams& p);
  void setNoises(const PipeParams& p, float gain, bool starting);
  void setReleaseSteps();
  void stepLife();
  void retune();
  void makeBlock();

  static constexpr int kLanes = kMaxHarmonics;

  double rate_ = 48000.0;
  const WindNoise* bank_ = nullptr;
  bool active_ = false, released_ = false;
  bool risen_ = false;    // the speech is over: the levels stand, but for life
  bool settling_ = false;  // revoice() still on its way
  PipeParams p_;
  float gain_ = 1.0f;
  double tail_ = 0.0;
  int top_ = 0;  // harmonics that sound

  // Per harmonic. level_: where it settles; the rest scale it.
  alignas(32) float level_[kLanes];
  alignas(32) float wanted_[kLanes];  // revoice(): where level_ is going
  alignas(32) float rise_[kLanes];    // exp(-t/tau), falling to 0
  alignas(32) float riseStep_[kLanes];
  alignas(32) float over_[kLanes];
  alignas(32) float rel_[kLanes];
  alignas(32) float relStep_[kLanes];
  alignas(32) float wob_[kLanes];
  alignas(32) float now_[kLanes];   // the level the last block ended at
  alignas(32) float c8_[kLanes];    // 2 cos of eight frames of the harmonic
  alignas(32) float rotRe_[16], rotIm_[16];  // the fundamental's first frames, from phase 0
  float overNow_ = 1.0f, overStep_ = 1.0f;

  float lifeA_ = 0.0f, lifeG_ = 1.0f;
  float life1_[4] = {}, life2_[4] = {};
  double jitter_ = 0.0;

  double phase_ = 0.0;  // cycles
  double step_ = 0.0;   // cycles a frame
  double pitch_ = 1.0;
  double tuned_ = -1.0;  // Hz the tables were made for
  double glide_ = 0.0, glideStep_ = 1.0;

  float chiffEnv_ = 0.0f, chiffStep_ = 1.0f, chiffGain_ = 0.0f;
  Biquad chiff_;
  const float* wind_ = nullptr;
  float windGain_ = 0.0f, windNow_ = 0.0f;
  uint32_t windAt_ = 0;
  uint32_t noiseState_ = 1;

  alignas(32) float made_[kBlock];
  int left_ = 0;  // frames of made_ not handed out yet
};

// The harmonics' sum, for the tests: adds frames 0..63 of every harmonic k to
// `out`, its level going from from[k-1] to to[k-1] and its phase starting at
// k * phase cycles. `instructions` 0 is the plain code, 1 the widest this
// computer has, 2 its SSE2.
void addHarmonics(float* out, const float* from, const float* to, const float* c8, int top, double phase,
                  const float* rotRe, const float* rotIm, int instructions);

}  // namespace mp::synth
