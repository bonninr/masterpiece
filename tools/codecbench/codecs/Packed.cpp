// nfloor-packed: the nfloor bit decision with no entropy coding, for the least
// decode work (#1469).
//
// The shift s of each 512 frames comes from the noise floor (NoiseFloor.h),
// as in nfloor. Inside them, every block of 32 frames (or 64) of one channel
// holds its values y = round(x / 2^s) at exactly N bits, N the fewest that
// hold the block:
//
//   u8  N (0 to 24; 0: the block is silent and has no values)
//   N * blockLen / 8 bytes: blockLen values of N bits, least significant bit
//       first, in groups of 8 values that take N bytes each
//
// A group of 8 is unpacked together: value j starts at bit j * N of its
// group, so a 32-bit load at byte (j * N) >> 3, a shift right by (j * N) & 7,
// a mask, a sign extension and the shift left by s decode it. That is one
// gather, one variable shift and three uniform ones with AVX2, used where the
// machine has it; a table-driven scalar loop otherwise.
//
// Stream: Header, u8 blockLen, u32 super-block count, per super-block (512
// frames) its byte offset u32, then its shift u8, the blocks, 8 spare bytes.
// A seek walks at most 16 block headers.
#include "../Codec.h"
#include "../NoiseFloor.h"

#include <algorithm>
#include <cmath>
#include "../Unpack.h"

namespace cb {

namespace {

class PackedDecoder final : public Decoder {
public:
  bool init(const uint8_t* b, size_t size) {
    Header h;
    if (!h.read(b, size) || size < Header::kSize + 5) return false;
    frames_ = h.frames;
    channels_ = h.channels;
    const uint8_t* p = b + Header::kSize;
    blockLen_ = p[0];
    supers_ = static_cast<int64_t>(get32(p + 1));
    table_ = p + 5;  // per super-block: u32 offset, u8 shift
    data_ = table_ + supers_ * 5;
    cache_.resize(static_cast<size_t>(blockLen_) * static_cast<size_t>(channels_));
    avx2_ = unpack::haveAvx2();
    return true;
  }
  void seek(int64_t f) override { pos_ = std::max<int64_t>(0, f); }
  int64_t read(int64_t n, int32_t* out) override {
    n = std::min(n, frames_ - pos_);
    int64_t done = 0;
    while (done < n) {
      const int64_t blk = pos_ / blockLen_;
      if (blk != cached_) load(blk);
      const int off = static_cast<int>(pos_ % blockLen_);
      const int take = static_cast<int>(std::min<int64_t>(n - done, blockLen_ - off));
      std::memcpy(out + done * channels_, cache_.data() + static_cast<size_t>(off) * channels_,
                  sizeof(int32_t) * static_cast<size_t>(take) * static_cast<size_t>(channels_));
      done += take;
      pos_ += take;
    }
    return n;
  }

private:
  void load(int64_t blk) {
    const int perSuper = kNfloorBlock / blockLen_;
    const int64_t sup = blk / perSuper;
    // The block after the one before it: no walk.
    if (blk != next_ || sup != nextSuper_) {
      ptr_ = data_ + get32(table_ + sup * 5);
      for (int64_t i = sup * perSuper; i < blk; ++i)
        for (int c = 0; c < channels_; ++c) ptr_ += 1 + (*ptr_ & 31) * blockLen_ / 8;
    }
    const int s = table_[sup * 5 + 4];
    for (int c = 0; c < channels_; ++c) {
      const int n = *ptr_ & 31;
      const uint8_t* q = ptr_ + 1;
      int32_t* dst = cache_.data() + c;
      unpack::groups(q, n, s, blockLen_ / 8, dst, channels_, avx2_);
      ptr_ += 1 + n * blockLen_ / 8;
    }
    cached_ = blk;
    next_ = blk + 1;
    nextSuper_ = next_ / perSuper;
    // A walk at the next super-block's start is by its offset; the pointer
    // here is only good inside this one.
    if (nextSuper_ != sup) next_ = -1;
  }
  const uint8_t *table_ = nullptr, *data_ = nullptr, *ptr_ = nullptr;
  int blockLen_ = 32;
  int64_t supers_ = 0, pos_ = 0, cached_ = -1, next_ = -1, nextSuper_ = -1;
  bool avx2_ = false;
  std::vector<int32_t> cache_;
};

class PackedCodec final : public Codec {
public:
  explicit PackedCodec(int blockLen) : blockLen_(blockLen) {}
  std::string name() const override { return blockLen_ == 64 ? "nfloor-packed64" : "nfloor-packed"; }
  Bytes encode(const int32_t* pcm, int64_t frames, int channels, int rate, double quality) const override {
    if (channels < 1 || channels > 2 || frames <= 0) return {};
    const std::vector<int> shifts = chooseNfloorShifts(pcm, frames, channels, rate, quality);
    const int64_t supers = static_cast<int64_t>(shifts.size());
    Bytes data;
    std::vector<uint32_t> offsets(static_cast<size_t>(supers));
    std::vector<int32_t> y(static_cast<size_t>(blockLen_));
    for (int64_t sup = 0; sup < supers; ++sup) {
      offsets[static_cast<size_t>(sup)] = static_cast<uint32_t>(data.size());
      const int s = shifts[static_cast<size_t>(sup)];
      const int32_t lo = -(8388608 >> s), hi = 8388607 >> s;
      for (int64_t b0 = sup * kNfloorBlock; b0 < std::min<int64_t>(frames, (sup + 1) * kNfloorBlock); b0 += blockLen_)
        for (int c = 0; c < channels; ++c) {
          bool zero = true;
          int need = 0;
          for (int i = 0; i < blockLen_; ++i) {
            const int64_t f = b0 + i;
            int32_t v = 0;
            if (f < frames) {
              const int32_t x = pcm[f * channels + c];
              v = s == 0 ? x : static_cast<int32_t>((static_cast<int64_t>(x) + (1LL << (s - 1))) >> s);
              v = std::clamp(v, lo, hi);
            }
            y[static_cast<size_t>(i)] = v;
            if (v != 0) zero = false;
            need = std::max(need, bitLength(static_cast<uint32_t>(v >= 0 ? v : ~v)) + 1);
          }
          const int n = zero ? 0 : need;
          data.push_back(static_cast<uint8_t>(n));
          for (int g = 0; g < blockLen_ / 8 && n > 0; ++g) {
            // Eight values of n bits take n bytes.
            uint64_t acc = 0;
            int bits = 0;
            for (int j = 0; j < 8; ++j) {
              acc |= static_cast<uint64_t>(static_cast<uint32_t>(y[static_cast<size_t>(g * 8 + j)]) & ((1u << n) - 1)) << bits;
              bits += n;
              while (bits >= 8) {
                data.push_back(static_cast<uint8_t>(acc));
                acc >>= 8;
                bits -= 8;
              }
            }
          }
        }
    }
    Bytes b;
    Header{static_cast<uint32_t>(frames), static_cast<uint8_t>(channels), static_cast<uint32_t>(rate)}.write(b);
    b.push_back(static_cast<uint8_t>(blockLen_));
    put32(b, static_cast<uint32_t>(supers));
    for (int64_t sup = 0; sup < supers; ++sup) {
      put32(b, offsets[static_cast<size_t>(sup)]);
      b.push_back(static_cast<uint8_t>(shifts[static_cast<size_t>(sup)]));
    }
    b.insert(b.end(), data.begin(), data.end());
    b.insert(b.end(), 16, 0);
    return b;
  }
  std::unique_ptr<Decoder> open(const uint8_t* bytes, size_t size) const override {
    auto d = std::make_unique<PackedDecoder>();
    if (!d->init(bytes, size)) return nullptr;
    return d;
  }
  double meanShift(const uint8_t* b, size_t size) const override {
    Header h;
    if (!h.read(b, size)) return 0.0;
    const uint8_t* p = b + Header::kSize;
    const int64_t supers = static_cast<int64_t>(get32(p + 1));
    double sum = 0;
    for (int64_t i = 0; i < supers; ++i)
      sum += static_cast<double>(p[5 + i * 5 + 4]) *
             static_cast<double>(std::min<int64_t>(kNfloorBlock, h.frames - i * kNfloorBlock));
    return sum / static_cast<double>(h.frames);
  }

private:
  int blockLen_;
};

}  // namespace

std::unique_ptr<Codec> makePacked(int blockLen) { return std::make_unique<PackedCodec>(blockLen); }

}  // namespace cb
