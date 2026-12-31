#include "PipeVoice.h"

#include <algorithm>
#include <cmath>

namespace mp::synth {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kLifeEvery = 4;       // blocks between two steps of a pipe's life
constexpr float kSilent = 1.0e-4f;  // -80 dB
constexpr double kHighest = 0.45;   // of the sample rate: no harmonic above it

float gainOf(float db) { return std::pow(10.0f, db / 20.0f); }

// 2^x for the small x of a level's wobble.
inline float smallExp2(float x) {
  return 1.0f + x * (0.69314718f + x * (0.24022651f + x * (0.05550411f + x * 0.00961813f)));
}

// The level each harmonic of a pipe settles at, 0 for one too quiet or too
// high to sound; and how many there are up to the last that does.
int levelsOf(const PipeParams& p, double rate, float* level) {
  const int n = std::clamp(p.harmonics, 1, kMaxHarmonics);
  int top = 0;
  for (int i = 0; i < kMaxHarmonics; ++i) {
    float a = 0.0f;
    if (i < n && (i + 1) * static_cast<double>(p.f0) < kHighest * rate) a = gainOf(p.hDb[static_cast<size_t>(i)]);
    if (a < kSilent) a = 0.0f;
    level[i] = a;
    if (a > 0.0f) top = i + 1;
  }
  return top;
}

uint32_t nextNoise(uint32_t& s) {
  s ^= s << 13;
  s ^= s >> 17;
  s ^= s << 5;
  return s;
}

}  // namespace

// ---------------------------------------------------------------- the wind

void WindNoise::prepare(double sampleRate) {
  if (rate_ == sampleRate && !bank_.empty()) return;
  rate_ = sampleRate;
  std::vector<float> white(static_cast<size_t>(kLength));
  uint32_t s = 0x9e3779b9u;
  for (float& x : white)
    x = (static_cast<float>(nextNoise(s)) * (1.0f / 2147483648.0f) - 1.0f) * 1.7320508f;  // variance 1
  bank_.assign(static_cast<size_t>(kSteps), {});
  for (int i = 0; i < kSteps; ++i) {
    // A second-order Butterworth low-pass.
    const double fc = std::min(60.0 * std::exp2(i / 3.0), kHighest * rate_);
    const double k = std::tan(kPi * fc / rate_), r2 = std::sqrt(2.0), norm = 1.0 / (1.0 + r2 * k + k * k);
    const double b0 = k * k * norm, a1 = 2.0 * (k * k - 1.0) * norm, a2 = (1.0 - r2 * k + k * k) * norm;
    auto& to = bank_[static_cast<size_t>(i)];
    to.resize(static_cast<size_t>(kLength) + PipeVoice::kBlock);
    double z1 = 0.0, z2 = 0.0;
    // Twice round, so that the end runs into the start.
    for (int round = 0; round < 2; ++round)
      for (int n = 0; n < kLength; ++n) {
        const double x = white[static_cast<size_t>(n)], y = b0 * x + z1;
        z1 = 2.0 * b0 * x - a1 * y + z2;
        z2 = b0 * x - a2 * y;
        to[static_cast<size_t>(n)] = static_cast<float>(y);
      }
    std::copy(to.begin(), to.begin() + PipeVoice::kBlock, to.begin() + kLength);
  }
}

const float* WindNoise::at(double cutoffHz) const {
  if (bank_.empty()) return nullptr;
  const int i = static_cast<int>(std::lround(3.0 * std::log2(std::max(1.0, cutoffHz) / 60.0)));
  return bank_[static_cast<size_t>(std::clamp(i, 0, kSteps - 1))].data();
}

// --------------------------------------------------------------- the voice

double PipeVoice::riseTau(const PipeParams& p, int i) {
  const double tau = static_cast<double>(p.tau1) * std::pow(static_cast<double>(i + 1), static_cast<double>(p.slope));
  return std::max(0.002, p.tauMax > 0.0f ? std::min(tau, static_cast<double>(p.tauMax)) : tau);
}

float PipeVoice::sustainRms(const PipeParams& p, double sampleRate) {
  float level[kMaxHarmonics];
  levelsOf(p, sampleRate, level);
  double s = 0.0;
  for (const float a : level) s += 0.5 * static_cast<double>(a) * a;
  return static_cast<float>(std::sqrt(s));
}

float PipeVoice::noise() {
  return (static_cast<float>(nextNoise(noiseState_)) * (1.0f / 2147483648.0f) - 1.0f) * 1.7320508f;
}

void PipeVoice::prepare(double sampleRate, const WindNoise* noise) {
  rate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
  bank_ = noise;
  active_ = false;
}

void PipeVoice::setLevels(const PipeParams& p, float gain) {
  const int top = levelsOf(p, rate_, wanted_);
  for (float& a : wanted_) a *= gain;
  top_ = std::max(top_, top);
}

void PipeVoice::setTimes(const PipeParams& p) {
  // Every step is that of a block.
  const double block = kBlock / rate_;
  const float over = gainOf(p.ovDb) - 1.0f;
  for (int i = 0; i < kLanes; ++i) {
    riseStep_[i] = static_cast<float>(std::exp(-block / riseTau(p, i)));
    over_[i] = over * std::min(1.0f, static_cast<float>(i) / 4.0f);
  }
  overStep_ = static_cast<float>(std::exp(-block / std::max(1.0e-3, static_cast<double>(p.ovDecay))));
  glideStep_ = std::exp(-block / std::max(1.0e-3, static_cast<double>(p.glideTau)));
  const double a = std::exp(-2.0 * kPi * std::max(0.1f, p.lifeRateHz) * block * kLifeEvery);
  lifeA_ = static_cast<float>(a);
  // What brings two one-pole filters in a row back to a variance of 1.
  lifeG_ = static_cast<float>(std::sqrt(std::pow(1.0 - a * a, 3.0) / (std::pow(1.0 - a, 4.0) * (1.0 + a * a))));
}

void PipeVoice::setNoises(const PipeParams& p, float gain, bool starting) {
  // The chiff: a peak filter at cMul times the pitch, on a burst of noise.
  if (starting) {
    const double fc = std::min(static_cast<double>(p.cMul) * p.f0, kHighest * rate_);
    const double w0 = 2.0 * kPi * fc / rate_, bw = w0 / std::max(0.1f, p.cQ);
    const double g = 1.0 / (1.0 + std::tan(bw / 2.0));
    chiff_ = Biquad{};
    chiff_.b0 = static_cast<float>(1.0 - g);
    chiff_.b2 = static_cast<float>(-(1.0 - g));
    chiff_.a1 = static_cast<float>(-2.0 * g * std::cos(w0));
    chiff_.a2 = static_cast<float>(2.0 * g - 1.0);
    chiffGain_ = gainOf(p.chiffDb) * 4.0f * gain;
    chiffEnv_ = 1.0f;
    chiffStep_ = static_cast<float>(std::exp(-1.0 / (std::max(1.0e-3, static_cast<double>(p.cDecay)) * rate_)));
  }
  // The wind, low-passed at wMul times the pitch.
  const double fc = std::min(static_cast<double>(p.wMul) * p.f0, kHighest * rate_);
  wind_ = p.windDb > -89.0f && bank_ != nullptr ? bank_->at(fc) : nullptr;
  windGain_ = wind_ != nullptr ? gainOf(p.windDb) * 4.0f * gain : 0.0f;
}

void PipeVoice::start(const PipeParams& p, float gain, uint32_t seed) {
  p_ = p;
  gain_ = gain;
  active_ = true;
  released_ = risen_ = settling_ = false;
  tail_ = 0.0;
  left_ = 0;
  noiseState_ = seed * 2654435761u + 0x9e3779b9u;
  if (noiseState_ == 0) noiseState_ = 1;
  top_ = 0;
  setLevels(p, gain);
  setTimes(p);
  for (int i = 0; i < kLanes; ++i) {
    level_[i] = wanted_[i];
    rise_[i] = 1.0f;
    rel_[i] = 1.0f;
    relStep_[i] = 1.0f;
    wob_[i] = 1.0f;
    now_[i] = 0.0f;
  }
  overNow_ = 1.0f;
  phase_ = 0.0;
  pitch_ = 1.0;
  tuned_ = -1.0;
  glide_ = p.glideCents;
  jitter_ = 0.0;
  // A pipe's life is under way as it starts: the generators at the spread they
  // keep, so its first notes move as much as the later ones.
  const float spread = std::sqrt((1.0f - lifeA_) / (1.0f + lifeA_));
  for (int g = 0; g < 4; ++g) life2_[g] = life1_[g] = gauss() * spread;
  setNoises(p, gain, true);
  windNow_ = 0.0f;
  windAt_ = nextNoise(noiseState_) & (WindNoise::kLength - 1);
}

void PipeVoice::setReleaseSteps() {
  for (int i = 0; i < kLanes; ++i) {
    double tau = releaseTau(p_, i);
    // 60 dB in the time the voicing leaves a release.
    if (tail_ > 0.0) tau = std::min(tau, tail_ / 6.9078);
    relStep_[i] = static_cast<float>(std::exp(-kBlock / (std::max(1.0e-3, tau) * rate_)));
  }
}

void PipeVoice::release(double tailSeconds) {
  if (released_) return;
  released_ = true;
  tail_ = tailSeconds;
  setReleaseSteps();
}

void PipeVoice::revoice(const PipeParams& p, float gain) {
  if (!active_) return;
  p_ = p;
  gain_ = gain;
  setLevels(p, gain);
  setTimes(p);
  setNoises(p, gain, false);
  if (released_) setReleaseSteps();
  settling_ = true;
}

void PipeVoice::setPitch(double ratio) {
  if (ratio > 0.0) pitch_ = ratio;
}

void PipeVoice::stepLife() {
  const float a = lifeA_, b = 1.0f - a;
  float s[4];
  for (int g = 0; g < 4; ++g) {
    life1_[g] = a * life1_[g] + b * gauss();
    life2_[g] = a * life2_[g] + b * life1_[g];
    s[g] = life2_[g] * lifeG_;
  }
  // Each harmonic follows its own mix of three wanderings: neighbours move
  // together only a little, as they do in a pipe.
  static const auto mix = [] {
    std::array<std::array<float, kLanes>, 3> t{};
    for (int i = 0; i < kLanes; ++i) {
      const double k = i + 1, c = std::cos(2.4 * k), sn = std::sin(2.4 * k);
      t[0][static_cast<size_t>(i)] = static_cast<float>(c);
      t[1][static_cast<size_t>(i)] = static_cast<float>(sn * std::cos(1.3 * k));
      t[2][static_cast<size_t>(i)] = static_cast<float>(sn * std::sin(1.3 * k));
    }
    return t;
  }();
  const float w = p_.wobDb * 0.16609640f;  // decibels to a power of two
  const int top = std::min(top_, std::clamp(p_.wobHarmonics, 0, kLanes));
  for (int i = 0; i < top; ++i)
    wob_[i] = smallExp2(std::clamp(
        w * (mix[0][static_cast<size_t>(i)] * s[0] + mix[1][static_cast<size_t>(i)] * s[1] + mix[2][static_cast<size_t>(i)] * s[2]),
        -1.5f, 1.0f));
  for (int i = top; i < top_; ++i) wob_[i] = 1.0f;
  jitter_ = static_cast<double>(p_.jitCents) * s[3];
}

// The tables the harmonics' sum starts from, at the pitch of now.
void PipeVoice::retune() {
  const double cents = glide_ + jitter_;
  const double hz = static_cast<double>(p_.f0) * pitch_ * (cents != 0.0 ? std::exp2(cents / 1200.0) : 1.0);
  if (std::fabs(hz - tuned_) < 1.0e-7 * hz) return;
  tuned_ = hz;
  step_ = hz / rate_;
  const double w = 2.0 * kPi * step_;
  double re[16], im[16];
  re[0] = 1.0;
  im[0] = 0.0;
  double sr = std::cos(w), si = std::sin(w);
  for (int have = 1; have < 16; have *= 2) {
    for (int j = 0; j < have; ++j) {
      re[have + j] = re[j] * sr - im[j] * si;
      im[have + j] = re[j] * si + im[j] * sr;
    }
    const double t = sr * sr - si * si;
    si = 2.0 * sr * si;
    sr = t;
  }
  for (int j = 0; j < 16; ++j) {
    rotRe_[j] = static_cast<float>(re[j]);
    rotIm_[j] = static_cast<float>(im[j]);
  }
  // cos(8 k w) for k = 1..48, eight at a time.
  const double er = re[8], ei = im[8];
  double kr[8], ki[8];
  kr[0] = er;
  ki[0] = ei;
  for (int k = 1; k < 8; ++k) {
    kr[k] = kr[k - 1] * er - ki[k - 1] * ei;
    ki[k] = kr[k - 1] * ei + ki[k - 1] * er;
  }
  const double jr = kr[7], ji = ki[7];
  for (int from = 0; from < top_; from += 8)
    for (int l = 0; l < 8; ++l) {
      c8_[from + l] = static_cast<float>(2.0 * kr[l]);
      const double t = kr[l] * jr - ki[l] * ji;
      ki[l] = kr[l] * ji + ki[l] * jr;
      kr[l] = t;
    }
}

void PipeVoice::makeBlock() {
  // `life` counts blocks through the noise's own place: no field of its own.
  if ((windAt_ / kBlock) % kLifeEvery == 0) stepLife();
  if (glide_ != 0.0) glide_ = std::fabs(glide_) > 0.05 ? glide_ * glideStep_ : 0.0;
  retune();

  if (settling_) {
    // A new voicing, a twelfth of the way there every block: 16 ms.
    float far = 0.0f;
    for (int i = 0; i < top_; ++i) {
      const float d = wanted_[i] - level_[i];
      level_[i] += d * (1.0f / 12.0f);
      far = std::max(far, std::fabs(d));
    }
    if (far < 1.0e-5f * gain_) {
      std::copy(wanted_, wanted_ + kLanes, level_);
      settling_ = false;
    }
  }

  // Where every level stands at the end of this block.
  alignas(32) float to[kLanes];
  if (!risen_) {
    overNow_ *= overStep_;
    float still = 0.0f;
    for (int i = 0; i < top_; ++i) {
      rise_[i] *= riseStep_[i];
      still = std::max(still, rise_[i]);
      to[i] = level_[i] * wob_[i] * (1.0f - rise_[i]) * (1.0f + over_[i] * overNow_);
    }
    if (still < 1.0e-5f && overNow_ < 1.0e-5f) risen_ = true;
  } else {
    for (int i = 0; i < top_; ++i) to[i] = level_[i] * wob_[i];
  }
  if (released_)
    for (int i = 0; i < top_; ++i) {
      rel_[i] *= relStep_[i];
      to[i] *= rel_[i];
    }

  for (float& x : made_) x = 0.0f;
  addHarmonics(made_, now_, to, c8_, top_, phase_, rotRe_, rotIm_, 1);
  std::copy(to, to + top_, now_);
  phase_ += step_ * kBlock;
  phase_ -= std::floor(phase_);

  if (chiffEnv_ > kSilent) {
    for (float& x : made_) {
      x += chiffGain_ * chiffEnv_ * chiff_.run(noise());
      chiffEnv_ *= chiffStep_;
    }
  }
  const float windTo = windGain_ * rel_[0];
  if (wind_ != nullptr && (windTo > 0.0f || windNow_ > 0.0f)) {
    const float* n = wind_ + (windAt_ & (WindNoise::kLength - 1));
    const float step = (windTo - windNow_) / kBlock, from = windNow_;
    for (int j = 0; j < kBlock; ++j) made_[j] += (from + step * static_cast<float>(j)) * n[j];
  }
  windNow_ = windTo;
  windAt_ = (windAt_ & ~static_cast<uint32_t>(kBlock - 1)) + kBlock;
  left_ = kBlock;
}

bool PipeVoice::render(float* out, int n) {
  int done = 0;
  while (active_ && done < n) {
    if (left_ == 0) {
      // Over once the fundamental has fallen 80 dB.
      if (released_ && rel_[0] < kSilent) {
        active_ = false;
        break;
      }
      makeBlock();
    }
    const int m = std::min(left_, n - done);
    std::copy(made_ + kBlock - left_, made_ + kBlock - left_ + m, out + done);
    left_ -= m;
    done += m;
  }
  for (; done < n; ++done) out[done] = 0.0f;
  return active_;
}

}  // namespace mp::synth
