#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mp {

// The share of a signal's energy that lies above splitHz, in dB: the energy
// out of a 4th-order Butterworth high-pass at splitHz over the energy in.
// -200 for silence. The filter is two biquads (RBJ design at the signal's own
// rate) run in double over every channel. It starts from rest, so the first
// 64 frames of a signal longer than 256 settle it and are left out of both
// energies.
inline double highBandShare(const float* interleaved, int channels, int64_t frames,
                            double sampleRate, double splitHz) {
  if (interleaved == nullptr || channels < 1 || frames < 1 || sampleRate <= 0.0) return -200.0;
  const double pi = 3.14159265358979323846;
  const double w0 = 2.0 * pi * std::min(splitHz, 0.499 * sampleRate) / sampleRate;
  const double cw = std::cos(w0);
  const double sw = std::sin(w0);
  // The two sections of a 4th-order Butterworth: Q = 1 / (2 cos(pi/8)) and
  // 1 / (2 cos(3 pi/8)).
  const double qs[2] = {1.0 / (2.0 * std::cos(pi / 8.0)), 1.0 / (2.0 * std::cos(3.0 * pi / 8.0))};
  struct Section {
    double b0, b1, b2, a1, a2;
  } sec[2];
  for (int s = 0; s < 2; ++s) {
    const double alpha = sw / (2.0 * qs[s]);
    const double a0 = 1.0 + alpha;
    sec[s] = {(1.0 + cw) / 2.0 / a0, -(1.0 + cw) / a0, (1.0 + cw) / 2.0 / a0,
              -2.0 * cw / a0, (1.0 - alpha) / a0};
  }
  const int64_t settle = frames > 256 ? 64 : 0;
  double energyIn = 0.0;
  double energyOut = 0.0;
  for (int c = 0; c < channels; ++c) {
    double x1[2] = {0.0, 0.0}, x2[2] = {0.0, 0.0}, y1[2] = {0.0, 0.0}, y2[2] = {0.0, 0.0};
    for (int64_t f = 0; f < frames; ++f) {
      double v = static_cast<double>(interleaved[f * channels + c]);
      const double in = v;
      for (int s = 0; s < 2; ++s) {
        const double y = sec[s].b0 * v + sec[s].b1 * x1[s] + sec[s].b2 * x2[s] - sec[s].a1 * y1[s] -
                         sec[s].a2 * y2[s];
        x2[s] = x1[s];
        x1[s] = v;
        y2[s] = y1[s];
        y1[s] = y;
        v = y;
      }
      if (f >= settle) {
        energyIn += in * in;
        energyOut += v * v;
      }
    }
  }
  if (!(energyIn > 0.0) || !(energyOut > 0.0)) return -200.0;
  return std::max(-200.0, 10.0 * std::log10(energyOut / energyIn));
}

}  // namespace mp
