#pragma once

#include <algorithm>
#include <cmath>

namespace mp {

// A high shelf (#815), as the audio EQ cookbook gives it: the boost above the
// transition frequency, half of it at that frequency. The definition states the
// transition's width as a percentage of the frequency; 100 % and wider take
// the cookbook's slope in proportion, 1 at 100 %, the steepest without a bump.
// The voice designs it at the engine's rate, and the load designs the same
// shelf at a sample's own rate when it filters the shelf into the frames.
inline void voicingShelfFigures(double sampleRate, double kHz, double widthPct, double db, float out[5]) {
  constexpr double kPi = 3.141592653589793;
  const double f0 = std::clamp(kHz * 1000.0, 20.0, 0.45 * sampleRate);
  const double slope = std::clamp(widthPct > 0.0 ? 100.0 / widthPct : 1.0, 0.05, 1.0);
  const double a = std::pow(10.0, db / 40.0);
  const double w0 = 2.0 * kPi * f0 / sampleRate;
  const double cw = std::cos(w0);
  const double alpha = std::sin(w0) / 2.0 * std::sqrt((a + 1.0 / a) * (1.0 / slope - 1.0) + 2.0);
  const double ra = 2.0 * std::sqrt(a) * alpha;
  const double b0 = a * ((a + 1.0) + (a - 1.0) * cw + ra);
  const double b1 = -2.0 * a * ((a - 1.0) + (a + 1.0) * cw);
  const double b2 = a * ((a + 1.0) + (a - 1.0) * cw - ra);
  const double a0 = (a + 1.0) - (a - 1.0) * cw + ra;
  const double a1 = 2.0 * ((a - 1.0) - (a + 1.0) * cw);
  const double a2 = (a + 1.0) - (a - 1.0) * cw - ra;
  out[0] = static_cast<float>(b0 / a0);
  out[1] = static_cast<float>(b1 / a0);
  out[2] = static_cast<float>(b2 / a0);
  out[3] = static_cast<float>(a1 / a0);
  out[4] = static_cast<float>(a2 / a0);
}

}  // namespace mp
