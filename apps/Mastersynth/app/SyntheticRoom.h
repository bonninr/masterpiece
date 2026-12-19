#pragma once

#include <juce_core/juce_core.h>

namespace mastersynth {

// Writes the synthetic room to `out`: a stereo impulse response, 24-bit WAV.
// Five bands of noise, each dying away at its own pace (the treble first,
// as air and walls take it), fading in after an 18 ms predelay, with eight
// early reflections between 8 and 70 ms. Every computer writes the same file.
// True when the file is there afterwards.
bool writeSyntheticRoom(const juce::File& out, double sampleRate = 48000.0, double rt60 = 2.6);

}  // namespace mastersynth
