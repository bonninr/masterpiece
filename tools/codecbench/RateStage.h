// Masterpiece codec benchmark (#1469): the "rate" candidate. Each sample is
// held at the lowest of 32, 24, 16 and 12 kHz that keeps what it has, and
// played through the engine's own pitch interpolation (the buffer carries
// its rate, so the decode costs nothing extra).
#pragma once

#include <cstdint>
#include <vector>

namespace cb {

// The lowest output rate (Hz) for a 48 kHz sample, from 48000, 32000, 24000,
// 16000, 12000: the energy above 0.9 of the new Nyquist (the transition band
// below it is the filter's) has to be `thresholdDb` under the sample's peak.
// "Level" is mean-square power, the peak is the squared peak count.
int chooseRate(const int32_t* pcm, int64_t frames, int channels, double thresholdDb);

// Resamples from 48000 to `outRate` (32000, 24000, 16000 or 12000) with a
// linear-phase Kaiser-windowed sinc (stopband from the Nyquist, about 100 dB
// down; passband flat to 0.9 of it). The output has ceil(frames * out / in)
// frames; output frame m sits at input position m * 48000 / outRate.
std::vector<int32_t> resample(const int32_t* pcm, int64_t frames, int channels, int outRate,
                              int64_t& outFrames);

}  // namespace cb
