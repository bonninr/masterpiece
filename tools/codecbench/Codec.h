// Masterpiece codec benchmark (#1469): one interface for every candidate.
//
// A codec turns 24-bit PCM counts (int32, interleaved, frame-major) into
// bytes, and a Decoder reads frames back out of those bytes the way a voice
// does: straight through, or after a jump to another frame (a loop's wrap).
// Everything here is JUCE-free, so the unit test and the speed run use it
// without an organ.
#pragma once

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace cb {

using Bytes = std::vector<uint8_t>;

// Reads one encoded sample. Not thread-safe; one per voice.
class Decoder {
public:
  virtual ~Decoder() = default;
  // The next read starts at this frame.
  virtual void seek(int64_t frame) = 0;
  // The next `n` frames, interleaved, as 24-bit counts; fewer at the end.
  virtual int64_t read(int64_t n, int32_t* out) = 0;
  int64_t frames() const { return frames_; }
  int channels() const { return channels_; }

protected:
  int64_t frames_ = 0;
  int channels_ = 0;
};

class Codec {
public:
  virtual ~Codec() = default;
  virtual std::string name() const = 0;
  // True when the codec returns the input to the bit at this quality.
  virtual bool lossless(double /*quality*/) const { return false; }
  // Empty when the codec cannot code this input (channels, rate).
  virtual Bytes encode(const int32_t* pcm, int64_t frames, int channels, int rate,
                       double quality) const = 0;
  virtual std::unique_ptr<Decoder> open(const uint8_t* bytes, size_t size) const = 0;
  // The mean number of low bits dropped per sample, from the stream; -1 when
  // the codec does not drop bits.
  virtual double meanShift(const uint8_t* /*bytes*/, size_t /*size*/) const { return -1.0; }

  // `n` frames from `start`, as the engine's loop jump asks for them.
  int64_t decodeBlock(const uint8_t* bytes, size_t size, int64_t start, int64_t n,
                      int32_t* out) const {
    auto d = open(bytes, size);
    if (!d) return 0;
    d->seek(start);
    return d->read(n, out);
  }
  // The whole sample.
  std::vector<int32_t> decodeAll(const Bytes& bytes) const {
    std::vector<int32_t> out;
    auto d = open(bytes.data(), bytes.size());
    if (!d) return out;
    out.resize(static_cast<size_t>(d->frames()) * static_cast<size_t>(d->channels()));
    d->seek(0);
    const int64_t got = d->read(d->frames(), out.data());
    out.resize(static_cast<size_t>(got) * static_cast<size_t>(d->channels()));
    return out;
  }
};

// Every codec: none, srice, bfp, bfp16, lowbit, qoa, adpcm, opus, wavpack.
std::unique_ptr<Codec> makeCodec(const std::string& name);
std::vector<std::string> codecNames();
// The levels a codec is measured at, highest quality first. The meaning of
// the number: bfp and lowbit, bits of mantissa; adpcm, bits per sample; opus,
// kbit/s per stereo pair; wavpack, bits per sample; none, qoa, srice: 0.
std::vector<double> ladder(const std::string& name);
// What the level means, for the tables.
const char* qualityUnit(const std::string& name);

// ---- small helpers shared by the codecs ---------------------------------

inline void put32(Bytes& b, uint32_t v) {
  for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>(v >> (8 * i)));
}
inline void put16(Bytes& b, uint32_t v) {
  b.push_back(static_cast<uint8_t>(v));
  b.push_back(static_cast<uint8_t>(v >> 8));
}
inline uint32_t get32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 |
         static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24;
}
inline uint32_t get16(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8;
}

// Every stream starts with the same nine bytes.
struct Header {
  uint32_t frames = 0;
  uint8_t channels = 0;
  uint32_t rate = 0;
  static constexpr size_t kSize = 9;
  void write(Bytes& b) const {
    put32(b, frames);
    b.push_back(channels);
    put32(b, rate);
  }
  bool read(const uint8_t* p, size_t size) {
    if (size < kSize) return false;
    frames = get32(p);
    channels = p[4];
    rate = get32(p + 5);
    return channels >= 1;
  }
};

inline int32_t clamp24(int64_t v) {
  return static_cast<int32_t>(v > 8388607 ? 8388607 : v < -8388608 ? -8388608 : v);
}

// The bits needed for a magnitude: 0 for 0, 1 for 1, 2 for 2..3 ...
inline int bitLength(uint32_t v) {
  int n = 0;
  while (v) {
    ++n;
    v >>= 1;
  }
  return n;
}

// Least significant bit first.
class BitWriter {
public:
  explicit BitWriter(Bytes& out) : out_(out) {}
  void put(uint32_t value, int bits) {
    acc_ |= static_cast<uint64_t>(value & ((bits >= 32) ? 0xFFFFFFFFu : ((1u << bits) - 1))) << n_;
    n_ += bits;
    while (n_ >= 8) {
      out_.push_back(static_cast<uint8_t>(acc_));
      acc_ >>= 8;
      n_ -= 8;
    }
  }
  void flush() {
    if (n_ > 0) {
      out_.push_back(static_cast<uint8_t>(acc_));
      acc_ = 0;
      n_ = 0;
    }
  }

private:
  Bytes& out_;
  uint64_t acc_ = 0;
  int n_ = 0;
};

// Reads `bits` at an absolute bit position; the stream must have 8 spare
// bytes after the last bit read, which every codec here guarantees.
inline uint32_t peekBits(const uint8_t* base, uint64_t bitPos, int bits) {
  uint64_t w;
  std::memcpy(&w, base + (bitPos >> 3), 8);
  return static_cast<uint32_t>((w >> (bitPos & 7)) & ((1ull << bits) - 1));
}

}  // namespace cb
