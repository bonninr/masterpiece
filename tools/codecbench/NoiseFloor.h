// Masterpiece codec benchmark (#1469): the "nfloor" idea.
//
// For each block of frames, how many low bits can go before the rounding
// noise rises over the signal's own noise floor. Written from the idea, not
// from any encoder's code.
#pragma once

#include <cstdint>
#include <vector>

namespace cb {

constexpr int kNfloorBlock = 512;

// The shift (low bits dropped) for each block of kNfloorBlock frames, common
// to both channels.
//
// A block's noise floor is the lowest smoothed spectral level seen across
// Hann-windowed FFTs of 64, 256 and 1024 points at half overlap, over the
// bins between 20 Hz and 16 kHz, each bin averaged over the windows that
// touch the block and then over its two neighbours. In the same units a
// rounding to a step of 2^s is white noise of 2^(2s)/12 a bin. The largest
// s whose noise stays `marginDb` below the floor is the block's shift
// (negative margin: the noise may stand that far above it). It is never more
// than leaves two bits of the block's peak, and 0 for a block with no floor.

// How the floor is read and what it allows.
struct FloorRule {
  std::vector<int> sizes{64, 256, 1024};  // FFT lengths
  double marginDb = 0;                   // noise this far under the floor (negative: over)
  int safetyBits = 0;                    // taken off every shift
  int maxStep = 0;                       // the most a shift may differ from its neighbour; 0: any
};

std::vector<int> chooseNfloorShifts(const int32_t* pcm, int64_t frames, int channels, int rate,
                                    const FloorRule& rule);
std::vector<int> chooseNfloorShifts(const int32_t* pcm, int64_t frames, int channels, int rate,
                                    double marginDb);

}  // namespace cb
