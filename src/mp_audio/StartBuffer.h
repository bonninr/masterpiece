#pragma once

#include <juce_core/juce_core.h>

namespace mp {

// The buffer a setup Masterpiece picks itself starts at: about 20 ms, safe
// from stutter on an ordinary sound card. The smallest size the device
// offers at 20 ms or more; with none that large, its largest; 0 when it
// lists none or the rate is unknown.
inline int safeStartBuffer(const juce::Array<int>& sizes, double sampleRate) {
  if (sizes.isEmpty() || sampleRate <= 0.0) return 0;
  const int wanted = static_cast<int>(sampleRate * 0.020 + 0.5);
  int best = 0, largest = 0;
  for (int size : sizes) {
    largest = juce::jmax(largest, size);
    if (size >= wanted && (best == 0 || size < best)) best = size;
  }
  return best > 0 ? best : largest;
}

}  // namespace mp
