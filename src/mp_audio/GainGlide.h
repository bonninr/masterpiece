// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <cmath>

namespace mp {

// The master gain, moved without a step in the sound: a change of level
// glides over some 30 ms, where a jump between two blocks is heard as a click
// (#1810). A gain that stays is applied as it is.
class GainGlide {
public:
  // The next block starts at its gain, with nothing to glide from.
  void reset() { now_ = -1.0f; }

  void apply(juce::AudioBuffer<float>& buffer, float target, double sampleRate) {
    if (now_ < 0.0f || now_ == target) {
      now_ = target;
      buffer.applyGain(target);
      return;
    }
    const int n = buffer.getNumSamples();
    if (n <= 0) return;
    const double part = 1.0 - std::exp(-static_cast<double>(n) / (0.010 * juce::jmax(1.0, sampleRate)));
    float next = now_ + (target - now_) * static_cast<float>(part);
    if (std::abs(next - target) <= 0.001f * juce::jmax(target, 0.01f)) next = target;
    buffer.applyGainRamp(0, n, now_, next);
    now_ = next;
  }

private:
  float now_ = -1.0f;
};

}  // namespace mp
