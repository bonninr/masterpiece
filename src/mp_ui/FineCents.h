// A tuning fader that is fine where tuning is done: 25 cents either way take
// four fifths of the travel, and the ends run on to the full range (D#1787).
#pragma once

#include <cmath>
#include <juce_gui_basics/juce_gui_basics.h>

namespace mp::ui {

inline constexpr double kFineCents = 25.0, kFineTravel = 0.8;

// -1..1 along the fader to cents, and back.
inline double centsAtTravel(double t, double limit) {
  const double a = std::abs(t);
  const double v = a <= kFineTravel ? kFineCents * a / kFineTravel
                                    : kFineCents + (limit - kFineCents) * (a - kFineTravel) / (1.0 - kFineTravel);
  return t < 0.0 ? -v : v;
}
inline double travelOfCents(double cents, double limit) {
  const double a = std::abs(cents);
  const double t = a <= kFineCents ? kFineTravel * a / kFineCents
                                   : kFineTravel + (1.0 - kFineTravel) * (a - kFineCents) / (limit - kFineCents);
  return cents < 0.0 ? -t : t;
}

inline void setFineCents(juce::Slider& s, double limit) {
  s.setNormalisableRange(juce::NormalisableRange<double>(
      -limit, limit, [limit](double, double, double p) { return centsAtTravel(2.0 * p - 1.0, limit); },
      [limit](double, double, double v) { return (travelOfCents(v, limit) + 1.0) / 2.0; },
      [limit](double, double, double v) { return juce::jlimit(-limit, limit, std::round(v * 10.0) / 10.0); }));
  s.setNumDecimalPlacesToDisplay(1);
}

}  // namespace mp::ui
