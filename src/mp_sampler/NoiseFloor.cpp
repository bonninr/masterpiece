#include "NoiseFloor.h"

#include "SampleCodec.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <cstdlib>
#include <memory>

namespace mp {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kFftSizes[] = {32, 64, 1024};

int bitLength(uint32_t v) { return v ? 32 - std::countl_zero(v) : 0; }

// A radix-2 FFT of one size with its Hann window, made once per thread.
class Fft {
public:
  explicit Fft(int n) : n_(n), tw_(static_cast<size_t>(n / 2)), rev_(static_cast<size_t>(n)),
                        win_(static_cast<size_t>(n)) {
    for (int i = 0; i < n / 2; ++i) {
      const double a = -2.0 * kPi * i / n;
      tw_[static_cast<size_t>(i)] = {static_cast<float>(std::cos(a)), static_cast<float>(std::sin(a))};
    }
    int bits = 0;
    while ((1 << bits) < n) ++bits;
    for (int i = 0; i < n; ++i) {
      int r = 0;
      for (int b = 0; b < bits; ++b)
        if (i & (1 << b)) r |= 1 << (bits - 1 - b);
      rev_[static_cast<size_t>(i)] = r;
    }
    for (int i = 0; i < n; ++i) {
      const double w = 0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / n);
      win_[static_cast<size_t>(i)] = static_cast<float>(w);
      windowPower_ += w * w;
    }
  }
  void run(std::complex<float>* a) const {
    for (int i = 0; i < n_; ++i) {
      const int j = rev_[static_cast<size_t>(i)];
      if (i < j) std::swap(a[i], a[j]);
    }
    for (int len = 2; len <= n_; len <<= 1) {
      const int half = len / 2, step = n_ / len;
      for (int i = 0; i < n_; i += len)
        for (int k = 0; k < half; ++k) {
          const auto w = tw_[static_cast<size_t>(k * step)];
          const auto u = a[i + k];
          const auto v = a[i + k + half] * w;
          a[i + k] = u + v;
          a[i + k + half] = u - v;
        }
    }
  }
  int size() const { return n_; }
  float window(int i) const { return win_[static_cast<size_t>(i)]; }
  double windowPower() const { return windowPower_; }

private:
  int n_;
  std::vector<std::complex<float>> tw_;
  std::vector<int> rev_;
  std::vector<float> win_;
  double windowPower_ = 0;
};

const Fft& fftOf(int n) {
  thread_local std::vector<std::unique_ptr<Fft>> made;
  for (const auto& f : made)
    if (f->size() == n) return *f;
  made.push_back(std::make_unique<Fft>(n));
  return *made.back();
}

// The lowest smoothed bin power of channels c0 and c0 + 1 (when `pair`) in
// the frames [b0, b1), for one FFT size. Two real channels go through one
// complex FFT.
void lowestBins(const int32_t* values, int64_t frames, int channels, int c0, bool pair, int64_t b0,
                int64_t b1, const Fft& fft, double rate, double lowest[2]) {
  const int n = fft.size();
  const int half = n / 2;
  const int top = std::min(half - 2, static_cast<int>(kNoiseFloorTopHz * n / rate));
  if (top < 2) return;
  thread_local std::vector<std::complex<float>> buf;
  thread_local std::vector<double> power[2];
  buf.resize(static_cast<size_t>(n));
  for (auto& p : power) p.assign(static_cast<size_t>(half), 0.0);
  int windows = 0;
  for (int64_t p = b0 - half; p < b1 - half + 1; p += half) {
    for (int i = 0; i < n; ++i) {
      const int64_t f = p + i;
      float l = 0, r = 0;
      if (f >= 0 && f < frames) {
        l = static_cast<float>(values[f * channels + c0]);
        if (pair) r = static_cast<float>(values[f * channels + c0 + 1]);
      }
      buf[static_cast<size_t>(i)] = {l * fft.window(i), r * fft.window(i)};
    }
    fft.run(buf.data());
    for (int k = 1; k < half; ++k) {
      const auto a = buf[static_cast<size_t>(k)];
      const auto b = std::conj(buf[static_cast<size_t>(n - k)]);
      power[0][static_cast<size_t>(k)] += std::norm((a + b) * 0.5f);
      power[1][static_cast<size_t>(k)] += std::norm((a - b) * 0.5f);
    }
    ++windows;
  }
  if (windows == 0) return;
  const double scale = 1.0 / (windows * fft.windowPower());
  for (int ch = 0; ch < (pair ? 2 : 1); ++ch) {
    const auto& P = power[ch];
    for (int k = 2; k <= top; ++k) {
      const double s = (0.25 * P[static_cast<size_t>(k - 1)] + 0.5 * P[static_cast<size_t>(k)] +
                        0.25 * P[static_cast<size_t>(k + 1)]) * scale;
      lowest[ch] = std::min(lowest[ch], s);
    }
  }
}

// Holds every shift within kNoiseFloorMaxStep of its neighbours, lowering
// only.
void limitSteps(std::vector<uint8_t>& s) {
  for (size_t i = 1; i < s.size(); ++i)
    s[i] = static_cast<uint8_t>(std::min<int>(s[i], s[i - 1] + kNoiseFloorMaxStep));
  for (size_t i = s.size(); i-- > 1;)
    s[i - 1] = static_cast<uint8_t>(std::min<int>(s[i - 1], s[i] + kNoiseFloorMaxStep));
}

}  // namespace

double lossyMarginDb(LossyLevel level) {
  return level == LossyLevel::Max ? kLossyMaxMarginDb : kLossyLightMarginDb;
}

const char* lossyLevelName(LossyLevel level) {
  switch (level) {
    case LossyLevel::Light: return "lossy-light";
    case LossyLevel::Max: return "lossy-max";
    default: return "lossless";
  }
}

double roundingNoisePower(int shift) {
  if (shift <= 0) return 0.0;
  const double step = std::ldexp(1.0, shift);
  return step * step / (shift > kNoiseFloorDitherAbove ? 4.0 : 12.0);
}

NoiseFloorPlan planNoiseFloor(const int32_t* values, uint64_t frames, int channels, int bitDepth,
                              double rate, double marginDb, const std::vector<LoopSeam>& seams) {
  NoiseFloorPlan plan;
  if (values == nullptr || frames == 0 || channels < 1) return plan;
  if (rate <= 0.0) rate = 48000.0;
  const auto total = static_cast<int64_t>(frames);
  const size_t blocks = static_cast<size_t>((total + kNoiseFloorBlock - 1) / kNoiseFloorBlock);
  plan.floor.assign(blocks, 0.0);
  plan.shifts.assign(blocks, 0);
  const double allowedGain = std::pow(10.0, -marginDb / 10.0);
  const int most = std::max(0, bitDepth - 2);

  for (size_t blk = 0; blk < blocks; ++blk) {
    const int64_t b0 = static_cast<int64_t>(blk) * kNoiseFloorBlock;
    const int64_t b1 = std::min<int64_t>(total, b0 + kNoiseFloorBlock);
    uint32_t peak = 0;
    for (int64_t i = b0 * channels; i < b1 * channels; ++i)
      peak = std::max(peak, static_cast<uint32_t>(std::abs(static_cast<int64_t>(values[i]))));
    // Silence, or a block too quiet to keep two bits of after any shift.
    const int cap = std::min(most, std::max(0, bitLength(peak) - 2));
    if (cap == 0) continue;

    double floor = 1e300;
    for (int c0 = 0; c0 < channels; c0 += 2) {
      const bool pair = c0 + 1 < channels;
      double lowest[2] = {1e300, 1e300};
      for (const int n : kFftSizes)
        lowestBins(values, total, channels, c0, pair, b0, b1, fftOf(n), rate, lowest);
      floor = std::min({floor, lowest[0], pair ? lowest[1] : 1e300});
    }
    if (floor >= 1e300) continue;
    plan.floor[blk] = floor;
    const double allowed = floor * allowedGain;
    int s = 0;
    while (s < 31 && roundingNoisePower(s + 1) <= allowed) ++s;
    plan.shifts[blk] = static_cast<uint8_t>(std::clamp(s - kNoiseFloorSafetyBits, 0, cap));
  }

  // The seams: both sides of a loop's jump take the lower shift, and the
  // steps are held again, until nothing changes. Shifts only go down, so it
  // ends.
  limitSteps(plan.shifts);
  for (bool changed = true; changed;) {
    changed = false;
    for (const auto& [start, end] : seams) {
      if (start < 0 || end <= start || end > total) continue;
      const size_t a = static_cast<size_t>(start / kNoiseFloorBlock);
      const size_t b = static_cast<size_t>((end - 1) / kNoiseFloorBlock);
      const uint8_t s = std::min(plan.shifts[a], plan.shifts[b]);
      if (plan.shifts[a] != s || plan.shifts[b] != s) {
        plan.shifts[a] = plan.shifts[b] = s;
        changed = true;
      }
    }
    if (changed) limitSteps(plan.shifts);
  }
  return plan;
}

void applyNoiseFloorShifts(int32_t* values, uint64_t frames, int channels, int bitDepth,
                           const std::vector<uint8_t>& shifts) {
  const auto lo = static_cast<int64_t>(codecSampleMin(bitDepth));
  const auto hi = static_cast<int64_t>(codecSampleMax(bitDepth));
  uint32_t state = 0x9E3779B9u ^ static_cast<uint32_t>(frames) ^ (static_cast<uint32_t>(channels) << 28);
  const auto next = [&state] {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
  };
  const auto total = static_cast<int64_t>(frames);
  for (size_t blk = 0; blk < shifts.size(); ++blk) {
    const int s = shifts[blk];
    if (s == 0) continue;
    const int64_t b0 = static_cast<int64_t>(blk) * kNoiseFloorBlock;
    const int64_t b1 = std::min<int64_t>(total, b0 + kNoiseFloorBlock);
    const int64_t step = int64_t{1} << s;
    const int64_t mask = step - 1;
    // Within the width once multiplied back: the shift leaves at least two
    // bits, so the lowest count divides by the step.
    const int64_t yLo = lo >> s;
    const int64_t yHi = hi >> s;
    const bool dither = s > kNoiseFloorDitherAbove;
    for (int64_t i = b0 * channels; i < b1 * channels; ++i) {
      int64_t x = values[i];
      if (dither) x += static_cast<int64_t>(next() & static_cast<uint32_t>(mask)) -
                       static_cast<int64_t>(next() & static_cast<uint32_t>(mask));
      const int64_t y = (x + (step >> 1)) >> s;  // floor((x + step/2) / step)
      values[i] = static_cast<int32_t>(std::clamp(y, yLo, yHi));
    }
  }
}

} // namespace mp
