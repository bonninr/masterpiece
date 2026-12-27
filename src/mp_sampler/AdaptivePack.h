// Masterpiece -- adaptive packing: samples held in the bits they need.
//
// A pipe's sound changes little from one sample to the next, and its quiet
// stretches hardly at all, while plain storage gives every sample 24 bits. A
// group of 256 frames is held as differences of the order, 0 to 5, that
// leaves the smallest numbers, in runs each as wide as its largest needs.
// Every count comes back exactly.
//
// A group stands alone and is unpacked as a voice reads it, with no store of
// unpacked blocks. What limits a small computer with thousands of voices is
// reading memory, and there is about a third as much to read.
//
// The group is held in four lanes, so that undoing the differences is one
// addition for four values: a stereo group as the left and right of its two
// halves, a mono one as its four quarters. All of it -- the bits, the sums
// and the storage's width -- is done in one pass, in registers.
//
// A group, little-endian:
//   u8      the order
//   4 u8    the bits of each run, 0 to 25
//   order x 4 of 3 bytes: the frame before each lane, then the one before that
//   the runs, a quarter of the group each: a value of each lane in turn,
//   least significant bit first
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

#include "SampleMemory.h"

namespace mp {

inline constexpr int kAdaptiveFrames = 256;
inline constexpr int kAdaptiveOrder = 5;
// What the unpacking may read past a group's end.
inline constexpr size_t kAdaptiveTail = 16;

// Adds a group to `out`. `v` is its 256 frames, interleaved, one or two
// channels of up to 24 bits, with the kAdaptiveOrder frames before it
// readable behind it: zeros at the sample's start, and past its end.
void adaptivePack(const int32_t* v, int channels, SampleBytes& out);

// Unpacks the group at `p` into 256 frames at `out`, in counts of
// `valueBytes` bytes: 2, 3 or 4, the low ones of each. Gives the bytes it
// took, or 0 when `size` bytes do not hold a group. kAdaptiveTail bytes past
// `size` have to be readable. The caller names the code to run: Vector needs
// NEON or SSE4.1, Avx2 a machine with AVX2.
enum class AdaptiveCode { Plain, Vector, Avx2 };
size_t adaptiveUnpack(const uint8_t* p, size_t size, int channels, int valueBytes, unsigned char* out,
                      AdaptiveCode code);

// Plays `count` groups, one after another from `p` on, straight into a sum at
// `level`: unpacked, scaled and added in one pass, with no store between. Each
// count goes in as float(count) * level: a stereo group's 256 frames as left,
// right, left, right, a mono one's as 256 numbers, group after group in `sum`.
// Gives where the next group lies, or null when the bytes before `end` do not
// hold these: nothing was added then. kAdaptiveTail bytes past `end` have to
// be readable.
inline constexpr int kAdaptiveMostGroups = 32;
const uint8_t* adaptiveAdd(const uint8_t* p, const uint8_t* end, int count, int channels, float level, float* sum,
                           AdaptiveCode code);
// The same groups as floats, as they are, a channel each: `l` and `r` take
// 256 frames a group. Where each group lies goes to `starts`.
const uint8_t* adaptiveHold(const uint8_t* p, const uint8_t* end, int count, int channels, float* l, float* r,
                            const uint8_t** starts, AdaptiveCode code);

// A count these groups reach at least, read from their heads alone: the counts
// they start from, or what their widest run cannot do without. Groups that
// adaptiveAdd() has played.
int32_t adaptiveReaches(const uint8_t* p, int count, int channels);

}  // namespace mp
