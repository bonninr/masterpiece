// Masterpiece -- split Rice coding: the lossless codec for samples held in
// memory and decoded as they play (#447).
//
// A sample is cut into blocks of 4096 frames. A block stands alone: it
// carries the samples before it that its predictor needs, so a voice can
// start decoding at any block, which is what a loop's jump back needs.
//
// Per block and channel the encoder takes the best fixed polynomial
// predictor of order 0 to 3 and keeps the residuals, zigzagged to unsigned
// values. A stereo block is held as left and right, or as left and side
// (left minus right), whichever is smaller. The residuals go in groups of
// 256 that share one Rice parameter k, and each value is split in two:
//
//   the low k bits, packed k bits a value, least significant bit first;
//   the rest, q = value >> k, as a unary code: q zero bits, then a one.
//
// That is the same number of bits as a Rice code, held in two streams. The
// packed bits are unpacked four values at a time, and the unary stream is
// turned into the positions of its ones a byte at a time, so the decoder
// has no per-value branch and no value waits for the one before it. On the
// two-core i3 the project measures on, that decodes a tenth of the Friesach
// set at 224 million frames a second, against 202 million for the delta
// coding GrandOrgue's sample cache uses; the bytes are a third of plain
// 24-bit storage.
//
// Block layout, little-endian:
//
//   u8      stereo mode: 0 left and right, 1 left and side, 2 side and
//           right, 3 mid and side; 0 for mono
//           (bit 2 set: the block is packed, below)
//   per channel: u8 predictor: the order (0 to 8) in bits 0 to 3, the
//           cycle gain in bits 4 and 5 and its half frame in bit 6 (below);
//           then, with a gain, u16 the cycle's lag; then order i32: the
//           samples before the block, newest first
//           (bit 7 set: a linear predictor, below)
//   per channel but the last: u32 the bytes of its body
//   per channel, its body:
//     the k of each group, 5 bits each, least significant bit first,
//       padded to a byte
//     the low bits, group after group, each group 32 * k bytes
//     the unary stream, padded to a multiple of 8 bytes
//
// The light level holds a block packed: the residuals of a predictor of
// order 0 to 2 at a fixed width per run of 64, with no unary part. The
// decoder unpacks them and nothing more. On 41 samples of a 24-bit set that
// decodes 509 million frames a second against 317 million for split Rice,
// for 7 % more bytes. A packed block sets bit 2 of the mode byte; its
// channel bodies are:
//
//     the width of each run, 5 bits each, least significant bit first,
//       padded to a byte
//     the values, run after run, each run 8 * width bytes
//
// The ultra light level (#1343) holds a block packed and aligned: bit 3 of
// the mode byte set as well as bit 2. A run's width is one of 0, 8, 12, 16,
// 20, 24 or 32 bits, as a 3-bit code (0 to 6), so the values are whole
// bytes (8, 16, 24, 32) or pairs of them in 3 or 5 bytes (12, 20). A mono
// block takes predictors of order 0 and 1; its channel body is:
//
//     the code of each run, 3 bits each, least significant bit first,
//       padded to a byte
//     the values, run after run, each run 8 * width bytes
//
// A stereo block is held in lanes, bit 4 of the mode byte set too: each
// group of 256 frames as eight lanes of 64 frames, first differences from
// each lane's frame before, so a decoder adds eight values a step and
// carries nothing from group to group. See encodeLanesBlock.
//
// The high level adds a cycle stage to split Rice: a pipe repeats itself
// every period, so a channel may hold its residuals less a share of the
// residual one period back, r[i] = e[i] - (e[i - lag] * g >> 2) from frame
// lag of the block on, with g 2, 3 or 4 (the gain bits 1, 2 or 3) and lag
// 8 or more. With the half-frame bit the reference is the point between two
// residuals, ((e[i - lag] + e[i - lag - 1]) * g >> 3) from frame lag + 1
// on, for a pipe whose period falls between whole frames. The reference
// stays inside the block, so every block still decodes alone, and the
// decoder undoes it eight values at a time. On 41 samples of a 24-bit set
// held at 16 bits, High takes the ratio against the recording from 5.60x
// to 7.30x and decodes in the same time as Medium:
// the extra pass costs what the smaller residuals save. The encoder finds
// the pipe's period once per sample and works about four times as long.
//
// The max level adds a linear predictor: a channel may predict each value
// from the 8, 16 or 32 before it, with coefficients fitted to the block by
// least squares. Its predictor byte has bit 7 set, the order (1 to 32) in
// bits 0 to 5 and bit 6 clear; then
//
//     u8 the shift (0 to 15)
//     order i16: the coefficients, the first for the value one back
//     order i16: the samples before the block, newest first
//
// and the values are x[i] = r[i] + (the sum of q[k - 1] * x[i - k], k 1 to
// the order, in 32-bit arithmetic that wraps) >> shift, with every x read
// back as 16 bits. Each value waits for the one before it, so the decoder
// takes what the values before a run of eight give as a vector dot product
// and the rest one value after another, both channels side by side. On the
// same 41 samples held at 16 bits, Max takes the ratio to 8.64x and decodes
// in about twice Medium's time; the encoder works half as long again as
// High's.
//
// The stream ends with 16 zero bytes, so the decoder's 16-byte reads never
// leave it.
//
// JUCE-free, like the rest of mp_sampler.
#pragma once

#include "AdaptivePack.h"
#include "SampleCodec.h"
#include "SampleMemory.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace mp {

inline constexpr uint32_t kSplitRiceBlockFrames = 4096;
inline constexpr int kSplitRiceMaxChannels = 2;
inline constexpr int kSplitRiceMinBitDepth = 8;
inline constexpr int kSplitRiceMaxBitDepth = 24;
// The frames that share one shift of a lossy stream (NoiseFloor.h).
inline constexpr uint32_t kSplitRiceShiftFrames = 512;

// A number no other stream made in this run has. A decoder that keeps
// decoded blocks knows a stream by it: once a stream is freed, its address
// can come back for another one.
uint64_t newSplitRiceSerial();

// One sample, coded.
struct SplitRiceStream {
  // What a voice asks of it in every block, in one cache line.
  uint64_t serial = newSplitRiceSerial();
  int channels = 0;
  int bitDepth = 0;
  uint64_t numFrames = 0;
  // Packed adaptively. Read here for every voice in every block: its first
  // block says so too, but that is seldom in the processor's cache. Set by
  // the encoder, and by splitRiceMark() on a stream filled from a file.
  bool adaptive = false;
  // The blocks one after another, then 16 zero bytes.
  SampleBytes data;
  // Where each block starts in `data`.
  std::vector<uint32_t> blockOffsets;
  // A lossy stream (#1477): per kSplitRiceShiftFrames frames, the bits the
  // coded values were shifted down by; the decoder shifts them back up.
  // Empty for a lossless stream, which decodes as it always has.
  std::vector<uint8_t> shifts;

  size_t blockCount() const { return blockOffsets.size(); }
  // The frames in a block: all of them but the last are full.
  uint32_t framesInBlock(size_t index) const;
  // What the sample costs in memory: what is held, used or not.
  size_t bytes() const {
    return data.capacity() + blockOffsets.capacity() * sizeof(uint32_t) + shifts.capacity();
  }
};

// The decoder's working memory, made once and kept: a voice decodes on the
// audio thread, which must not allocate.
struct SplitRiceScratch {
  SplitRiceScratch();
  std::vector<int32_t> marks;  // the unary stream's ones, per channel
  std::vector<int32_t> work;   // the residuals and each channel's values
  std::vector<int32_t> cycle;  // a cycle-coded channel's residuals, the whole block
  std::vector<int16_t> lpc;    // a channel with a linear predictor: its taps and values
  std::vector<int32_t> lossy;  // a lossy stream's block, before its shifts are undone
};

// How hard the encoder packs. Ultra light packs every block at a width of
// whole or half bytes per run, stereo in lanes, for the least work at
// decode, about 1.5x; Light packs every block at a fixed width per run,
// about 2x; Medium codes every block split Rice;
// High adds the cycle stage where it pays; Max adds the linear predictor.
// High and Max code samples of 16 bits or fewer; wider ones are coded
// Medium. Adaptive holds groups of 256 frames, each unpacked on its own as
// a voice reads it (AdaptivePack.h).
// How decoded values lie for a voice to read (#1343): as wide as the sample
// and no wider, so a coded sample reads the bytes a plain one does. 16-bit
// counts, 24-bit counts in three bytes, or floats for the tests.
enum class ValueForm : uint8_t { I16 = 2, I24 = 3, F32 = 4 };
inline size_t valueBytes(ValueForm f) { return static_cast<size_t>(f); }
inline ValueForm valueFormFor(int bitDepth) { return bitDepth <= 16 ? ValueForm::I16 : ValueForm::I24; }

enum class SplitRiceLevel : uint8_t { UltraLight, Light, Medium, High, Max, Adaptive };

// The level's name in settings and on the command line: "ultra-light",
// "light", "medium", "high", "max", "adaptive".
const char* splitRiceLevelName(SplitRiceLevel level);
// The level a name gives; false for a name that is none of them.
bool splitRiceLevelFromName(const char* name, SplitRiceLevel& level);

// Codes interleaved samples (frames * channels values, frame-major). One or
// two channels, 8 to 24 bits; every sample has to fit the width. `room` is
// memory to code in, kept from one sample to the next by who codes many: the
// stream then takes its own once, at the size it has.
bool encodeSplitRice(const int32_t* samples, uint64_t frames, int channels, int bitDepth,
                     SplitRiceStream& out, CodecError* error = nullptr,
                     SplitRiceLevel level = SplitRiceLevel::Medium, SampleBytes* room = nullptr);

// Decodes block `index`. `out` holds kSplitRiceBlockFrames * channels
// values: the block's frames come back interleaved, and a short last block
// leaves the rest as working space.
bool decodeSplitRiceBlock(const SplitRiceStream& stream, size_t index, int32_t* out,
                          SplitRiceScratch& scratch, CodecError* error = nullptr);

// Stores `count` decoded values in a voice's storage: the counts as 32-bit
// floats when `wide`, otherwise as 16-bit counts.
void storeSplitRiceValues(const int32_t* values, size_t count, ValueForm form, unsigned char* out);

// Decodes block `index` straight into a voice's storage, as
// storeSplitRiceValues would leave it, a group at a time: the block never
// lies whole as 32 bits.
bool decodeSplitRiceBlockInto(const SplitRiceStream& stream, size_t index, ValueForm form, unsigned char* out,
                              SplitRiceScratch& scratch, CodecError* error = nullptr);

// The frames of an ultra light stereo block that are coded on their own: a
// group can be decoded without the rest of its block.
inline constexpr int kSplitRiceGroupFrames = 256;
// Where a reader's next group lies, so that it is found with no walk over
// the widths of the groups before it.
struct SplitRiceGroupCursor {
  uint64_t serial = 0;
  int64_t group = -1;      // counted from the sample's start
  size_t valuesAt = 0;     // where its values start in the stream's data
};
// Whether the stream's blocks are coded in such groups: stereo, ultra light,
// lossless.
bool splitRiceHasGroups(const SplitRiceStream& stream);
// Sets what a stream says of itself, from its blocks.
void splitRiceMark(SplitRiceStream& stream);
inline bool splitRiceIsAdaptive(const SplitRiceStream& stream) { return stream.adaptive; }
// Decodes `count` groups from `group`, all of one block, into a voice's
// storage, exactly as decodeSplitRiceBlockInto() gives those frames. How many
// frames came in `frames`: fewer than the groups hold at the sample's end.
// False when the block is coded another way.
bool decodeSplitRiceGroups(const SplitRiceStream& stream, int64_t group, int count, ValueForm form,
                           unsigned char* out, SplitRiceScratch& scratch, SplitRiceGroupCursor& cursor,
                           int* frames);

// One group of an adaptive stream, as counts: kSplitRiceGroupFrames *
// channels values, whatever lies past the sample's end among them.
bool decodeSplitRiceGroup(const SplitRiceStream& stream, int64_t group, int32_t* out);

// Where group `group` of an adaptive stream lies, counted from the sample's
// start, and in `room` the bytes from there to the end of its block: what
// adaptiveAdd() reads. Null where there is none.
const uint8_t* splitRiceGroupAt(const SplitRiceStream& stream, int64_t group, uint32_t& room);
// The code adaptive groups are unpacked with on this machine.
AdaptiveCode splitRiceAdaptiveCode();

// Decodes `count` frames from `firstFrame`, the blocks that hold them only.
bool decodeSplitRiceFrames(const SplitRiceStream& stream, uint64_t firstFrame, uint64_t count,
                           int32_t* out, CodecError* error = nullptr);

// The codec in the registry, "SRIC". Its payload is the block count, the
// block offsets (u32 each) and the stream's data.
std::unique_ptr<SampleCodec> makeSplitRiceCodec();

// Whether the decoder runs its SSE4.1 kernels on this machine. The tests
// switch them off to compare the two; the switch does nothing where the
// machine has none.
bool splitRiceVectorKernels();
void setSplitRiceVectorKernels(bool on);
// Whether the vector kernels run eight values at a time, where the machine
// has AVX2. Off, they run four at a time.
bool splitRiceAvx2Kernels();
void setSplitRiceAvx2Kernels(bool on);

} // namespace mp
