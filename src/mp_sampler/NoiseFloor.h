// Masterpiece -- the lossy levels of the sample compression (#1477).
//
// Before split Rice codes a sample, the noise-floor pass rounds away the low
// bits that lie under the recording's own noise. Per block of 512 frames:
//
//   the floor: the lowest smoothed spectral level of the block, over
//     Hann-windowed FFTs of 32, 64 and 1024 points at half overlap, each bin
//     averaged with its two neighbours, between the second bin and 16 kHz;
//   the shift: the most low bits whose rounding noise stays the level's
//     margin under that floor, less two bits of safety, and never more than
//     leaves two bits of the block's peak;
//   from block to block the shift changes by at most two;
//   the blocks on both sides of a loop seam take the same shift;
//   above four bits the rounding takes triangular dither, so the noise does
//     not follow the signal.
//
// The coded stream keeps the rounded values, a step of 2^shift each, divided
// by the step: split Rice codes smaller numbers, and the decoder multiplies
// them back (SplitRiceStream::shifts). Written from the idea; no other
// encoder's code.
//
// JUCE-free, like the rest of mp_sampler.
#pragma once

#include "SplitRice.h"

#include <cstdint>
#include <utility>
#include <vector>

namespace mp {

// None: lossless, as before there were lossy levels. Light and Max round
// away bits under the noise floor.
enum class LossyLevel : uint8_t { None, Light, Max };

inline constexpr int kNoiseFloorBlock = static_cast<int>(kSplitRiceShiftFrames);
// How far under the floor the rounding noise stays, per level (provisional,
// until listening tests confirm them).
inline constexpr double kLossyLightMarginDb = 6.0;
inline constexpr double kLossyMaxMarginDb = 0.0;
// Bits taken off every shift the floor allows.
inline constexpr int kNoiseFloorSafetyBits = 2;
// The most a shift differs from its neighbour's.
inline constexpr int kNoiseFloorMaxStep = 2;
// Shifts above this round with triangular dither.
inline constexpr int kNoiseFloorDitherAbove = 4;
// The analysis stops here: a recording's low-pass does not hold the shift at 0.
inline constexpr double kNoiseFloorTopHz = 16000.0;
// The split Rice level under a lossy level: the shifted values coded split
// Rice, which takes the most from the smaller numbers at the decode cost of
// the medium level.
inline constexpr SplitRiceLevel kLossyCodecLevel = SplitRiceLevel::Medium;

double lossyMarginDb(LossyLevel level);
const char* lossyLevelName(LossyLevel level);

// A loop: its first frame and the frame after its last.
using LoopSeam = std::pair<int64_t, int64_t>;

// Per block of kNoiseFloorBlock frames: the floor, as the power of one FFT
// bin in counts squared (white noise of variance v reads v), and the shift
// the level allows.
struct NoiseFloorPlan {
  std::vector<double> floor;
  std::vector<uint8_t> shifts;
};

// The rounding noise of a shift, in the floor's units: a step's square over
// 12 for plain rounding, over 4 with the dither.
double roundingNoisePower(int shift);

// The plan for interleaved counts (frames * channels, frame-major) of
// `bitDepth` bits at `rate`.
NoiseFloorPlan planNoiseFloor(const int32_t* values, uint64_t frames, int channels, int bitDepth,
                              double rate, double marginDb, const std::vector<LoopSeam>& seams);

// Rounds the counts in place to the plan's steps and leaves each divided by
// its step, within `bitDepth` once multiplied back. The dither is the same
// for the same counts, so a cache written twice is the same.
void applyNoiseFloorShifts(int32_t* values, uint64_t frames, int channels, int bitDepth,
                           const std::vector<uint8_t>& shifts);

} // namespace mp
