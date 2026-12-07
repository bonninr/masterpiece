// The live pipe voice: Mastersynth's sound source.
//
// The model is the one search/evolve.py fits to real pipes:
//   harmonics k = 1..H, level a_k, rise 1 - exp(-t / tau_k) with tau_k = tau1 * k^slope,
//   a speech overshoot that decays with ovDecay (not on the first harmonics),
//   a chiff (band-pass noise burst), a steady wind (low-passed noise) and
//   an onset pitch glide that relaxes with glideTau.
// plus a release: every harmonic decays, the upper ones faster.
//
// Real-time safe: prepare() and the PipeVoice objects own all their memory;
// start(), release() and render() allocate nothing and take no lock.
#pragma once

#include <array>
#include <cstdint>

namespace ms {

constexpr int kMaxHarmonics = 48;

struct PipeParams {
  float f0 = 440.0f;                       // Hz, the pitch to sound
  int harmonics = kMaxHarmonics;
  std::array<float, kMaxHarmonics> hDb{};  // level of each harmonic, dB re the loudest bound
  float tau1 = 0.05f, slope = 0.5f;        // rise time of harmonic 1 (s), growth with k
  float tauMax = 0.0f;                     // cap on every harmonic's rise time (s); 0: none
  float ovDb = 0.0f, ovDecay = 0.05f;      // overshoot at the top (dB), its decay (s)
  float chiffDb = -60.0f, cMul = 4.0f, cQ = 3.0f, cDecay = 0.03f;
  float windDb = -80.0f, wMul = 4.0f;
  float glideCents = 0.0f, glideTau = 0.05f;
  float releaseSeconds = 0.35f;            // decay time of the first harmonic after key off
  // Life (docs/design-run2.md A.2-A.3): harmonic level wobble (dB, std),
  // its rate, and pitch jitter (cents, std); measured on real pipes.
  float wobDb = 0.0f, lifeRateHz = 2.6f, jitCents = 0.0f;
  int wobHarmonics = kMaxHarmonics;        // only harmonics up to this one wobble
  float releaseTaper = 0.12f;              // harmonic k stops 1 + taper*(k-1) times faster
};

class PipeVoice {
public:
  void prepare(double sampleRate);
  // Starts the pipe. gain is linear. seed varies the noise from pipe to pipe.
  void start(const PipeParams& p, float gain, uint32_t seed);
  void release();
  void stop() { active_ = false; }
  bool active() const { return active_; }
  // Adds `n` samples to out. Returns false once the voice has died away.
  bool render(float* out, int n);
  // The pitch as a factor on f0: temperament, wind, tremulant. Retunes
  // the harmonics when it moves; cheap enough to call once per block.
  void setPitch(double ratio);
  // Switch the wind noise off: a loop that must repeat exactly adds its own.
  void setWindEnabled(bool on) { windOn_ = on; }
  // Level of the harmonics as they would sound once risen, for normalising.
  float sustainRms() const;
  // The phasor of harmonic i (0 based) as it stands: the next sample's phase.
  void phasor(int i, double& re, double& im) const { re = re_[i]; im = im_[i]; }
  // The rise time constant (s) of harmonic i, and the level it settles at.
  static double riseTau(const PipeParams& p, int i);
  // The decay time constant (s) of harmonic i after key off.
  static double releaseTau(const PipeParams& p, int i) { return p.releaseSeconds / (1.0 + p.releaseTaper * i); }
  static float harmonicGain(const PipeParams& p, int i, double sr);

private:
  struct Bq { float b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0; };
  static float run(Bq& f, float x) {
    const float y = f.b0 * x + f.z1;
    f.z1 = f.b1 * x - f.a1 * y + f.z2;
    f.z2 = f.b2 * x - f.a2 * y;
    return y;
  }
  float noise() {  // xorshift, white, unit variance
    noiseState_ ^= noiseState_ << 13;
    noiseState_ ^= noiseState_ >> 17;
    noiseState_ ^= noiseState_ << 5;
    return (static_cast<float>(noiseState_) * (1.0f / 2147483648.0f) - 1.0f) * 1.7320508f;
  }
  void retune(double glideCentsNow);

  static constexpr int kBlock = 64;
  static constexpr int kLanes = 48;

  double sr_ = 44100.0;
  bool active_ = false, released_ = false, windOn_ = true;
  PipeParams p_;
  // Per harmonic, struct of arrays.
  alignas(16) float re_[kLanes], im_[kLanes], cr_[kLanes], ci_[kLanes];
  alignas(16) float amp_[kLanes], rise_[kLanes], riseStep_[kLanes], ovk_[kLanes];
  alignas(16) float rel_[kLanes], relStep_[kLanes];
  // Life, design-run2 A.3: four smoothed-noise generators at block rate
  // (two cascaded one-poles on a Gaussian, unit variance); harmonic k's level
  // is wob * (chord_k . S[0..2]) dB, the pitch jit * S[3] cents. A frozen
  // spectrum reads as a synthesiser.
  float lifeA_ = 0.0f, lifeG_ = 1.0f;
  float lifeS1_[4] = {}, lifeS2_[4] = {};
  alignas(16) float wob_[kLanes];
  double jit_ = 0.0;
  float gauss() { return (noise() + noise() + noise() + noise()) * 0.5f; }
  void stepLife();
  double t_ = 0.0;
  double glideNow_ = 0.0, glideStep_ = 1.0;
  double pitch_ = 1.0;
  float dec_ = 1.0f, decStep_ = 1.0f;
  float chiffEnv_ = 0, chiffStep_ = 1, chiffGain_ = 0, windGain_ = 0;
  Bq chiff_, wind_;
  uint32_t noiseState_ = 1;
  float gain_ = 1.0f;
  bool risen_ = false;
  double quiet_ = 0.0;
};

}  // namespace ms
