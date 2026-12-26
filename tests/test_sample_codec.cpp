// Masterpiece tests -- the sample codec interface (#447).
//
// Every codec in the registry is given the same two tests: a bit-exact
// round trip over the signals and the widths an organ sample is made of,
// and damage that is reported instead of being decoded into rubbish. The
// tests loop over the registry, so a codec that is added later cannot
// skip them.
#include "MpTest.h"

#ifdef MP_TEST_HAS_SAMPLER
#include "../src/mp_sampler/SampleCodec.h"
#include "../src/mp_sampler/SplitRice.h"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using mp::test::Category;

#ifdef MP_TEST_HAS_SAMPLER

namespace {

// The signals a codec has to survive: the worst case (noise), the empty
// case (silence), and the two a real organ sample is made of (a square
// wave at full scale and a sine).
enum class Signal { Noise, Silence, Square, Sine };

// Interleaved samples of the given signal, at the given width.
std::vector<int32_t> makeSignal(Signal signal, size_t frames, int channels,
                                int bitDepth, uint32_t seed) {
  const int64_t low = mp::codecSampleMin(bitDepth);
  const int64_t high = mp::codecSampleMax(bitDepth);
  const uint64_t span = static_cast<uint64_t>(high - low + 1);
  std::mt19937 rng(seed);
  std::vector<int32_t> out(frames * static_cast<size_t>(channels));
  for (size_t f = 0; f < frames; ++f) {
    for (int c = 0; c < channels; ++c) {
      int64_t value = 0;
      switch (signal) {
      case Signal::Noise:
        value = low + static_cast<int64_t>(rng() % static_cast<uint32_t>(span));
        break;
      case Signal::Silence:
        value = 0;
        break;
      case Signal::Square:
        value = ((f / 16) % 2 == 0) ? high : low;
        break;
      case Signal::Sine: {
        const double phase = 2.0 * 3.141592653589793 *
                             (static_cast<double>(f) * 0.01 + 0.25 * c);
        const double v = std::sin(phase) * 0.9;
        value = static_cast<int64_t>(v * static_cast<double>(high));
        break;
      }
      }
      out[f * static_cast<size_t>(channels) + static_cast<size_t>(c)] =
          static_cast<int32_t>(value);
    }
  }
  return out;
}

// The widths a codec is given, taken from what it says it holds.
std::vector<int> widthsFor(const mp::CodecInfo& info) {
  std::vector<int> widths;
  for (int w : {16, 20, 24})
    if (w >= info.minBitDepth && w <= info.maxBitDepth) widths.push_back(w);
  return widths;
}

// The frames the round trip is tried at. The block sizes matter: a codec
// whose blocks are 4096 frames has to cope with a sample that ends
// exactly on a block, one that ends a frame short and one that ends a
// frame after.
const size_t kLengths[] = {1, 4095, 4096, 4097, 20000};

class CodecRoundTripTest : public mp::test::Test {
public:
  CodecRoundTripTest() : mp::test::Test("functional.codec.round-trip", Category::Functional) {}

  void run() override {
    const auto codecs = mp::CodecRegistry::instance().all();
    MP_CHECK(!codecs.empty(), "no codec is registered");
    for (mp::SampleCodec* codec : codecs) {
      const mp::CodecInfo& info = codec->info();
      for (int width : widthsFor(info)) {
        for (size_t frames : kLengths) {
          for (int channels : {1, 2}) {
            for (Signal signal : {Signal::Noise, Signal::Silence, Signal::Square,
                                  Signal::Sine}) {
              checkOne(*codec, info, width, frames, channels, signal);
            }
          }
        }
      }
    }
  }

private:
  void checkOne(mp::SampleCodec& codec, const mp::CodecInfo& info,
                int width, size_t frames, int channels, Signal signal) {
    const std::vector<int32_t> input =
        makeSignal(signal, frames, channels, width, 7u);
    const uint32_t blockFrames = info.blockFrames != 0 ? info.blockFrames : 0;

    std::vector<uint8_t> payload;
    mp::CodecError error = mp::CodecError::None;
    MP_CHECK(codec.encode(input.data(), frames, channels, width, blockFrames,
                          payload, &error),
             std::string("encode failed for ") + info.name + " at " +
                 std::to_string(width) + " bits: " +
                 mp::codecErrorText(error));

    std::vector<uint8_t> coded;
    MP_CHECK(mp::writeCodedSample(codec, frames, channels, width, blockFrames,
                                  payload, coded, &error),
             "writing the coded sample failed");

    mp::CodedHeader header;
    std::vector<uint8_t> readBack;
    MP_CHECK(mp::readCodedSample(coded.data(), coded.size(), header, readBack,
                                 &error),
             "reading the coded sample failed");
    MP_CHECK(header.id == info.id, "the coded sample names another codec");
    MP_CHECK(header.frames == frames, "the coded sample has the wrong length");
    MP_CHECK(header.channels == channels, "the coded sample has the wrong channels");
    MP_CHECK(header.bitDepth == width, "the coded sample has the wrong width");

    std::vector<int32_t> output(input.size(), 0);
    MP_CHECK(codec.decodeRange(readBack.data(), readBack.size(), header, 0,
                                frames, output.data(), &error),
             std::string("decode failed for ") + info.name + ": " +
                 mp::codecErrorText(error));
    for (size_t i = 0; i < input.size(); ++i)
      MP_CHECK(input[i] == output[i],
               std::string("the round trip is not exact for ") + info.name +
                   " at " + std::to_string(width) + " bits, frame " +
                   std::to_string(i / static_cast<size_t>(channels)));

    // A window from the middle, which is what a voice asks for.
    if (frames > 100) {
      const uint64_t first = frames / 3;
      const uint64_t count = frames / 4;
      std::vector<int32_t> window(static_cast<size_t>(count) *
                                      static_cast<size_t>(channels),
                                  0);
      MP_CHECK(codec.decodeRange(readBack.data(), readBack.size(), header, first,
                                 count, window.data(), &error),
               "decoding a window failed");
      for (uint64_t i = 0; i < count; ++i)
        for (int c = 0; c < channels; ++c) {
          const size_t at = static_cast<size_t>(i) * static_cast<size_t>(channels) +
                            static_cast<size_t>(c);
          const size_t from = static_cast<size_t>(first + i) *
                                  static_cast<size_t>(channels) +
                              static_cast<size_t>(c);
          MP_CHECK(input[from] == window[at],
                   "the window does not match the input");
        }
    }

    // Frames outside the sample are refused.
    std::vector<int32_t> beyond(4, 0);
    MP_CHECK(!codec.decodeRange(readBack.data(), readBack.size(), header, frames,
                                1, beyond.data(), &error),
             "frames outside the sample must be refused");
  }
};

class CodecDamageTest : public mp::test::Test {
public:
  CodecDamageTest() : mp::test::Test("functional.codec.damage", Category::Functional) {}

  void run() override {
    const auto codecs = mp::CodecRegistry::instance().all();
    MP_CHECK(!codecs.empty(), "no codec is registered");
    for (mp::SampleCodec* codec : codecs) {
      const mp::CodecInfo& info = codec->info();
      const int width = info.maxBitDepth;
      const size_t frames = 4096;
      const int channels = 2;
      const std::vector<int32_t> input =
          makeSignal(Signal::Noise, frames, channels, width, 3u);
      const uint32_t blockFrames = info.blockFrames != 0 ? info.blockFrames : 0;

      std::vector<uint8_t> payload;
      mp::CodecError error = mp::CodecError::None;
      MP_CHECK(codec->encode(input.data(), frames, channels, width, blockFrames,
                              payload, &error),
               "encode failed");
      std::vector<uint8_t> coded;
      MP_CHECK(mp::writeCodedSample(*codec, frames, channels, width, blockFrames,
                                    payload, coded, &error),
               "writing the coded sample failed");

      // Every byte damaged in turn. A damaged sample is either refused or
      // decodes to the same samples; it never decodes to something else.
      std::vector<uint8_t> damaged;
      std::vector<int32_t> output(input.size(), 0);
      size_t reported = 0;
      for (size_t at = 0; at < coded.size(); ++at) {
        damaged = coded;
        damaged[at] = static_cast<uint8_t>(damaged[at] ^ 0x5Au);
        mp::CodedHeader header;
        std::vector<uint8_t> readBack;
        if (!mp::readCodedSample(damaged.data(), damaged.size(), header,
                                 readBack, &error)) {
          ++reported;
          continue;
        }
        // The header survived, so the check over the payload did not
        // catch it: the payload has to be the same, or the codec has to
        // refuse it.
        if (readBack != payload) {
          MP_CHECK(!codec->decodeRange(readBack.data(), readBack.size(), header,
                                       0, frames, output.data(), &error),
                   "a damaged payload must not decode to something else");
          ++reported;
        }
      }
      MP_CHECK(reported > 0, "no damage was reported at all");

      // A sample cut short.
      for (size_t cut : {size_t{0}, size_t{1}, size_t{31}, size_t{32},
                         size_t{33}, coded.size() / 2, coded.size() - 1}) {
        damaged = coded;
        damaged.resize(cut);
        mp::CodedHeader header;
        std::vector<uint8_t> readBack;
        MP_CHECK(!mp::readCodedSample(damaged.data(), damaged.size(), header,
                                      readBack, &error),
                 "a cut-short sample must be refused");
      }

      // A header that is not one of ours.
      damaged = coded;
      damaged[0] = static_cast<uint8_t>('X');
      mp::CodedHeader header;
      std::vector<uint8_t> readBack;
      MP_CHECK(!mp::readCodedSample(damaged.data(), damaged.size(), header,
                                    readBack, &error),
               "a sample with the wrong magic must be refused");
      MP_CHECK(error == mp::CodecError::BadHeader,
               "a sample with the wrong magic must say so");

      // A codec nobody knows.
      damaged = coded;
      damaged[4] = 'Z';
      damaged[5] = 'Z';
      damaged[6] = 'Z';
      damaged[7] = 'Z';
      MP_CHECK(!mp::readCodedSample(damaged.data(), damaged.size(), header,
                                    readBack, &error),
               "a sample from an unknown codec must be refused");
      MP_CHECK(error == mp::CodecError::UnknownCodec,
               "a sample from an unknown codec must say so");
    }
  }
};

// The predictive delta codec's bytes, worked out by hand, so a change to the
// format cannot pass unseen: a cache written by one version is read by the
// next.
//
//   sample   prediction            difference   byte units    two-byte units
//   0        0                     0            01            01 00
//   10       0                     10           15            15 00
//   100      10 + (10 - 0) / 2     85           02 55         AB 00
//   -1000    100 + (100-10) / 2    -1145        EE 87         0F F7
class DeltaBytesTest : public mp::test::Test {
public:
  DeltaBytesTest() : mp::test::Test("functional.codec.delta-bytes", Category::Functional) {}

  void run() override {
    mp::SampleCodec* codec = mp::CodecRegistry::instance().find("PDLT");
    MP_CHECK(codec != nullptr, "the predictive delta codec is registered");
    if (codec == nullptr) return;
    MP_CHECK(codec->info().access == mp::CodecAccess::Sequential, "it decodes forward");
    const int32_t samples[] = {0, 10, 100, -1000};
    const std::vector<uint8_t> narrow = {0x01, 0x15, 0x02, 0x55, 0xEE, 0x87};
    const std::vector<uint8_t> wide = {0x01, 0x00, 0x15, 0x00, 0xAB, 0x00, 0x0F, 0xF7};
    std::vector<uint8_t> payload;
    mp::CodecError error = mp::CodecError::None;
    MP_CHECK(codec->encode(samples, 4, 1, 16, 0, payload, &error), "16 bits encode");
    MP_CHECK(payload == narrow, "16 bits: one-byte units, as worked out");
    MP_CHECK(codec->encode(samples, 4, 1, 24, 0, payload, &error), "24 bits encode");
    MP_CHECK(payload == wide, "24 bits: two-byte units, as worked out");
  }
};

// A voice keeps the decoder's state and carries on from it: the state saved
// half way and restored into another decoder gives the same samples as the
// decoder that went on.
class DeltaResumeTest : public mp::test::Test {
public:
  DeltaResumeTest() : mp::test::Test("functional.codec.delta-resume", Category::Functional) {}

  void run() override {
    mp::SampleCodec* codec = mp::CodecRegistry::instance().find("PDLT");
    MP_CHECK(codec != nullptr, "the predictive delta codec is registered");
    if (codec == nullptr) return;
    for (int width : {16, 24}) {
      const size_t frames = 20000;
      const int channels = 2;
      const std::vector<int32_t> input = makeSignal(Signal::Sine, frames, channels, width, 5u);
      std::vector<uint8_t> payload;
      mp::CodecError error = mp::CodecError::None;
      MP_CHECK(codec->encode(input.data(), frames, channels, width, 0, payload, &error), "encode");
      mp::CodedHeader header;
      header.id = codec->info().id;
      header.frames = frames;
      header.channels = channels;
      header.bitDepth = width;
      header.payloadBytes = static_cast<uint32_t>(payload.size());

      auto a = codec->createDecoder();
      auto b = codec->createDecoder();
      MP_CHECK(a != nullptr && b != nullptr, "a sequential codec gives a decoder");
      if (a == nullptr || b == nullptr) return;
      MP_CHECK(a->start(payload.data(), payload.size(), header, &error), "start");
      const uint64_t half = 7777;
      std::vector<int32_t> head(half * channels), restA((frames - half) * channels),
          restB((frames - half) * channels);
      MP_CHECK(a->decodeNext(half, head.data(), &error), "the first part");
      const std::vector<uint8_t> state = a->saveState();
      MP_CHECK(a->decodeNext(frames - half, restA.data(), &error), "the rest");
      MP_CHECK(a->framesDecoded() == frames, "every frame decoded");
      MP_CHECK(!a->decodeNext(1, restA.data(), &error) && error == mp::CodecError::BadRange,
               "a frame past the end is refused");

      MP_CHECK(b->start(payload.data(), payload.size(), header, &error), "start the second");
      MP_CHECK(b->restoreState(state, &error), "restore the saved state");
      MP_CHECK(b->framesDecoded() == half, "it carries on from the saved frame");
      MP_CHECK(b->decodeNext(frames - half, restB.data(), &error), "the rest from the state");
      MP_CHECK(restA == restB, "the same samples from the saved state");
      for (size_t i = 0; i < head.size(); ++i)
        MP_CHECK(head[i] == input[i], "the first part is the input");
      for (size_t i = 0; i < restA.size(); ++i)
        MP_CHECK(restA[i] == input[half * channels + i], "the rest is the input");
    }
  }
};

// What it is for: a slow, smooth wave takes less room than plain storage.
// A bass pipe's fundamental, 400 frames a period (120 Hz at 48 kHz) at
// -20 dB, against the plain bytes at the same width: the differences fit
// one byte at 16 bits and two at 24.
class DeltaRatioTest : public mp::test::Test {
public:
  DeltaRatioTest() : mp::test::Test("functional.codec.delta-ratio", Category::Functional) {}

  void run() override {
    mp::SampleCodec* codec = mp::CodecRegistry::instance().find("PDLT");
    MP_CHECK(codec != nullptr, "the predictive delta codec is registered");
    if (codec == nullptr) return;
    for (int width : {16, 24}) {
      const size_t frames = 48000;
      std::vector<int32_t> input(frames * 2);
      const double amplitude = 0.1 * static_cast<double>(mp::codecSampleMax(width));
      for (size_t f = 0; f < frames; ++f)
        for (size_t c = 0; c < 2; ++c)
          input[f * 2 + c] = static_cast<int32_t>(std::lround(
              amplitude * std::sin(2.0 * 3.141592653589793 * (static_cast<double>(f) / 400.0 + 0.25 * static_cast<double>(c)))));
      std::vector<uint8_t> payload;
      mp::CodecError error = mp::CodecError::None;
      MP_CHECK(codec->encode(input.data(), frames, 2, width, 0, payload, &error), "encode");
      const double plain = static_cast<double>(frames) * 2.0 * (width == 16 ? 2.0 : 3.0);
      const double ratio = static_cast<double>(payload.size()) / plain;
      std::printf("    predictive delta, a 120 Hz tone at %d bits: %.1f %% of plain\n", width, 100.0 * ratio);
      MP_CHECK(ratio < 0.75, "a smooth wave takes less than three quarters of plain storage");
    }
  }
};

// Split Rice's bytes for one mono 16-bit frame of value 5, worked out by
// hand, so a change to the format cannot pass unseen.
//
// Order 0 costs least: no history, and the residual is the sample, zigzagged
// to 10. The one group of 256 (the frame and 255 of padding) takes k = 0: 256
// unary ones and a q of 10 cost 266 bits, against 517 for k = 1. So:
//
//   00                 stereo mode (mono)
//   00                 predictor order
//   00                 the group's k, 5 bits, padded to a byte
//                      no low bits at k = 0
//   00 FC FF x31 03    the unary stream: ten zeros and a one for the frame,
//                      then a one for each of the 255 padding values: 266 bits
//   00 x6              padded to 40 bytes
//   00 x16             the stream's tail
class SplitRiceBytesTest : public mp::test::Test {
public:
  SplitRiceBytesTest() : mp::test::Test("functional.codec.split-rice-bytes", Category::Functional) {}

  void run() override {
    mp::SampleCodec* codec = mp::CodecRegistry::instance().find("SRIC");
    MP_CHECK(codec != nullptr, "split Rice is registered");
    if (codec == nullptr) return;
    MP_CHECK(codec->info().access == mp::CodecAccess::RandomAccess, "any block decodes on its own");
    MP_CHECK(codec->info().blockFrames == mp::kSplitRiceBlockFrames, "in blocks of 4096 frames");
    std::vector<uint8_t> expected = {0x00, 0x00, 0x00, 0x00, 0xFC};
    expected.insert(expected.end(), 31, 0xFF);
    expected.push_back(0x03);
    expected.insert(expected.end(), 6 + 16, 0x00);
    const int32_t sample = 5;
    mp::SplitRiceStream stream;
    mp::CodecError error = mp::CodecError::None;
    MP_CHECK(mp::encodeSplitRice(&sample, 1, 1, 16, stream, &error), "one frame encodes");
    MP_CHECK(stream.data == expected, "the bytes are as worked out");
    MP_CHECK(stream.blockOffsets == std::vector<uint32_t>{0}, "one block, at the start");
    std::vector<uint8_t> payload;
    MP_CHECK(codec->encode(&sample, 1, 1, 16, mp::kSplitRiceBlockFrames, payload, &error), "the codec encodes");
    std::vector<uint8_t> framed = {1, 0, 0, 0, 0, 0, 0, 0};
    framed.insert(framed.end(), expected.begin(), expected.end());
    MP_CHECK(payload == framed, "its payload is the block count, the offsets and the stream");
    int32_t back = 0;
    MP_CHECK(mp::decodeSplitRiceFrames(stream, 0, 1, &back, &error) && back == 5, "and it decodes to 5");
  }
};

// One mono 16-bit frame of value 5, light, byte for byte:
//
//   04                 mode: packed, mono
//   00                 predictor order 0
//   04 00 00           the widths of the four runs, 5 bits each: 4, 0, 0, 0
//   0A 00 x31          run 0: 64 values of 4 bits; the first is zigzag(5) = 10
//   00 x16             the stream's tail
class SplitRiceLightBytesTest : public mp::test::Test {
public:
  SplitRiceLightBytesTest() : mp::test::Test("functional.codec.split-rice-light-bytes", Category::Functional) {}

  void run() override {
    std::vector<uint8_t> expected = {0x04, 0x00, 0x04, 0x00, 0x00, 0x0A};
    expected.insert(expected.end(), 31 + 16, 0x00);
    const int32_t sample = 5;
    mp::SplitRiceStream stream;
    mp::CodecError error = mp::CodecError::None;
    MP_CHECK(mp::encodeSplitRice(&sample, 1, 1, 16, stream, &error, mp::SplitRiceLevel::Light),
             "one frame encodes light");
    MP_CHECK(stream.data == expected, "the bytes are as worked out");
    int32_t back = 0;
    MP_CHECK(mp::decodeSplitRiceFrames(stream, 0, 1, &back, &error) && back == 5, "and it decodes to 5");
    // A width past the run's bytes is a damaged block.
    stream.data[2] = 0x1F;
    MP_CHECK(!mp::decodeSplitRiceFrames(stream, 0, 1, &back, &error), "a damaged width fails");
  }
};

// The vector kernels give the plain kernels' numbers, block by block, on
// every signal and width, and on full-scale noise at 24 bits, whose groups
// take a k too wide for the vector unpack.
class SplitRiceKernelsTest : public mp::test::Test {
public:
  SplitRiceKernelsTest() : mp::test::Test("functional.codec.split-rice-kernels", Category::Functional) {}

  void run() override {
    const bool had = mp::splitRiceVectorKernels();
    std::printf("    split Rice: vector kernels %s on this machine\n", had ? "present" : "absent");
    mp::SplitRiceScratch scratch;
    for (auto level : {mp::SplitRiceLevel::Medium, mp::SplitRiceLevel::Light, mp::SplitRiceLevel::High,
                       mp::SplitRiceLevel::Max})
    for (int width : {8, 16, 20, 24})
      for (int channels : {1, 2})
        for (Signal signal : {Signal::Noise, Signal::Silence, Signal::Square, Signal::Sine}) {
          const size_t frames = 3 * mp::kSplitRiceBlockFrames + 1000;
          const auto input = makeSignal(signal, frames, channels, width, 11u);
          mp::SplitRiceStream stream;
          mp::CodecError error = mp::CodecError::None;
          MP_CHECK(mp::encodeSplitRice(input.data(), frames, channels, width, stream, &error, level), "encode");
          std::vector<int32_t> plain(mp::kSplitRiceBlockFrames * static_cast<size_t>(channels));
          std::vector<int32_t> fast(plain.size()), wide(plain.size());
          for (size_t b = 0; b < stream.blockCount(); ++b) {
            mp::setSplitRiceVectorKernels(false);
            MP_CHECK(mp::decodeSplitRiceBlock(stream, b, plain.data(), scratch, &error), "plain decode");
            mp::setSplitRiceVectorKernels(true);
            mp::setSplitRiceAvx2Kernels(false);
            MP_CHECK(mp::decodeSplitRiceBlock(stream, b, fast.data(), scratch, &error), "vector decode");
            mp::setSplitRiceAvx2Kernels(true);
            MP_CHECK(mp::decodeSplitRiceBlock(stream, b, wide.data(), scratch, &error), "AVX2 decode");
            const size_t n = static_cast<size_t>(stream.framesInBlock(b)) * static_cast<size_t>(channels);
            const size_t at = b * mp::kSplitRiceBlockFrames * static_cast<size_t>(channels);
            MP_CHECK(std::equal(plain.begin(), plain.begin() + static_cast<std::ptrdiff_t>(n), fast.begin()),
                     "the two kernels agree, block " + std::to_string(b) + " at " + std::to_string(width) + " bits");
            MP_CHECK(std::equal(plain.begin(), plain.begin() + static_cast<std::ptrdiff_t>(n), wide.begin()),
                     "and the AVX2 ones, block " + std::to_string(b) + " at " + std::to_string(width) + " bits");
            MP_CHECK(std::equal(plain.begin(), plain.begin() + static_cast<std::ptrdiff_t>(n),
                                input.begin() + static_cast<std::ptrdiff_t>(at)),
                     "and give the input back");
          }
        }
    mp::setSplitRiceVectorKernels(true);
    mp::setSplitRiceAvx2Kernels(true);
  }
};

// The values go into a voice's storage the same with the vector store and
// the plain one: three bytes each or 16-bit counts, for any count.
class SplitRiceStoreTest : public mp::test::Test {
public:
  SplitRiceStoreTest() : mp::test::Test("functional.codec.split-rice-store", Category::Functional) {}

  void run() override {
    std::mt19937 rng(5u);
    for (mp::ValueForm form : {mp::ValueForm::I16, mp::ValueForm::I24, mp::ValueForm::F32})
      for (size_t count : {size_t{0}, size_t{1}, size_t{7}, size_t{8}, size_t{13}, size_t{8192}}) {
        const bool wide = form != mp::ValueForm::I16;
        std::uniform_int_distribution<int32_t> d(wide ? -8388608 : -32768, wide ? 8388607 : 32767);
        std::vector<int32_t> v(count);
        for (auto& x : v) x = d(rng);
        const size_t bytes = count * mp::valueBytes(form);
        std::vector<unsigned char> plain(bytes + 16, 0xAA), fast(bytes + 16, 0xAA);
        mp::setSplitRiceVectorKernels(false);
        mp::storeSplitRiceValues(v.data(), count, form, plain.data());
        mp::setSplitRiceVectorKernels(true);
        mp::storeSplitRiceValues(v.data(), count, form, fast.data());
        const std::string label = std::to_string(count) + " " + std::to_string(mp::valueBytes(form)) + " bytes";
        MP_CHECK(std::equal(plain.begin(), plain.begin() + static_cast<std::ptrdiff_t>(bytes), fast.begin()),
                 label + ": the two stores agree");
        bool back = true;
        for (size_t i = 0; i < count && back; ++i) {
          int32_t x;
          if (form == mp::ValueForm::I24) {
            const int32_t u = plain[3 * i] | (plain[3 * i + 1] << 8) | (plain[3 * i + 2] << 16);
            x = (u ^ 0x800000) - 0x800000;
          } else if (form == mp::ValueForm::F32) {
            float f;
            std::memcpy(&f, plain.data() + 4 * i, 4);
            x = static_cast<int32_t>(f);
          } else {
            x = static_cast<int16_t>(plain[2 * i] | (plain[2 * i + 1] << 8));
          }
          back = x == v[i];
        }
        MP_CHECK(back, label + ": every value reads back");
      }
    mp::setSplitRiceVectorKernels(true);
  }
};

// The levels by name, as settings and the command line give them, and a
// 24-bit sample asked for at High or Max coded as Medium codes it.
class SplitRiceLevelsTest : public mp::test::Test {
public:
  SplitRiceLevelsTest() : mp::test::Test("functional.codec.split-rice-levels", Category::Functional) {}

  void run() override {
    for (auto level : {mp::SplitRiceLevel::Light, mp::SplitRiceLevel::Medium, mp::SplitRiceLevel::High,
                       mp::SplitRiceLevel::Max}) {
      mp::SplitRiceLevel back = mp::SplitRiceLevel::Light;
      const char* name = mp::splitRiceLevelName(level);
      MP_CHECK(mp::splitRiceLevelFromName(name, back) && back == level, std::string(name) + " reads back");
    }
    mp::SplitRiceLevel none = mp::SplitRiceLevel::Medium;
    MP_CHECK(!mp::splitRiceLevelFromName("full", none) && !mp::splitRiceLevelFromName(nullptr, none),
             "a name that is no level is refused");

    const uint64_t frames = 3 * mp::kSplitRiceBlockFrames + 100;
    std::vector<int32_t> input(frames * 2);
    std::mt19937 rng(9u);
    std::uniform_int_distribution<int32_t> noise(-300, 300);
    for (uint64_t f = 0; f < frames; ++f) {
      const int32_t tone = static_cast<int32_t>(2000000.0 * std::sin(0.013 * static_cast<double>(f)));
      input[2 * f] = tone + noise(rng);
      input[2 * f + 1] = tone / 2 + noise(rng);
    }
    mp::SplitRiceStream medium;
    MP_CHECK(mp::encodeSplitRice(input.data(), frames, 2, 24, medium), "medium codes");
    for (auto level : {mp::SplitRiceLevel::High, mp::SplitRiceLevel::Max}) {
      mp::SplitRiceStream s;
      MP_CHECK(mp::encodeSplitRice(input.data(), frames, 2, 24, s, nullptr, level), "24-bit codes");
      MP_CHECK(s.data == medium.data, std::string(mp::splitRiceLevelName(level)) + " at 24 bits is medium");
    }
  }
};

// High on pipe-like tones at 16 bits: a few harmonics and a little noise,
// at a period of 200 frames and of 200.5. The cycle stage codes them, the
// half-frame reference the second, they come back exact with every kernel,
// the first takes a tenth less than Medium at the least, and a damaged lag
// is refused.
class SplitRiceHighTest : public mp::test::Test {
public:
  SplitRiceHighTest() : mp::test::Test("functional.codec.split-rice-high", Category::Functional) {}

  static constexpr uint64_t kFrames = 5 * mp::kSplitRiceBlockFrames + 300;

  static std::vector<int32_t> tone(double period) {
    std::vector<int32_t> input(kFrames * 2);
    std::mt19937 rng(21u);
    std::normal_distribution<double> noise(0.0, 3.0);
    const double w = 2.0 * 3.14159265358979 / period;
    for (uint64_t f = 0; f < kFrames; ++f) {
      const double t = static_cast<double>(f);
      const double v = 9000.0 * std::sin(w * t) + 4000.0 * std::sin(2 * w * t + 0.3) +
                       2500.0 * std::sin(3 * w * t + 1.1) + 1200.0 * std::sin(5 * w * t + 2.0);
      input[2 * f] = static_cast<int32_t>(std::lround(v + noise(rng)));
      input[2 * f + 1] = static_cast<int32_t>(std::lround(0.8 * v + noise(rng)));
    }
    return input;
  }

  // Every block decodes to the input with the plain, SSE4.1 and AVX2 kernels.
  static bool exact(const mp::SplitRiceStream& s, const std::vector<int32_t>& input) {
    mp::SplitRiceScratch scratch;
    std::vector<int32_t> out(mp::kSplitRiceBlockFrames * 2);
    bool same = true;
    for (int kernels = 0; kernels < 3; ++kernels) {
      mp::setSplitRiceVectorKernels(kernels > 0);
      mp::setSplitRiceAvx2Kernels(kernels > 1);
      for (size_t b = 0; b < s.blockCount(); ++b) {
        same = same && mp::decodeSplitRiceBlock(s, b, out.data(), scratch);
        const size_t n = static_cast<size_t>(s.framesInBlock(b)) * 2;
        same = same && std::equal(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(n),
                                  input.begin() + static_cast<std::ptrdiff_t>(b * mp::kSplitRiceBlockFrames * 2));
      }
    }
    mp::setSplitRiceVectorKernels(true);
    mp::setSplitRiceAvx2Kernels(true);
    return same;
  }

  void run() override {
    const uint64_t frames = kFrames;
    const auto input = tone(200.0);
    mp::SplitRiceStream medium, high;
    MP_CHECK(mp::encodeSplitRice(input.data(), frames, 2, 16, medium), "medium codes");
    MP_CHECK(mp::encodeSplitRice(input.data(), frames, 2, 16, high, nullptr, mp::SplitRiceLevel::High),
             "high codes");
    std::printf("    a 240 Hz tone at 16 bits: medium %zu bytes, high %zu\n", medium.data.size(), high.data.size());
    MP_CHECK(high.data.size() * 10 < medium.data.size() * 9, "high takes a tenth less than medium");

    // The second block's first channel: its predictor byte follows the mode.
    const size_t first = high.blockOffsets[1] + 1;
    MP_CHECK(((high.data[first] >> 4) & 3) != 0, "the second block's first channel has a cycle");

    MP_CHECK(exact(high, input), "every block comes back exact with every kernel");

    // Half a frame off a whole period: some block takes the point between two.
    const auto between = tone(200.5);
    mp::SplitRiceStream halfway;
    MP_CHECK(mp::encodeSplitRice(between.data(), frames, 2, 16, halfway, nullptr, mp::SplitRiceLevel::High),
             "the 200.5-frame tone codes");
    bool half = false;
    for (size_t b = 0; b < halfway.blockCount(); ++b)
      half = half || ((halfway.data[halfway.blockOffsets[b] + 1] >> 6) & 1) != 0;
    MP_CHECK(half, "a block references half a frame between two");
    MP_CHECK(exact(halfway, between), "and comes back exact with every kernel");

    mp::SplitRiceScratch scratch;
    std::vector<int32_t> out(mp::kSplitRiceBlockFrames * 2);

    // A lag under eight is no block this codec writes.
    auto damaged = high;
    damaged.data[first + 1] = 3;
    damaged.data[first + 2] = 0;
    mp::CodecError error = mp::CodecError::None;
    MP_CHECK(!mp::decodeSplitRiceBlock(damaged, 1, out.data(), scratch, &error), "a lag of 3 is refused");
  }
};

// Max on resonant noise at 16 bits: white noise through three resonances
// at unrelated pitches, so no period repeats and the linear predictor has
// the spectrum to work on. Some channel takes one, every block comes back
// exact with every kernel, Max takes less than High, and a damaged
// predictor is refused. A pair at full scale, whose side needs 17 bits,
// comes back exact too.
class SplitRiceMaxTest : public mp::test::Test {
public:
  SplitRiceMaxTest() : mp::test::Test("functional.codec.split-rice-max", Category::Functional) {}

  void run() override {
    const uint64_t frames = SplitRiceHighTest::kFrames;
    std::vector<int32_t> input(frames * 2);
    std::mt19937 rng(33u);
    std::normal_distribution<double> noise(0.0, 1.0);
    // Cycles a frame, high in the band, where the fixed predictors lose.
    const double pitch[3] = {0.1931, 0.2773, 0.3619};
    double y[3][2][2] = {};
    for (uint64_t f = 0; f < frames; ++f) {
      double v[2] = {0.0, 0.0};
      for (int c = 0; c < 2; ++c) {
        const double drive = noise(rng);
        for (int k = 0; k < 3; ++k) {
          const double a1 = 2.0 * 0.997 * std::cos(2.0 * 3.14159265358979 * pitch[k]), a2 = -0.997 * 0.997;
          const double out = a1 * y[k][c][0] + a2 * y[k][c][1] + drive;
          y[k][c][1] = y[k][c][0];
          y[k][c][0] = out;
          v[c] += out;
        }
      }
      input[2 * f] = std::clamp(static_cast<int32_t>(std::lround(60.0 * v[0])), -32768, 32767);
      input[2 * f + 1] = std::clamp(static_cast<int32_t>(std::lround(60.0 * (0.7 * v[0] + 0.3 * v[1]))), -32768, 32767);
    }
    mp::SplitRiceStream high, max;
    MP_CHECK(mp::encodeSplitRice(input.data(), frames, 2, 16, high, nullptr, mp::SplitRiceLevel::High),
             "high codes");
    MP_CHECK(mp::encodeSplitRice(input.data(), frames, 2, 16, max, nullptr, mp::SplitRiceLevel::Max),
             "max codes");
    std::printf("    resonant noise at 16 bits: high %zu bytes, max %zu\n", high.data.size(), max.data.size());
    MP_CHECK(max.data.size() * 10 < high.data.size() * 9, "max takes a tenth less than high");

    // The second block's first channel: its predictor byte follows the mode.
    const size_t first = max.blockOffsets[1] + 1;
    MP_CHECK((max.data[first] & 0x80) != 0, "the second block's first channel has a linear predictor");
    MP_CHECK(SplitRiceHighTest::exact(max, input), "every block comes back exact with every kernel");

    mp::SplitRiceScratch scratch;
    std::vector<int32_t> out(mp::kSplitRiceBlockFrames * 2);
    mp::CodecError error = mp::CodecError::None;
    auto damaged = max;
    damaged.data[first] |= 0x40;
    MP_CHECK(!mp::decodeSplitRiceBlock(damaged, 1, out.data(), scratch, &error), "bit 6 beside a predictor is refused");
    damaged = max;
    damaged.data[first + 1] = 16;
    MP_CHECK(!mp::decodeSplitRiceBlock(damaged, 1, out.data(), scratch, &error), "a shift of 16 is refused");
    damaged = max;
    damaged.data[first] = 0x80 | 33;
    MP_CHECK(!mp::decodeSplitRiceBlock(damaged, 1, out.data(), scratch, &error), "33 taps are refused");

    // Full scale, the channels opposite: the side leaves 16 bits.
    std::vector<int32_t> loud(input.size());
    for (uint64_t f = 0; f < frames; ++f) {
      const int32_t v = std::clamp(input[2 * f] * 4, -32768, 32767);
      loud[2 * f] = v;
      loud[2 * f + 1] = v == -32768 ? 32767 : -v;
    }
    mp::SplitRiceStream wide;
    MP_CHECK(mp::encodeSplitRice(loud.data(), frames, 2, 16, wide, nullptr, mp::SplitRiceLevel::Max),
             "full scale codes");
    MP_CHECK(SplitRiceHighTest::exact(wide, loud), "and comes back exact with every kernel");
  }
};

// What it is for: a bass pipe's tone, as in the delta codec's test, takes
// under half the room of plain storage and less than the delta codec.
class SplitRiceRatioTest : public mp::test::Test {
public:
  SplitRiceRatioTest() : mp::test::Test("functional.codec.split-rice-ratio", Category::Functional) {}

  void run() override {
    mp::SampleCodec* rice = mp::CodecRegistry::instance().find("SRIC");
    mp::SampleCodec* delta = mp::CodecRegistry::instance().find("PDLT");
    MP_CHECK(rice != nullptr && delta != nullptr, "both codecs are registered");
    if (rice == nullptr || delta == nullptr) return;
    for (int width : {16, 24}) {
      const size_t frames = 48000;
      std::vector<int32_t> input(frames * 2);
      const double amplitude = 0.1 * static_cast<double>(mp::codecSampleMax(width));
      for (size_t f = 0; f < frames; ++f)
        for (size_t c = 0; c < 2; ++c)
          input[f * 2 + c] = static_cast<int32_t>(std::lround(
              amplitude * std::sin(2.0 * 3.141592653589793 * (static_cast<double>(f) / 400.0 + 0.25 * static_cast<double>(c)))));
      std::vector<uint8_t> ricePayload, deltaPayload;
      mp::CodecError error = mp::CodecError::None;
      MP_CHECK(rice->encode(input.data(), frames, 2, width, mp::kSplitRiceBlockFrames, ricePayload, &error), "encode");
      MP_CHECK(delta->encode(input.data(), frames, 2, width, 0, deltaPayload, &error), "delta encode");
      const double plain = static_cast<double>(frames) * 2.0 * (width == 16 ? 2.0 : 3.0);
      std::printf("    a 120 Hz tone at %d bits: split Rice %.1f %%, predictive delta %.1f %% of plain\n", width,
                  100.0 * static_cast<double>(ricePayload.size()) / plain,
                  100.0 * static_cast<double>(deltaPayload.size()) / plain);
      MP_CHECK(static_cast<double>(ricePayload.size()) < 0.5 * plain, "under half of plain storage");
      MP_CHECK(ricePayload.size() < deltaPayload.size(), "and smaller than predictive delta");
      mp::SplitRiceStream light;
      MP_CHECK(mp::encodeSplitRice(input.data(), frames, 2, width, light, &error, mp::SplitRiceLevel::Light),
               "light encode");
      std::printf("    the same tone light: %.1f %% of plain\n",
                  100.0 * static_cast<double>(light.data.size()) / plain);
      MP_CHECK(static_cast<double>(light.data.size()) < 0.6 * plain, "light: under 60 percent of plain storage");
    }
  }
};

// How fast a voice's blocks decode: frames a second on one thread, with the
// vector kernels and with the plain ones, on a stereo 24-bit signal shaped
// like a pipe (a tone and a little noise).
class SplitRiceSpeedTest : public mp::test::Test {
  // Ultra light without AVX2: its lanes on the plain path, light on four-wide
  // kernels.
  static constexpr double kUltraFloorWithoutAvx2 = 0.35;  // measured 0.47 on SSE4.1 (Xeon E5-1660 v3)

public:
  SplitRiceSpeedTest() : mp::test::Test("perf.codec.split-rice-decode", Category::Perf) {}

  void run() override {
    const size_t frames = 64 * mp::kSplitRiceBlockFrames;
    std::vector<int32_t> input(frames * 2);
    std::mt19937 rng(9u);
    std::uniform_int_distribution<int> noise(-200, 200);
    for (size_t f = 0; f < frames; ++f)
      for (size_t c = 0; c < 2; ++c)
        input[f * 2 + c] = static_cast<int32_t>(
            std::lround(400000.0 * std::sin(2.0 * 3.141592653589793 * (static_cast<double>(f) / 183.7 + 0.1 * static_cast<double>(c))))) +
                           noise(rng);
    mp::SplitRiceStream stream, light;
    MP_CHECK(mp::encodeSplitRice(input.data(), frames, 2, 24, stream), "encode");
    MP_CHECK(mp::encodeSplitRice(input.data(), frames, 2, 24, light, nullptr, mp::SplitRiceLevel::Light),
             "light encode");
    std::printf("    split Rice: %.1f %% of plain 24-bit, light %.1f %%\n",
                100.0 * static_cast<double>(stream.bytes()) / (static_cast<double>(frames) * 6.0),
                100.0 * static_cast<double>(light.bytes()) / (static_cast<double>(frames) * 6.0));
    // Coding speed per level: what an organ's load waits for.
    for (const auto level : {mp::SplitRiceLevel::UltraLight, mp::SplitRiceLevel::Light,
                             mp::SplitRiceLevel::Medium, mp::SplitRiceLevel::Adaptive}) {
      mp::SplitRiceStream s;
      const auto t0 = std::chrono::steady_clock::now();
      int rounds = 0;
      double seconds = 0.0;
      do {
        mp::encodeSplitRice(input.data(), frames, 2, 24, s, nullptr, level);
        ++rounds;
        seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
      } while (seconds < 0.5);
      std::printf("    %s encode: %.0f M frames/s\n", mp::splitRiceLevelName(level),
                  static_cast<double>(rounds) * static_cast<double>(frames) / seconds / 1e6);
    }
    mp::SplitRiceScratch scratch;
    std::vector<int32_t> out(mp::kSplitRiceBlockFrames * 2);
    auto rateOf = [&](const mp::SplitRiceStream& stream, bool useVector) {
      mp::setSplitRiceVectorKernels(useVector);
      const auto t0 = std::chrono::steady_clock::now();
      int rounds = 0;
      double seconds = 0.0;
      do {
        for (size_t b = 0; b < stream.blockCount(); ++b) mp::decodeSplitRiceBlock(stream, b, out.data(), scratch);
        ++rounds;
        seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
      } while (seconds < 0.5);
      return static_cast<double>(rounds) * static_cast<double>(frames) / seconds;
    };
    const double plain = rateOf(stream, false);
    const double fast = rateOf(stream, true);
    const double lightPlain = rateOf(light, false);
    const double lightFast = rateOf(light, true);
    mp::setSplitRiceVectorKernels(true);
    std::printf("    split Rice decode: %.0f M frames/s plain, %.0f M frames/s vector\n", plain / 1e6, fast / 1e6);
    std::printf("    light decode: %.0f M frames/s plain, %.0f M frames/s vector\n", lightPlain / 1e6,
                lightFast / 1e6);
    MP_CHECK(lightPlain > 0.0 && lightFast > 0.0, "light decodes");
    // The levels past Medium code 16 bits: the same signal at 16 bits, each
    // level's size and decode rate beside Medium's.
    {
      std::vector<int32_t> narrow(input.size());
      for (size_t i = 0; i < input.size(); ++i) narrow[i] = input[i] / 16;
      for (const auto level : {mp::SplitRiceLevel::Light, mp::SplitRiceLevel::Medium, mp::SplitRiceLevel::High,
                               mp::SplitRiceLevel::Max}) {
        mp::SplitRiceStream s;
        MP_CHECK(mp::encodeSplitRice(narrow.data(), frames, 2, 16, s, nullptr, level), "16-bit encode");
        std::printf("    %s at 16 bits: %.1f %% of plain 16-bit, decode %.0f M frames/s\n",
                    mp::splitRiceLevelName(level),
                    100.0 * static_cast<double>(s.bytes()) / (static_cast<double>(frames) * 4.0),
                    rateOf(s, true) / 1e6);
      }
    }
    // Ultra light (#1343): whole and half bytes, stereo in lanes.
    for (const auto level : {mp::SplitRiceLevel::UltraLight, mp::SplitRiceLevel::Adaptive}) {
      mp::SplitRiceStream s;
      MP_CHECK(mp::encodeSplitRice(input.data(), frames, 2, 24, s, nullptr, level), "aligned encode");
      const double rate = rateOf(s, true);
      std::printf("    %s: %.1f %% of plain 24-bit, %.0f M frames/s\n", mp::splitRiceLevelName(level),
                  100.0 * static_cast<double>(s.bytes()) / (static_cast<double>(frames) * 6.0), rate / 1e6);
      {
        // Straight into a voice's storage, three bytes a value, as the engine decodes a 24-bit sample.
        std::vector<unsigned char> store(mp::kSplitRiceBlockFrames * 2 * 4 + 64);
        const auto t0 = std::chrono::steady_clock::now();
        int rounds = 0;
        double seconds = 0.0;
        do {
          for (size_t b = 0; b < s.blockCount(); ++b) mp::decodeSplitRiceBlockInto(s, b, mp::ValueForm::I24, store.data(), scratch);
          ++rounds;
          seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        } while (seconds < 0.5);
        std::printf("    %s into float storage: %.0f M frames/s\n", mp::splitRiceLevelName(level),
                    static_cast<double>(rounds) * static_cast<double>(frames) / seconds / 1e6);
      }
      // Against light on the kernels the machine picks, and on each set it
      // can be made to take. The lanes have a kernel of their own with AVX2,
      // eight values at a time, and there ultra light is the faster; without
      // AVX2 they decode on the plain path while light keeps its four-wide
      // kernels, and ultra light is held to a floor under light.
      for (const bool avx2 : {true, false}) {
        mp::setSplitRiceAvx2Kernels(avx2);
        if (avx2 && !mp::splitRiceAvx2Kernels()) continue;
        const double lightRate = rateOf(light, true);
        const double ultraRate = rateOf(s, true);
        const bool eightWide = mp::splitRiceAvx2Kernels();
        const char* kernels = eightWide ? "AVX2" : mp::splitRiceVectorKernels() ? "SSE4.1" : "plain";
        std::printf("    %s kernels: light %.0f M frames/s, %s %.0f M frames/s (%.2fx)\n", kernels, lightRate / 1e6,
                    mp::splitRiceLevelName(level), ultraRate / 1e6, ultraRate / lightRate);
        const std::string what = std::string(mp::splitRiceLevelName(level)) + ", " + kernels + " kernels: ";
        if (eightWide)
          MP_CHECK(ultraRate > lightRate, what + "decodes faster than light");
        else
          MP_CHECK(ultraRate > kUltraFloorWithoutAvx2 * lightRate,
                   what + "decodes at least a third as fast as light");
      }
      mp::setSplitRiceAvx2Kernels(true);
    }
    mp::setSplitRiceVectorKernels(true);
    MP_CHECK(plain > 0.0 && fast > 0.0, "both decode");
    if (mp::splitRiceVectorKernels())
      MP_CHECK(fast > 0.8 * plain, "the vector kernels are no slower than the plain ones");
  }
};

} // namespace

// The tests register themselves, so they have to exist.
static CodecRoundTripTest g_codecRoundTrip;
static CodecDamageTest g_codecDamage;
static DeltaBytesTest g_deltaBytes;
static DeltaResumeTest g_deltaResume;
static DeltaRatioTest g_deltaRatio;
static SplitRiceBytesTest g_splitRiceBytes;
static SplitRiceLightBytesTest g_splitRiceLightBytes;
static SplitRiceKernelsTest g_splitRiceKernels;
static SplitRiceStoreTest g_splitRiceStore;
static SplitRiceLevelsTest g_splitRiceLevels;
static SplitRiceHighTest g_splitRiceHigh;
static SplitRiceMaxTest g_splitRiceMax;
static SplitRiceRatioTest g_splitRiceRatio;
static SplitRiceSpeedTest g_splitRiceSpeed;
// Ultra light (#1343): every block back exact, at 16 and 24
// bits, one and two channels, a short last block, and full-scale noise
// whose differences need the 32-bit width; a width code past the last is
// refused.
class SplitRiceAlignedTest : public mp::test::Test {
public:
  SplitRiceAlignedTest() : mp::test::Test("functional.codec.split-rice-aligned", Category::Functional) {}
  void run() override {
    std::mt19937 rng(5u);
    for (const auto level : {mp::SplitRiceLevel::UltraLight, mp::SplitRiceLevel::Adaptive})
      for (const int width : {16, 24})
        for (const int channels : {1, 2})
          for (const bool noise : {false, true}) {
            const uint64_t frames = 3 * mp::kSplitRiceBlockFrames + 777;
            const int64_t top = mp::codecSampleMax(width), bottom = mp::codecSampleMin(width);
            std::uniform_int_distribution<int64_t> any(bottom, top);
            std::vector<int32_t> in(static_cast<size_t>(frames) * static_cast<size_t>(channels));
            for (uint64_t f = 0; f < frames; ++f)
              for (int c = 0; c < channels; ++c)
                in[f * static_cast<uint64_t>(channels) + static_cast<uint64_t>(c)] = static_cast<int32_t>(
                    noise ? any(rng)
                          : std::lround(0.3 * static_cast<double>(top) *
                                        std::sin(static_cast<double>(f) / (37.3 + c))));
            const std::string label = std::string(mp::splitRiceLevelName(level)) + ", " + std::to_string(width) +
                                      " bits, " + std::to_string(channels) + (noise ? " channels, noise" : " channels, tone");
            mp::SplitRiceStream s;
            MP_CHECK(mp::encodeSplitRice(in.data(), frames, channels, width, s, nullptr, level), label + ": codes");
            MP_CHECK(level == mp::SplitRiceLevel::Adaptive ? mp::splitRiceIsAdaptive(s)
                                                           : (s.data[s.blockOffsets[0]] & 12) == 12,
                     label + ": packed as its level packs");
            mp::SplitRiceScratch scratch;
            std::vector<int32_t> out(mp::kSplitRiceBlockFrames * 2);
            // With the vector kernels and with the scalar ones ARM builds use.
            for (const bool vector : {true, false}) {
              mp::setSplitRiceVectorKernels(vector);
              bool exact = true;
              for (size_t b = 0; b < s.blockCount() && exact; ++b) {
                exact = mp::decodeSplitRiceBlock(s, b, out.data(), scratch);
                const size_t n = static_cast<size_t>(s.framesInBlock(b)) * static_cast<size_t>(channels);
                for (size_t i = 0; i < n && exact; ++i)
                  exact = out[i] == in[b * mp::kSplitRiceBlockFrames * static_cast<size_t>(channels) + i];
              }
              MP_CHECK(exact, label + (vector ? ", vector" : ", scalar") + ": every block back exact");
            }
            mp::setSplitRiceVectorKernels(true);
            if (!noise && channels == 2 && width == 24)
              std::printf("    %s, a 24-bit tone: %.1f %% of plain\n", mp::splitRiceLevelName(level),
                          100.0 * static_cast<double>(s.data.size()) / (static_cast<double>(frames) * 6.0));
          }
    // A width code of 7 says nothing: the block is refused.
    std::vector<int32_t> tone(mp::kSplitRiceBlockFrames);
    for (size_t i = 0; i < tone.size(); ++i) tone[i] = static_cast<int32_t>(i % 100);
    mp::SplitRiceStream s;
    MP_CHECK(mp::encodeSplitRice(tone.data(), tone.size(), 1, 16, s, nullptr, mp::SplitRiceLevel::UltraLight), "a ramp codes");
    const size_t codes = s.blockOffsets[0] + 2 + 4 * static_cast<size_t>(s.data[s.blockOffsets[0] + 1] & 15);
    s.data[codes] |= 7;
    mp::SplitRiceScratch scratch;
    std::vector<int32_t> out(mp::kSplitRiceBlockFrames);
    MP_CHECK(!mp::decodeSplitRiceBlock(s, 0, out.data(), scratch), "a width code of 7 is refused");
  }
};
static SplitRiceAlignedTest g_splitRiceAligned;

#endif // MP_TEST_HAS_SAMPLER
