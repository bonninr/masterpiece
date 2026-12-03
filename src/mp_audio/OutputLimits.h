// The one place that says how many outputs the mixer and the device can have
// (#1396). Every table sized by outputs takes its size from here: before, six
// classes each kept a number of their own, 32 or 64.
#pragma once

namespace mp {

// Device channels the program plays on: 64 is a 32-pair interface.
inline constexpr int kMaxOutputChannels = 64;
// Pairs of device channels: the limiter and the compressor work a pair at a time.
inline constexpr int kMaxOutputPairs = kMaxOutputChannels / 2;
// The mixer's outputs: one per device channel at most, each in mono.
inline constexpr int kMaxOutputs = kMaxOutputChannels;

}  // namespace mp
