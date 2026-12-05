#include "NoiseFloor.h"

#include "Codec.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <memory>

namespace cb {

namespace {

// An in-place radix-2 FFT of a fixed size, tables made once per thread.
class Fft {
public:
  explicit Fft(int n) : n_(n), tw_(static_cast<size_t>(n / 2)), rev_(static_cast<size_t>(n)) {
    for (int i = 0; i < n / 2; ++i) {
      const double a = -2.0 * 3.14159265358979323846 * i / n;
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

private:
  int n_;
  std::vector<std::complex<float>> tw_;
  std::vector<int> rev_;
};

const Fft& fftOf(int n) {
  thread_local std::vector<std::unique_ptr<Fft>> cache;
  for (const auto& f : cache)
    if (f->size() == n) return *f;
  cache.push_back(std::make_unique<Fft>(n));
  return *cache.back();
}

}  // namespace

std::vector<int> chooseNfloorShifts(const int32_t* pcm, int64_t frames, int channels, int rate,
                                    const FloorRule& rule) {
  const double marginDb = rule.marginDb;
  const int64_t blocks = (frames + kNfloorBlock - 1) / kNfloorBlock;
  std::vector<int> shifts(static_cast<size_t>(blocks), 0);

  std::vector<std::complex<float>> buf(1024);
  std::vector<float> win(1024), avg(1024), sm(1024);
  const double marginGain = std::pow(10.0, -marginDb / 10.0);

  for (int64_t blk = 0; blk < blocks; ++blk) {
    const int64_t b0 = blk * kNfloorBlock, b1 = std::min<int64_t>(frames, b0 + kNfloorBlock);
    uint32_t peak = 0;
    for (int64_t i = b0 * channels; i < b1 * channels; ++i)
      peak = std::max<uint32_t>(peak, static_cast<uint32_t>(std::abs(pcm[i])));
    const int cap = std::max(0, bitLength(peak) - 2);
    if (cap == 0) continue;

    double floorAll = 1e300;  // per-bin variance units, over channels, sizes and bins
    int perChannelWorst = 99;
    for (int c0 = 0; c0 < channels; c0 += 2) {
      const bool pair = c0 + 1 < channels;
      double floorPair[2] = {1e300, 1e300};
      for (const int S : rule.sizes) {
        const Fft& fft = fftOf(S);
        double sw2 = 0;
        for (int i = 0; i < S; ++i) {
          win[static_cast<size_t>(i)] = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * (i + 0.5) / S));
          sw2 += static_cast<double>(win[static_cast<size_t>(i)]) * win[static_cast<size_t>(i)];
        }
        const int half = S / 2;
        const int kLo = 1;
        const int kHi = std::min(half - 1, static_cast<int>(16000.0 * S / rate));
        std::vector<double> pw[2] = {std::vector<double>(static_cast<size_t>(half), 0.0),
                                     std::vector<double>(static_cast<size_t>(half), 0.0)};
        int windows = 0;
        for (int64_t p = b0 - half; p < b1 - half + 1; p += half) {
          for (int i = 0; i < S; ++i) {
            const int64_t f = p + i;
            float l = 0, r = 0;
            if (f >= 0 && f < frames) {
              l = static_cast<float>(pcm[f * channels + c0]);
              if (pair) r = static_cast<float>(pcm[f * channels + c0 + 1]);
            }
            buf[static_cast<size_t>(i)] = {l * win[static_cast<size_t>(i)], r * win[static_cast<size_t>(i)]};
          }
          fft.run(buf.data());
          for (int k = 1; k < half; ++k) {
            const auto a = buf[static_cast<size_t>(k)], b = std::conj(buf[static_cast<size_t>(S - k)]);
            const auto xl = (a + b) * 0.5f;
            const auto xr = (a - b) * 0.5f;  // times -j: only the magnitude is used
            pw[0][static_cast<size_t>(k)] += std::norm(xl);
            pw[1][static_cast<size_t>(k)] += std::norm(xr);
          }
          ++windows;
        }
        if (windows == 0) continue;
        for (int ch = 0; ch < (pair ? 2 : 1); ++ch) {
          auto& P = pw[ch];
          for (int k = 1; k < half; ++k) P[static_cast<size_t>(k)] /= windows * sw2;
          double lowest = 1e300;
          for (int k = std::max(kLo, 2); k <= std::min(kHi, half - 2); ++k) {
            const double s3 = 0.25 * P[static_cast<size_t>(k - 1)] + 0.5 * P[static_cast<size_t>(k)] +
                              0.25 * P[static_cast<size_t>(k + 1)];
            lowest = std::min(lowest, s3);
          }
          floorPair[ch] = std::min(floorPair[ch], lowest);
        }
      }
      for (int ch = 0; ch < (pair ? 2 : 1); ++ch) {
        floorAll = std::min(floorAll, floorPair[ch]);
        const double allowed = floorPair[ch] * marginGain;
        const double step = std::sqrt(12.0 * std::max(allowed, 0.0));
        const int s = step < 1.0 ? 0 : static_cast<int>(std::floor(std::log2(step)));
        perChannelWorst = std::min(perChannelWorst, s);
      }
    }
    (void)floorAll;
    shifts[static_cast<size_t>(blk)] = std::clamp(perChannelWorst - rule.safetyBits, 0, std::min(cap, 24));
  }
  if (rule.maxStep > 0) {
    for (size_t i = 1; i < shifts.size(); ++i) shifts[i] = std::min(shifts[i], shifts[i - 1] + rule.maxStep);
    for (size_t i = shifts.size(); i-- > 1;) shifts[i - 1] = std::min(shifts[i - 1], shifts[i] + rule.maxStep);
  }
  return shifts;
}

}  // namespace cb

namespace cb {

std::vector<int> chooseNfloorShifts(const int32_t* pcm, int64_t frames, int channels, int rate, double marginDb) {
  FloorRule rule;
  rule.marginDb = marginDb;
  return chooseNfloorShifts(pcm, frames, channels, rate, rule);
}

}  // namespace cb
