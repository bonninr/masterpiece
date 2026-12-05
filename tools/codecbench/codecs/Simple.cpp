// none (24-bit PCM, the reference), bfp and bfp16 (block floating point).
#include "../Codec.h"
#include "../Shaper.h"

#include <algorithm>
#include <cmath>

namespace cb {

namespace {

// ---- none ---------------------------------------------------------------
// Header, then three bytes a sample, little-endian, then 8 spare bytes.

class NoneDecoder final : public Decoder {
public:
  NoneDecoder(const uint8_t* p, const Header& h) : p_(p) {
    frames_ = h.frames;
    channels_ = h.channels;
  }
  void seek(int64_t f) override { pos_ = std::max<int64_t>(0, f); }
  int64_t read(int64_t n, int32_t* out) override {
    n = std::min(n, frames_ - pos_);
    if (n <= 0) return 0;
    const uint8_t* s = p_ + static_cast<size_t>(pos_) * static_cast<size_t>(channels_) * 3;
    const size_t count = static_cast<size_t>(n) * static_cast<size_t>(channels_);
    for (size_t i = 0; i < count; ++i) {
      const int32_t v = s[0] | (s[1] << 8) | (static_cast<int8_t>(s[2]) << 16);
      out[i] = v;
      s += 3;
    }
    pos_ += n;
    return n;
  }

private:
  const uint8_t* p_;
  int64_t pos_ = 0;
};

class NoneCodec final : public Codec {
public:
  explicit NoneCodec(const char* name = "none") : name_(name) {}
  std::string name() const override { return name_; }
  bool lossless(double) const override { return true; }
  Bytes encode(const int32_t* pcm, int64_t frames, int channels, int rate, double) const override {
    Bytes b;
    Header{static_cast<uint32_t>(frames), static_cast<uint8_t>(channels), static_cast<uint32_t>(rate)}.write(b);
    b.reserve(Header::kSize + static_cast<size_t>(frames * channels * 3) + 8);
    for (int64_t i = 0; i < frames * channels; ++i) {
      const int32_t v = pcm[i];
      b.push_back(static_cast<uint8_t>(v));
      b.push_back(static_cast<uint8_t>(v >> 8));
      b.push_back(static_cast<uint8_t>(v >> 16));
    }
    b.insert(b.end(), 8, 0);
    return b;
  }
  std::unique_ptr<Decoder> open(const uint8_t* bytes, size_t size) const override {
    Header h;
    if (!h.read(bytes, size)) return nullptr;
    return std::make_unique<NoneDecoder>(bytes + Header::kSize, h);
  }
private:
  std::string name_;
};

// ---- pcm16 ---------------------------------------------------------------
// Plain 16-bit PCM: the value rounded to 16 bits, two bytes a sample. The
// speed reference for the engine's 16-bit storage.

class Pcm16Decoder final : public Decoder {
public:
  Pcm16Decoder(const uint8_t* p, const Header& h) : p_(p) {
    frames_ = h.frames;
    channels_ = h.channels;
  }
  void seek(int64_t f) override { pos_ = std::max<int64_t>(0, f); }
  int64_t read(int64_t n, int32_t* out) override {
    n = std::min(n, frames_ - pos_);
    if (n <= 0) return 0;
    const size_t count = static_cast<size_t>(n) * static_cast<size_t>(channels_);
    const int16_t* s = reinterpret_cast<const int16_t*>(p_) + static_cast<size_t>(pos_) * static_cast<size_t>(channels_);
    for (size_t i = 0; i < count; ++i) out[i] = static_cast<int32_t>(s[i]) * 256;
    pos_ += n;
    return n;
  }

private:
  const uint8_t* p_;
  int64_t pos_ = 0;
};

class Pcm16Codec final : public Codec {
public:
  std::string name() const override { return "pcm16"; }
  Bytes encode(const int32_t* pcm, int64_t frames, int channels, int rate, double) const override {
    Bytes b;
    Header{static_cast<uint32_t>(frames), static_cast<uint8_t>(channels), static_cast<uint32_t>(rate)}.write(b);
    while (b.size() % 2) b.push_back(0);
    for (int64_t i = 0; i < frames * channels; ++i) put16(b, static_cast<uint32_t>(std::clamp((pcm[i] + 128) >> 8, -32768, 32767)));
    b.insert(b.end(), 8, 0);
    return b;
  }
  std::unique_ptr<Decoder> open(const uint8_t* bytes, size_t size) const override {
    Header h;
    if (!h.read(bytes, size)) return nullptr;
    return std::make_unique<Pcm16Decoder>(bytes + Header::kSize + 1, h);
  }
};

// ---- bfp ----------------------------------------------------------------
//
// Block floating point. A block is `block` frames of one channel. It holds
// one shared exponent s (5 bits) and `block` signed mantissas of N bits
// (quality = N, 6 to 24):
//
//   s = max(0, bitLength(peak) - (N - 1))      peak = largest magnitude
//   m = clamp(round(x / 2^s), -2^(N-1), 2^(N-1) - 1)
//   x' = m << s
//
// A block whose peak fits N bits is exact: the quiet tail of a release is
// held with the precision of its own level, not of the loudest note. Every
// block takes the same number of bits, 5 + block * N, so the block holding a
// frame is found by arithmetic and a loop jump decodes one block per channel.
// Blocks lie in order, the channels of one block side by side.
//
// Stream: Header, u8 N, blocks as a bit stream, 8 spare bytes.

class BfpDecoder final : public Decoder {
public:
  BfpDecoder(const uint8_t* bytes, size_t size, const Header& h, int block)
      : data_(bytes + Header::kSize + 1), block_(block) {
    (void)size;
    frames_ = h.frames;
    channels_ = h.channels;
    n_ = bytes[Header::kSize];
    bitsPerBlock_ = static_cast<uint64_t>(5 + block_ * n_);
    cache_.resize(static_cast<size_t>(block_ * channels_));
  }
  void seek(int64_t f) override { pos_ = std::max<int64_t>(0, f); }
  int64_t read(int64_t n, int32_t* out) override {
    n = std::min(n, frames_ - pos_);
    int64_t done = 0;
    while (done < n) {
      const int64_t blk = pos_ / block_;
      if (blk != cached_) decodeBlock(blk);
      const int off = static_cast<int>(pos_ % block_);
      const int take = static_cast<int>(std::min<int64_t>(n - done, block_ - off));
      std::memcpy(out + done * channels_, cache_.data() + static_cast<size_t>(off) * channels_,
                  sizeof(int32_t) * static_cast<size_t>(take) * static_cast<size_t>(channels_));
      done += take;
      pos_ += take;
    }
    return n;
  }

private:
  void decodeBlock(int64_t blk) {
    for (int c = 0; c < channels_; ++c) {
      uint64_t bit = (static_cast<uint64_t>(blk) * static_cast<uint64_t>(channels_) +
                      static_cast<uint64_t>(c)) * bitsPerBlock_;
      const int s = static_cast<int>(peekBits(data_, bit, 5));
      bit += 5;
      const uint32_t mask = (1u << n_) - 1;
      const uint32_t sign = 1u << (n_ - 1);
      for (int i = 0; i < block_; ++i) {
        uint32_t m = peekBits(data_, bit, n_) & mask;
        bit += static_cast<uint64_t>(n_);
        const int32_t v = static_cast<int32_t>((m ^ sign) - sign);
        cache_[static_cast<size_t>(i * channels_ + c)] = clamp24(static_cast<int64_t>(v) * (1 << s));
      }
    }
    cached_ = blk;
  }
  const uint8_t* data_;
  int block_, n_ = 0;
  uint64_t bitsPerBlock_ = 0;
  int64_t pos_ = 0, cached_ = -1;
  std::vector<int32_t> cache_;
};

class BfpCodec final : public Codec {
public:
  BfpCodec(int block, bool shaped) : block_(block), shaped_(shaped) {}
  std::string name() const override { return std::string(block_ == 16 ? "bfp16" : "bfp") + (shaped_ ? "-ns" : ""); }
  bool lossless(double q) const override { return q >= 24 && !shaped_; }
  Bytes encode(const int32_t* pcm, int64_t frames, int channels, int rate, double quality) const override {
    const int n = std::clamp(static_cast<int>(std::lround(quality)), 4, 24);
    Bytes b;
    Header{static_cast<uint32_t>(frames), static_cast<uint8_t>(channels), static_cast<uint32_t>(rate)}.write(b);
    b.push_back(static_cast<uint8_t>(n));
    BitWriter w(b);
    const int64_t blocks = (frames + block_ - 1) / block_;
    const int32_t lo = -(1 << (n - 1)), hi = (1 << (n - 1)) - 1;
    std::vector<Shaper> shapers(static_cast<size_t>(channels));
    for (int64_t blk = 0; blk < blocks; ++blk)
      for (int c = 0; c < channels; ++c) {
        uint32_t peak = 0;
        for (int i = 0; i < block_; ++i) {
          const int64_t f = blk * block_ + i;
          if (f >= frames) break;
          peak = std::max<uint32_t>(peak, static_cast<uint32_t>(std::abs(pcm[f * channels + c])));
        }
        const int s = std::max(0, bitLength(peak) - (n - 1));
        w.put(static_cast<uint32_t>(s), 5);
        for (int i = 0; i < block_; ++i) {
          const int64_t f = blk * block_ + i;
          int32_t m = 0;
          if (f < frames) {
            const int32_t x = pcm[f * channels + c];
            if (shaped_)
              m = shapers[static_cast<size_t>(c)].quantize(x, s, lo, hi);
            else
              m = s == 0 ? x : static_cast<int32_t>((static_cast<int64_t>(x) + (1LL << (s - 1))) >> s);
            m = std::clamp(m, lo, hi);
          }
          w.put(static_cast<uint32_t>(m), n);
        }
      }
    w.flush();
    b.insert(b.end(), 8, 0);
    return b;
  }
  std::unique_ptr<Decoder> open(const uint8_t* bytes, size_t size) const override {
    Header h;
    if (!h.read(bytes, size) || size < Header::kSize + 1) return nullptr;
    return std::make_unique<BfpDecoder>(bytes, size, h, block_);
  }

  double meanShift(const uint8_t* b, size_t size) const override {
    Header h;
    if (!h.read(b, size) || size < Header::kSize + 1) return 0.0;
    const int n = b[Header::kSize];
    const uint8_t* data = b + Header::kSize + 1;
    const uint64_t bitsPerBlock = static_cast<uint64_t>(5 + block_ * n);
    const int64_t blocks = (h.frames + block_ - 1) / block_;
    double sum = 0;
    for (int64_t i = 0; i < blocks; ++i)
      for (int c = 0; c < h.channels; ++c) {
        const uint64_t bit = (static_cast<uint64_t>(i) * h.channels + static_cast<uint64_t>(c)) * bitsPerBlock;
        sum += static_cast<double>(peekBits(data, bit, 5)) *
               static_cast<double>(std::min<int64_t>(block_, h.frames - i * block_));
      }
    return sum / (static_cast<double>(h.frames) * h.channels);
  }

private:
  int block_;
  bool shaped_;
};

}  // namespace

std::unique_ptr<Codec> makeNone(const char* name) { return std::make_unique<NoneCodec>(name); }
std::unique_ptr<Codec> makePcm16() { return std::make_unique<Pcm16Codec>(); }
std::unique_ptr<Codec> makeBfp(int block, bool shaped) { return std::make_unique<BfpCodec>(block, shaped); }

}  // namespace cb
