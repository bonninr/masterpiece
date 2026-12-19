#include "SyntheticRoom.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <random>
#include <vector>

namespace mastersynth {
namespace {

// One second-order section, direct form I.
struct Biquad {
  double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
  double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
  double run(double x) {
    const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
    x2 = x1;
    x1 = x;
    y2 = y1;
    y1 = y;
    return y;
  }
};

// A low or high pass of quality q at f Hz.
Biquad pass(bool high, double f, double q, double rate) {
  const double w = juce::MathConstants<double>::twoPi * f / rate;
  const double c = std::cos(w);
  const double alpha = std::sin(w) / (2.0 * q);
  const double a0 = 1.0 + alpha;
  Biquad s;
  s.b0 = (high ? 1.0 + c : 1.0 - c) / 2.0 / a0;
  s.b1 = (high ? -(1.0 + c) : 1.0 - c) / a0;
  s.b2 = s.b0;
  s.a1 = -2.0 * c / a0;
  s.a2 = (1.0 - alpha) / a0;
  return s;
}

// The two sections of a fourth-order Butterworth filter.
constexpr double kButterQ[2] = {0.54119610014619701, 1.3065629648763766};

// Normal noise from the Mersenne twister, whose output the standard fixes:
// the same room on every computer and compiler.
class Noise {
public:
  explicit Noise(std::uint32_t seed) : rng_(seed) {}
  double uniform() { return (static_cast<double>(rng_()) + 0.5) / 4294967296.0; }
  double normal() {
    if (spare_) {
      spare_ = false;
      return next_;
    }
    double u = 0, v = 0, s = 0;
    do {
      u = 2.0 * uniform() - 1.0;
      v = 2.0 * uniform() - 1.0;
      s = u * u + v * v;
    } while (s >= 1.0 || s == 0.0);
    const double m = std::sqrt(-2.0 * std::log(s) / s);
    next_ = v * m;
    spare_ = true;
    return u * m;
  }

private:
  std::mt19937 rng_;
  bool spare_ = false;
  double next_ = 0;
};

struct Band {
  double low, high, decay;  // decay: share of the room's RT60
};
constexpr Band kBands[] = {
    {20, 250, 1.15}, {250, 1000, 1.0}, {1000, 4000, 0.8}, {4000, 8000, 0.55}, {8000, 20000, 0.35}};

}  // namespace

bool writeSyntheticRoom(const juce::File& out, double rate, double rt60) {
  const int n = static_cast<int>(rt60 * 1.4 * rate);
  const int pre = static_cast<int>(0.018 * rate);
  Noise noise(7);
  juce::AudioBuffer<float> ir(2, n);
  std::vector<double> tail(static_cast<size_t>(n));
  double peak = 0;
  std::vector<std::vector<double>> channels;
  for (int ch = 0; ch < 2; ++ch) {
    std::fill(tail.begin(), tail.end(), 0.0);
    for (const auto& b : kBands) {
      const double high = std::min(b.high, 0.45 * rate);
      Biquad f[4] = {pass(true, b.low, kButterQ[0], rate), pass(true, b.low, kButterQ[1], rate),
                     pass(false, high, kButterQ[0], rate), pass(false, high, kButterQ[1], rate)};
      // 60 dB down after rt60 * decay seconds.
      const double fall = std::exp(-6.908 / (rt60 * b.decay * rate));
      double gain = 1.0;
      for (int i = 0; i < n; ++i) {
        double x = noise.normal();
        for (auto& s : f) x = s.run(x);
        tail[static_cast<size_t>(i)] += x * gain;
        gain *= fall;
      }
    }
    // The diffuse field builds over 60 ms after the predelay.
    for (int i = 0; i < n; ++i)
      tail[static_cast<size_t>(i)] *= std::clamp((i - pre) / (0.06 * rate), 0.0, 1.0);
    // Eight early reflections between 8 and 70 ms, falling with their delay.
    const int quarter = std::min(n, pre + static_cast<int>(rate / 4));
    double sum = 0, sum2 = 0;
    for (int i = pre; i < quarter; ++i) {
      sum += tail[static_cast<size_t>(i)];
      sum2 += tail[static_cast<size_t>(i)] * tail[static_cast<size_t>(i)];
    }
    const double count = std::max(1, quarter - pre);
    const double spread = std::sqrt(std::max(0.0, sum2 / count - (sum / count) * (sum / count)));
    for (int k = 0; k < 8; ++k) {
      const double d = 0.008 + 0.062 * noise.uniform();
      const double sign = noise.uniform() < 0.5 ? -1.0 : 1.0;
      const auto at = static_cast<size_t>(d * rate);
      if (at < tail.size()) tail[at] += sign * 0.6 * std::exp(-d / 0.05) * spread;
    }
    for (const double v : tail) peak = std::max(peak, std::abs(v));
    channels.push_back(tail);
  }
  const double scale = peak > 0 ? 1.0 / (peak * 1.05) : 1.0;
  for (int ch = 0; ch < 2; ++ch)
    for (int i = 0; i < n; ++i)
      ir.setSample(ch, i, static_cast<float>(channels[static_cast<size_t>(ch)][static_cast<size_t>(i)] * scale));

  // Written beside, then moved in: a half-written room never loads.
  if (!out.getParentDirectory().createDirectory()) return false;
  const auto part = out.getSiblingFile(out.getFileName() + ".part");
  part.deleteFile();
  {
    auto stream = std::unique_ptr<juce::FileOutputStream>(part.createOutputStream());
    if (stream == nullptr || !stream->openedOk()) return false;
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(stream.get(), rate, 2, 24, {}, 0));
    if (writer == nullptr) return false;
    stream.release();  // the writer owns it now
    if (!writer->writeFromAudioSampleBuffer(ir, 0, n)) return false;
  }
  return part.moveFileTo(out) && out.existsAsFile();
}

}  // namespace mastersynth
