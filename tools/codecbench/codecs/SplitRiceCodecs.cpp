// srice (the repo's split-rice codec, lossless), lowbit (adaptive low-bit
// removal, then split rice) and nfloor (the same, with the shift chosen from
// the signal's noise floor).
//
// A shift s drops the low s bits of a block of frames, both channels
// together: y = round(x / 2^s), kept in the N bits that remain (N including
// the sign, so s = max(0, bitLength(peak) - (N - 1)) for lowbit). The y go
// through encodeSplitRice as they are; the decoder is the unchanged
// split-rice decoder followed by x' = y << s. The shifts take 5 bits a block,
// packed. With `shaped`, the rounding feeds its errors back (Shaper.h).
//
//   srice    no shift                       lossless
//   lowbit   blocks of 32, N bits           quality N
//   nfloor   blocks of 512, from the floor  quality: margin in dB
//
// Split rice decodes blocks of 4096 frames: a loop jump decodes the block
// that holds its first frame, which is what the engine's windows do now.
#include "../Codec.h"
#include "../NoiseFloor.h"
#include "../Shaper.h"

#include "mp_sampler/SplitRice.h"

#include <algorithm>
#include <cmath>

namespace cb {

namespace {

// Stream: Header, u8 flags (bit 0: shifts follow), u8 depth, u16 shift block,
// [u32 shift bytes, the shifts], u32 block count, u32 offsets, u32 data size,
// data.
class SriceDecoder final : public Decoder {
public:
  bool init(const uint8_t* b, size_t size) {
    Header h;
    if (!h.read(b, size)) return false;
    frames_ = h.frames;
    channels_ = h.channels;
    const uint8_t* p = b + Header::kSize;
    const uint8_t* end = b + size;
    if (p + 4 > end) return false;
    const bool shifted = (p[0] & 1) != 0;
    const int depth = p[1];
    shiftBlock_ = static_cast<int>(get16(p + 2));
    p += 4;
    if (shifted) {
      const uint32_t n = get32(p);
      p += 4;
      shifts_ = p;
      shiftBytes_ = n;
      p += n;
    }
    const uint32_t blocks = get32(p);
    p += 4;
    stream_.blockOffsets.resize(blocks);
    for (uint32_t i = 0; i < blocks; ++i, p += 4) stream_.blockOffsets[i] = get32(p);
    const uint32_t dataSize = get32(p);
    p += 4;
    stream_.data.assign(p, p + dataSize);
    stream_.numFrames = h.frames;
    stream_.channels = h.channels;
    stream_.bitDepth = depth;
    cache_.resize(static_cast<size_t>(mp::kSplitRiceBlockFrames) * static_cast<size_t>(channels_));
    return true;
  }
  void seek(int64_t f) override { pos_ = std::max<int64_t>(0, f); }
  int64_t read(int64_t n, int32_t* out) override {
    n = std::min(n, frames_ - pos_);
    int64_t done = 0;
    while (done < n) {
      const int64_t blk = pos_ / mp::kSplitRiceBlockFrames;
      if (blk != cached_) {
        mp::CodecError err;
        if (!mp::decodeSplitRiceBlock(stream_, static_cast<size_t>(blk), cache_.data(), scratch_, &err))
          return done;
        cached_ = blk;
      }
      const int off = static_cast<int>(pos_ % mp::kSplitRiceBlockFrames);
      const int take = static_cast<int>(std::min<int64_t>(n - done, mp::kSplitRiceBlockFrames - off));
      for (int i = 0; i < take; ++i) {
        const int64_t f = pos_ + i;
        const int s = shifts_ != nullptr
                          ? static_cast<int>(peekBits(shifts_, static_cast<uint64_t>(f / shiftBlock_) * 5, 5))
                          : 0;
        const int32_t* src = cache_.data() + static_cast<size_t>(off + i) * static_cast<size_t>(channels_);
        int32_t* dst = out + (done + i) * channels_;
        if (s == 0)
          for (int c = 0; c < channels_; ++c) dst[c] = src[c];
        else
          for (int c = 0; c < channels_; ++c) dst[c] = clamp24(static_cast<int64_t>(src[c]) * (1LL << s));
      }
      done += take;
      pos_ += take;
    }
    return n;
  }

private:
  mp::SplitRiceStream stream_;
  mp::SplitRiceScratch scratch_;
  const uint8_t* shifts_ = nullptr;
  uint32_t shiftBytes_ = 0;
  int shiftBlock_ = 32;
  std::vector<int32_t> cache_;
  int64_t pos_ = 0, cached_ = -1;
};

enum class Kind { Srice, Lowbit, Nfloor };

class SriceCodec final : public Codec {
public:
  SriceCodec(Kind kind, bool shaped) : kind_(kind), shaped_(shaped) {}
  std::string name() const override {
    const char* base = kind_ == Kind::Srice ? "srice" : kind_ == Kind::Lowbit ? "lowbit" : "nfloor";
    return std::string(base) + (shaped_ ? "-ns" : "");
  }
  bool lossless(double q) const override { return kind_ == Kind::Srice || (kind_ == Kind::Lowbit && q >= 24 && !shaped_); }

  Bytes encode(const int32_t* pcm, int64_t frames, int channels, int rate, double quality) const override {
    if (channels < 1 || channels > mp::kSplitRiceMaxChannels || frames <= 0) return {};
    const size_t count = static_cast<size_t>(frames) * static_cast<size_t>(channels);
    std::vector<int32_t> y(pcm, pcm + count);
    Bytes shiftBytes;
    int depth = 24;
    int block = 32;
    if (kind_ != Kind::Srice) {
      int n = 24;
      std::vector<int> fixed;
      if (kind_ == Kind::Lowbit) {
        n = std::clamp(static_cast<int>(std::lround(quality)), 4, 24);
        depth = std::max(n, mp::kSplitRiceMinBitDepth);
      } else {
        block = kNfloorBlock;
        fixed = chooseNfloorShifts(pcm, frames, channels, rate, quality);
      }
      const int32_t lo = kind_ == Kind::Lowbit ? -(1 << (n - 1)) : -8388608;
      const int32_t hi = kind_ == Kind::Lowbit ? (1 << (n - 1)) - 1 : 8388607;
      BitWriter w(shiftBytes);
      Shaper sh[2];
      for (int64_t b0 = 0, bi = 0; b0 < frames; b0 += block, ++bi) {
        const int64_t b1 = std::min<int64_t>(frames, b0 + block);
        int s;
        if (kind_ == Kind::Lowbit) {
          uint32_t peak = 0;
          for (int64_t i = b0 * channels; i < b1 * channels; ++i)
            peak = std::max<uint32_t>(peak, static_cast<uint32_t>(std::abs(pcm[i])));
          s = std::max(0, bitLength(peak) - (n - 1));
        } else {
          s = fixed[static_cast<size_t>(bi)];
        }
        w.put(static_cast<uint32_t>(s), 5);
        if (s > 0) {
          for (int64_t f = b0; f < b1; ++f)
            for (int c = 0; c < channels; ++c) {
              const size_t i = static_cast<size_t>(f * channels + c);
              if (shaped_)
                y[i] = sh[c].quantize(pcm[i], s, lo, hi);
              else
                y[i] = std::clamp(static_cast<int32_t>((static_cast<int64_t>(pcm[i]) + (1LL << (s - 1))) >> s), lo, hi);
            }
        } else {
          sh[0] = Shaper();
          sh[1] = Shaper();
        }
      }
      w.flush();
      shiftBytes.insert(shiftBytes.end(), 8, 0);
    }
    mp::SplitRiceStream stream;
    mp::CodecError err;
    if (!mp::encodeSplitRice(y.data(), static_cast<uint64_t>(frames), channels, depth, stream, &err,
                             mp::SplitRiceLevel::Medium))
      return {};
    Bytes b;
    Header{static_cast<uint32_t>(frames), static_cast<uint8_t>(channels), static_cast<uint32_t>(rate)}.write(b);
    b.push_back(kind_ != Kind::Srice ? 1 : 0);
    b.push_back(static_cast<uint8_t>(depth));
    put16(b, static_cast<uint32_t>(block));
    if (kind_ != Kind::Srice) {
      put32(b, static_cast<uint32_t>(shiftBytes.size()));
      b.insert(b.end(), shiftBytes.begin(), shiftBytes.end());
    }
    put32(b, static_cast<uint32_t>(stream.blockOffsets.size()));
    for (const uint32_t o : stream.blockOffsets) put32(b, o);
    put32(b, static_cast<uint32_t>(stream.data.size()));
    b.insert(b.end(), stream.data.begin(), stream.data.end());
    return b;
  }
  std::unique_ptr<Decoder> open(const uint8_t* bytes, size_t size) const override {
    auto d = std::make_unique<SriceDecoder>();
    if (!d->init(bytes, size)) return nullptr;
    return d;
  }
  // The mean shift over the frames, from the stored shifts.
  double meanShift(const uint8_t* b, size_t size) const override {
    Header h;
    if (kind_ == Kind::Srice || !h.read(b, size)) return 0.0;
    const uint8_t* p = b + Header::kSize;
    const int block = static_cast<int>(get16(p + 2));
    p += 4;
    p += 4;  // the shift bytes' count
    double sum = 0;
    const int64_t blocks = (h.frames + block - 1) / block;
    for (int64_t i = 0; i < blocks; ++i) {
      const int64_t n = std::min<int64_t>(block, h.frames - i * block);
      sum += static_cast<double>(peekBits(p, static_cast<uint64_t>(i) * 5, 5)) * static_cast<double>(n);
    }
    return sum / static_cast<double>(h.frames);
  }

private:
  Kind kind_;
  bool shaped_;
};

}  // namespace

std::unique_ptr<Codec> makeSrice(int kind, bool shaped) {
  return std::make_unique<SriceCodec>(static_cast<Kind>(kind), shaped);
}

}  // namespace cb
