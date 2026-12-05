#include "RateStage.h"

#include "Analysis.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numeric>

namespace cb {

namespace {

double besselI0(double x) {
  double sum = 1.0, term = 1.0;
  for (int k = 1; k < 60; ++k) {
    term *= (x / (2.0 * k)) * (x / (2.0 * k));
    sum += term;
    if (term < 1e-14 * sum) break;
  }
  return sum;
}

}  // namespace

int chooseRate(const int32_t* pcm, int64_t frames, int channels, double thresholdDb) {
  if (frames < 64) return 48000;
  uint32_t peak = 0;
  for (int64_t i = 0; i < frames * channels; ++i) peak = std::max<uint32_t>(peak, static_cast<uint32_t>(std::abs(pcm[i])));
  if (peak == 0) return 12000;
  int N = 8192;
  while (N > frames) N >>= 1;
  std::vector<double> hann(static_cast<size_t>(N));
  double sw2 = 0;
  for (int i = 0; i < N; ++i) {
    hann[static_cast<size_t>(i)] = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * (i + 0.5) / N);
    sw2 += hann[static_cast<size_t>(i)] * hann[static_cast<size_t>(i)];
  }
  // At most 96 windows, spread evenly.
  const int64_t last = frames - N;
  const int64_t windows = std::min<int64_t>(96, last / (N / 2) + 1);
  std::vector<double> power(static_cast<size_t>(N / 2), 0.0);
  std::vector<std::complex<double>> a(static_cast<size_t>(N));
  for (int c = 0; c < channels; ++c)
    for (int64_t w = 0; w < windows; ++w) {
      const int64_t start = windows > 1 ? last * w / (windows - 1) : 0;
      for (int i = 0; i < N; ++i)
        a[static_cast<size_t>(i)] = pcm[(start + i) * channels + c] * hann[static_cast<size_t>(i)];
      fft(a);
      for (int k = 1; k < N / 2; ++k) power[static_cast<size_t>(k)] += std::norm(a[static_cast<size_t>(k)]);
    }
  const double norm = 2.0 / (static_cast<double>(N) * sw2 * static_cast<double>(windows * channels));
  const double peakPow = static_cast<double>(peak) * static_cast<double>(peak);
  int chosen = 48000;
  for (const int rate : {32000, 24000, 16000, 12000}) {
    const double fc = 0.9 * rate / 2.0;
    const int k0 = static_cast<int>(std::ceil(fc * N / 48000.0));
    double hf = 0;
    for (int k = k0; k < N / 2; ++k) hf += power[static_cast<size_t>(k)];
    hf *= norm;
    if (10.0 * std::log10(hf / peakPow + 1e-30) < -thresholdDb) chosen = rate;
    else break;
  }
  return chosen;
}

std::vector<int32_t> resample(const int32_t* pcm, int64_t frames, int channels, int outRate, int64_t& outFrames) {
  const int inRate = 48000;
  const int g = std::gcd(inRate, outRate);
  const int L = outRate / g, M = inRate / g;  // output m at input position m * M / L
  outFrames = (frames * L + M - 1) / M;
  const double nyq = outRate / 2.0;
  const double fcn = 0.95 * nyq / inRate;  // cutoff, cycles per input sample
  const double delta = 0.1 * nyq / inRate;  // transition width
  const double A = 100.0;
  const double beta = 0.1102 * (A - 8.7);
  const int half = static_cast<int>(std::ceil((A - 8.0) / (2.285 * 2.0 * 3.14159265358979323846 * delta) / 2.0)) + 1;
  // One kernel per output phase: taps at input offsets -half+1 .. half around floor(position).
  std::vector<std::vector<float>> kernels(static_cast<size_t>(L), std::vector<float>(static_cast<size_t>(2 * half)));
  const double i0b = besselI0(beta);
  for (int ph = 0; ph < L; ++ph) {
    const double frac = static_cast<double>(ph) / L;
    double sum = 0;
    for (int j = 0; j < 2 * half; ++j) {
      const double t = (j - half + 1) - frac;  // input sample (n0 + j - half + 1) relative to the position
      const double r = t / half;
      const double wk = std::fabs(r) < 1.0 ? besselI0(beta * std::sqrt(1.0 - r * r)) / i0b : 0.0;
      const double x = 2.0 * fcn * t;
      const double sinc = std::fabs(x) < 1e-12 ? 1.0 : std::sin(3.14159265358979323846 * x) / (3.14159265358979323846 * x);
      const double h = 2.0 * fcn * sinc * wk;
      kernels[static_cast<size_t>(ph)][static_cast<size_t>(j)] = static_cast<float>(h);
      sum += h;
    }
    // Unit gain at DC for every phase.
    for (auto& v : kernels[static_cast<size_t>(ph)]) v = static_cast<float>(v / sum);
  }
  std::vector<int32_t> out(static_cast<size_t>(outFrames) * static_cast<size_t>(channels));
  std::vector<float> in(static_cast<size_t>(frames + 2 * half + 2) * static_cast<size_t>(channels), 0.0f);
  // Padded with zeros before and after; the float holds a 24-bit count exactly.
  for (int64_t i = 0; i < frames * channels; ++i) in[static_cast<size_t>(half * channels + i)] = static_cast<float>(pcm[i]);
  for (int64_t m = 0; m < outFrames; ++m) {
    const int64_t pos = m * M;
    const int64_t n0 = pos / L;
    const auto& k = kernels[static_cast<size_t>(pos % L)];
    for (int c = 0; c < channels; ++c) {
      double acc = 0;
      const float* src = in.data() + static_cast<size_t>((n0 + 1) * channels + c);  // n0 - half + 1 + half
      for (int j = 0; j < 2 * half; ++j) acc += static_cast<double>(k[static_cast<size_t>(j)]) * src[static_cast<size_t>(j) * static_cast<size_t>(channels)];
      out[static_cast<size_t>(m * channels + c)] = static_cast<int32_t>(std::clamp<long long>(std::llround(acc), -8388608LL, 8388607LL));
    }
  }
  return out;
}

}  // namespace cb
