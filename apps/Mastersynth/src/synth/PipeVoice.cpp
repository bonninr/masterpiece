#include "PipeVoice.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace ms {
namespace {
constexpr double kPi = 3.14159265358979323846;
}

double PipeVoice::riseTau(const PipeParams& p, int i) {
  const double tau = static_cast<double>(p.tau1) * std::pow(static_cast<double>(i + 1), static_cast<double>(p.slope));
  return std::max(0.002, p.tauMax > 0.0f ? std::min(tau, static_cast<double>(p.tauMax)) : tau);
}

float PipeVoice::harmonicGain(const PipeParams& p, int i, double) {
  const float a = std::pow(10.0f, p.hDb[static_cast<size_t>(i)] / 20.0f);
  return a < 1e-4f ? 0.0f : a;
}

void PipeVoice::prepare(double sampleRate) {
  sr_ = sampleRate;
  active_ = false;
}

void PipeVoice::start(const PipeParams& p, float gain, uint32_t seed) {
  p_ = p;
  gain_ = gain;
  released_ = false;
  active_ = true;
  t_ = 0.0;
  risen_ = false;
  quiet_ = 0.0;
  noiseState_ = seed * 2654435761u + 0x9e3779b9u;
  if (noiseState_ == 0) noiseState_ = 1;
  const int nh = std::clamp(p.harmonics, 1, kMaxHarmonics);
  const double nyq = sr_ * 0.45;
  for (int i = 0; i < kLanes; ++i) {
    const int k = i + 1;
    float a = 0.0f;
    if (i < nh && k * static_cast<double>(p.f0) < nyq) a = harmonicGain(p, i, sr_);
    amp_[i] = a * gain;
    const double tau = riseTau(p, i);
    rise_[i] = 1.0f;  // exp(-t/tau), falling to 0: the envelope is 1 - rise
    riseStep_[i] = static_cast<float>(std::exp(-1.0 / (tau * sr_)));
    ovk_[i] = (std::pow(10.0f, p.ovDb / 20.0f) - 1.0f) * std::min(1.0f, static_cast<float>(i) / 4.0f);
    rel_[i] = 1.0f;
    relStep_[i] = 1.0f;
    wob_[i] = 1.0f;
    re_[i] = 1.0f;  // phase 0: sin() is the imaginary part
    im_[i] = 0.0f;
  }
  dec_ = 1.0f;
  decStep_ = static_cast<float>(std::exp(-1.0 / (static_cast<double>(p.ovDecay) * sr_)));
  pitch_ = 1.0;
  jit_ = 0.0;
  {
    const double fsCtrl = sr_ / kBlock;
    const double a = std::exp(-2.0 * kPi * std::max(0.1f, p.lifeRateHz) / fsCtrl);
    lifeA_ = static_cast<float>(a);
    lifeG_ = static_cast<float>(std::sqrt(std::pow(1.0 - a * a, 3.0) / (std::pow(1.0 - a, 4.0) * (1.0 + a * a))));
    // Start the generators in their steady state: the stationary std of
    // each stage, so the first notes wobble as much as the later ones.
    const float s1 = static_cast<float>(std::sqrt((1.0 - a) / (1.0 + a)));
    for (int g = 0; g < 4; ++g) {
      lifeS1_[g] = gauss() * s1;
      lifeS2_[g] = lifeS1_[g];
    }
    stepLife();
  }
  glideNow_ = p.glideCents;
  glideStep_ = std::exp(-static_cast<double>(kBlock) / (static_cast<double>(p.glideTau) * sr_));
  retune(glideNow_);
  // Chiff: peak filter at cMul * f0 (scipy.signal.iirpeak), noise burst with decaying level.
  {
    const double fc = std::min(static_cast<double>(p.cMul) * p.f0, sr_ * 0.45);
    const double w0 = fc / (sr_ / 2.0) * kPi, bw = (fc / (sr_ / 2.0) / p.cQ) * kPi;
    const double gb = 1.0 / std::sqrt(2.0);
    const double beta = std::sqrt(1.0 - gb * gb) / gb * std::tan(bw / 2.0);
    const double g = 1.0 / (1.0 + beta);
    chiff_ = {};
    chiff_.b0 = static_cast<float>(1.0 - g);
    chiff_.b2 = static_cast<float>(-(1.0 - g));
    chiff_.a1 = static_cast<float>(-2.0 * g * std::cos(w0));
    chiff_.a2 = static_cast<float>(2.0 * g - 1.0);
    chiffGain_ = std::pow(10.0f, p.chiffDb / 20.0f) * 4.0f * gain;
    chiffEnv_ = 1.0f;
    chiffStep_ = static_cast<float>(std::exp(-1.0 / (static_cast<double>(p.cDecay) * sr_)));
  }
  // Wind: 2nd order Butterworth low-pass at wMul * f0.
  {
    const double fc = std::min(static_cast<double>(p.wMul) * p.f0, sr_ * 0.45);
    const double K = std::tan(kPi * fc / sr_), r2 = std::sqrt(2.0);
    const double norm = 1.0 / (1.0 + r2 * K + K * K);
    wind_ = {};
    wind_.b0 = static_cast<float>(K * K * norm);
    wind_.b1 = 2.0f * wind_.b0;
    wind_.b2 = wind_.b0;
    wind_.a1 = static_cast<float>(2.0 * (K * K - 1.0) * norm);
    wind_.a2 = static_cast<float>((1.0 - r2 * K + K * K) * norm);
    windGain_ = std::pow(10.0f, p.windDb / 20.0f) * 4.0f * gain;
  }
}

// Life generators one block on; new level factors per harmonic, new jitter.
void PipeVoice::stepLife() {
  const float a = lifeA_, b = 1.0f - a;
  float s[4];
  for (int g = 0; g < 4; ++g) {
    lifeS1_[g] = a * lifeS1_[g] + b * gauss();
    lifeS2_[g] = a * lifeS2_[g] + b * lifeS1_[g];
    s[g] = lifeS2_[g] * lifeG_;
  }
  // chord_vectors(H) of life.py: a fixed table shared with the search.
  static const auto chord = [] {
    std::array<std::array<float, 3>, kLanes> t{};
    for (int i = 0; i < kLanes; ++i) {
      const double k = i + 1, c = std::cos(2.4 * k), sn = std::sin(2.4 * k);
      t[static_cast<size_t>(i)] = {static_cast<float>(c), static_cast<float>(sn * std::cos(1.3 * k)),
                                   static_cast<float>(sn * std::sin(1.3 * k))};
    }
    return t;
  }();
  const float w = p_.wobDb * 0.16609640f;  // dB to log2 of amplitude
  const int top = std::clamp(p_.wobHarmonics, 0, kLanes);
  for (int i = 0; i < kLanes; ++i) {
    const auto& v = chord[static_cast<size_t>(i)];
    wob_[i] = i < top ? std::exp2(w * (v[0] * s[0] + v[1] * s[1] + v[2] * s[2])) : 1.0f;
  }
  jit_ = static_cast<double>(p_.jitCents) * s[3];
}

// The per-sample phase step of every harmonic at the glide's current pitch offset.
void PipeVoice::retune(double glideCentsNow) {
  const double f = static_cast<double>(p_.f0) * pitch_ * std::exp2((glideCentsNow + jit_) / 1200.0);
  const double w = 2.0 * kPi * f / sr_;
  const double c1 = std::cos(w), s1 = std::sin(w);
  double c = c1, s = s1;
  for (int i = 0; i < kLanes; ++i) {
    cr_[i] = static_cast<float>(c);
    ci_[i] = static_cast<float>(s);
    const double nc = c * c1 - s * s1;
    s = s * c1 + c * s1;
    c = nc;
  }
}

void PipeVoice::setPitch(double ratio) {
  if (!(ratio > 0.0) || std::fabs(ratio - pitch_) < 1.0e-7 * pitch_) return;
  pitch_ = ratio;
  retune(glideNow_);
}

void PipeVoice::release() {
  if (released_) return;
  released_ = true;
  for (int i = 0; i < kLanes; ++i) {
    const double tau = releaseTau(p_, i);
    relStep_[i] = static_cast<float>(std::exp(-1.0 / (tau * sr_)));
  }
}

float PipeVoice::sustainRms() const {
  double s = 0;
  for (int i = 0; i < kLanes; ++i) s += 0.5 * static_cast<double>(amp_[i]) * amp_[i];
  return static_cast<float>(std::sqrt(s));
}

bool PipeVoice::render(float* out, int n) {
  if (!active_) return false;
  float blockSum[kBlock];
  for (int done = 0; done < n;) {
    const int m = std::min(kBlock, n - done);
    float* o = out + done;
    for (int j = 0; j < m; ++j) blockSum[j] = 0.0f;
    float wobFrom[kLanes];
    for (int i = 0; i < kLanes; ++i) wobFrom[i] = wob_[i];
    stepLife();
    const float dec0 = dec_;
    const bool ov = dec0 > 1e-3f;
    // Harmonics: k outer, samples inner, so each phasor runs in registers.
    const int top = std::min(kLanes, std::clamp(p_.harmonics, 1, kMaxHarmonics));
    for (int i = 0; i < top; ++i) {
      if (amp_[i] == 0.0f) continue;
      float re = re_[i], im = im_[i], rs = rise_[i], rl = rel_[i];
      const float cr = cr_[i], ci = ci_[i], rst = riseStep_[i], rlt = relStep_[i];
      float a = amp_[i] * wobFrom[i];
      const float aStep = amp_[i] * (wob_[i] - wobFrom[i]) / static_cast<float>(m);
      const float ovk = ov ? ovk_[i] : 0.0f;
      float dec = dec0;
      const float dst = decStep_;
      for (int j = 0; j < m; ++j) {
        const float g = a * (1.0f - rs) * rl * (1.0f + ovk * dec);
        blockSum[j] += g * im;
        const float nr = re * cr - im * ci;
        im = re * ci + im * cr;
        re = nr;
        a += aStep;
        rs *= rst;
        rl *= rlt;
        dec *= dst;
      }
      // Keep the phasor on the unit circle.
      const float mag = 1.0f / std::sqrt(re * re + im * im);
      re_[i] = re * mag;
      im_[i] = im * mag;
      rise_[i] = rs;
      rel_[i] = rl;
    }
    dec_ = dec0 * std::pow(decStep_, static_cast<float>(m));
    // Chiff and wind.
    const bool chiffAlive = chiffEnv_ > 1e-4f;
    for (int j = 0; j < m; ++j) {
      float v = blockSum[j];
      if (chiffAlive) {
        v += chiffGain_ * chiffEnv_ * run(chiff_, noise());
        chiffEnv_ *= chiffStep_;
      }
      if (windOn_ && p_.windDb > -89.0f) v += windGain_ * run(wind_, noise()) * rel_[0];
      o[j] += v;
    }
    // Glide: retune once per block while it still moves.
    if (std::fabs(glideNow_) > 0.05) glideNow_ *= glideStep_;
    else glideNow_ = 0.0;
    retune(glideNow_);
    t_ += m;
    done += m;
    if (released_) {
      // Dead once the first harmonic has fallen 80 dB.
      if (rel_[0] < 1e-4f) { active_ = false; return false; }
    }
  }
  return true;
}

}  // namespace ms
