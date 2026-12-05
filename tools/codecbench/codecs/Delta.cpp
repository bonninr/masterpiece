// nfloor-delta: nfloor's bit decision, then a small predictor and no entropy
// coding (#1469).
//
// The shift s of each 512 frames comes from the noise floor (NoiseFloor.h):
// FFT lengths 32, 64 and 1024, 20 Hz to 16 kHz, the lowest smoothed level of
// any, rounding noise `quality` dB under it, a safety margin of 2 bits off
// the shift, and no shift more than 2 bits from its neighbour's. The low
// bits go first: y = round(x / 2^s), with a triangular dither of one step
// when more than 4 bits go (a fixed pseudo-random sequence: the decoder does
// not need it).
//
// Then blocks of B frames (512, or 64 for "nfloor-delta64"), every block
// alone. Per block:
//
//   u8  stereo mode: 0 left and right, 1 mid and side (side = L - R,
//       mid = R + (side >> 1): exactly reversible)
//   per channel (stream):
//     u8  bits 0-1 the predictor order (0, 1, 2), bits 2-6 the width W
//     order * i32: the first values, as they are
//     (B - order) residuals of W bits, in groups of 8 that take W bytes
//         order 0: the value itself        (the raw fallback)
//         order 1: y[i] - y[i-1]
//         order 2: y[i] - 2 y[i-1] + y[i-2]
//
// The encoder takes, per block, the order and the stereo mode with the
// fewest bytes. A block of silence is a header and no values. The decoder
// unpacks (unpack.h: gather and shifts with AVX2), adds, and shifts left by s:
// no entropy decoding.
//
// Stream: Header, u16 B, u32 super-block count, per super-block (512 frames)
// its byte offset u32 and its shift u8, the blocks, 16 spare bytes. A seek
// walks at most 512 / B block headers.
#include "../Codec.h"
#include "../NoiseFloor.h"
#include "../Unpack.h"

#include <algorithm>
#include <cmath>

namespace cb {

namespace {

int groupsFor(int count) { return (count + 7) / 8; }

class DeltaDecoder final : public Decoder {
public:
  bool init(const uint8_t* b, size_t size) {
    Header h;
    if (!h.read(b, size) || size < Header::kSize + 6) return false;
    frames_ = h.frames;
    channels_ = h.channels;
    const uint8_t* p = b + Header::kSize;
    blockLen_ = static_cast<int>(get16(p));
    supers_ = static_cast<int64_t>(get32(p + 2));
    table_ = p + 6;
    data_ = table_ + supers_ * 5;
    cache_.resize(static_cast<size_t>(blockLen_) * static_cast<size_t>(channels_));
    for (auto& v : stream_) v.resize(static_cast<size_t>(blockLen_) + 32);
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
  const uint8_t* skip(const uint8_t* p) const {
    ++p;  // the stereo mode
    for (int c = 0; c < channels_; ++c) {
      const int order = *p & 3, w = (*p >> 2) & 31;
      p += 1 + 4 * order + groupsFor(blockLen_ - order) * w;
    }
    return p;
  }
  void load(int64_t blk) {
    const int perSuper = 512 / blockLen_;
    const int64_t sup = blk / perSuper;
    if (blk != next_) {
      ptr_ = data_ + get32(table_ + sup * 5);
      for (int64_t i = sup * perSuper; i < blk; ++i) ptr_ = skip(ptr_);
    }
    const int s = table_[sup * 5 + 4];
    const uint8_t* p = ptr_;
    const int mode = *p++;
    for (int c = 0; c < channels_; ++c) {
      const int order = *p & 3, w = (*p >> 2) & 31;
      ++p;
      int32_t* y = stream_[c].data();
      int32_t base[2] = {0, 0};
      for (int k = 0; k < order; ++k, p += 4) std::memcpy(&base[k], p, 4);
      const int count = blockLen_ - order;
      const int groups = groupsFor(count);
      if (order == 0) {
        unpack::groups(p, w, 0, groups, y, 1, avx2_);
      } else {
        unpack::groups(p, w, 0, groups, resid_, 1, avx2_);
        y[0] = base[0];
        if (order == 1) {
          for (int i = 1; i < blockLen_; ++i) y[i] = y[i - 1] + resid_[i - 1];
        } else {
          y[1] = base[1];
          for (int i = 2; i < blockLen_; ++i) y[i] = 2 * y[i - 1] - y[i - 2] + resid_[i - 2];
        }
      }
      p += groups * w;
    }
    int32_t* dst = cache_.data();
    if (channels_ == 1) {
      for (int i = 0; i < blockLen_; ++i) dst[i] = stream_[0][static_cast<size_t>(i)] << s;
    } else if (mode == 0) {
      for (int i = 0; i < blockLen_; ++i) {
        dst[2 * i] = stream_[0][static_cast<size_t>(i)] << s;
        dst[2 * i + 1] = stream_[1][static_cast<size_t>(i)] << s;
      }
    } else {
      for (int i = 0; i < blockLen_; ++i) {
        const int32_t mid = stream_[0][static_cast<size_t>(i)], side = stream_[1][static_cast<size_t>(i)];
        const int32_t r = mid - (side >> 1);
        dst[2 * i] = (side + r) << s;
        dst[2 * i + 1] = r << s;
      }
    }
    ptr_ = p;
    cached_ = blk;
    next_ = (blk + 1) % perSuper == 0 ? -1 : blk + 1;
  }
  const uint8_t *table_ = nullptr, *data_ = nullptr, *ptr_ = nullptr;
  int blockLen_ = 512;
  int64_t supers_ = 0, pos_ = 0, cached_ = -1, next_ = -1;
  bool avx2_ = false;
  std::vector<int32_t> cache_, stream_[2];
  alignas(32) int32_t resid_[640];
};

// A fixed pseudo-random value in [0, 1) for a frame and channel.
double hash01(int64_t f, int c) {
  uint64_t x = static_cast<uint64_t>(f) * 2 + static_cast<uint64_t>(c) + 0x9E3779B97F4A7C15ull;
  x ^= x >> 30;
  x *= 0xBF58476D1CE4E5B9ull;
  x ^= x >> 27;
  x *= 0x94D049BB133111EBull;
  x ^= x >> 31;
  return static_cast<double>(x >> 11) / 9007199254740992.0;
}

int widthOf(const int32_t* r, int count) {
  int w = 0;
  bool any = false;
  for (int i = 0; i < count; ++i) {
    if (r[i] != 0) any = true;
    w = std::max(w, bitLength(static_cast<uint32_t>(r[i] >= 0 ? r[i] : ~r[i])) + 1);
  }
  return any ? w : 0;
}

struct Choice {
  int order = 0, width = 0;
  size_t bytes = 0;
  std::vector<int32_t> resid;
};

// The cheapest of order 0, 1 and 2 for one stream of B values.
Choice chooseOrder(const int32_t* y, int B) {
  Choice best;
  best.bytes = ~size_t{0};
  std::vector<int32_t> r(static_cast<size_t>(B));
  for (int order = 0; order < 3; ++order) {
    const int count = B - order;
    for (int i = 0; i < count; ++i) {
      const int64_t v = order == 0 ? y[i]
                        : order == 1 ? static_cast<int64_t>(y[i + 1]) - y[i]
                                     : static_cast<int64_t>(y[i + 2]) - 2LL * y[i + 1] + y[i];
      r[static_cast<size_t>(i)] = static_cast<int32_t>(v);
    }
    const int w = widthOf(r.data(), count);
    if (w > 25) continue;
    const size_t bytes = 1 + 4 * static_cast<size_t>(order) + static_cast<size_t>(groupsFor(count)) * static_cast<size_t>(w);
    if (bytes < best.bytes) {
      best.bytes = bytes;
      best.order = order;
      best.width = w;
      best.resid.assign(r.begin(), r.begin() + count);
    }
  }
  return best;
}

void packResiduals(Bytes& out, const std::vector<int32_t>& r, int w) {
  const int groups = groupsFor(static_cast<int>(r.size()));
  for (int g = 0; g < groups && w > 0; ++g) {
    uint64_t acc = 0;
    int bits = 0;
    for (int j = 0; j < 8; ++j) {
      const size_t i = static_cast<size_t>(g) * 8 + static_cast<size_t>(j);
      const uint32_t v = i < r.size() ? static_cast<uint32_t>(r[i]) : 0u;
      acc |= static_cast<uint64_t>(v & ((1u << w) - 1)) << bits;
      bits += w;
      while (bits >= 8) {
        out.push_back(static_cast<uint8_t>(acc));
        acc >>= 8;
        bits -= 8;
      }
    }
  }
}

class DeltaCodec final : public Codec {
public:
  explicit DeltaCodec(int blockLen) : B_(blockLen) {}
  std::string name() const override { return B_ == 64 ? "nfloor-delta64" : "nfloor-delta"; }
  Bytes encode(const int32_t* pcm, int64_t frames, int channels, int rate, double quality) const override {
    if (channels < 1 || channels > 2 || frames <= 0) return {};
    FloorRule rule;
    rule.sizes = {32, 64, 1024};
    rule.marginDb = quality;
    rule.safetyBits = 2;
    rule.maxStep = 2;
    const std::vector<int> shifts = chooseNfloorShifts(pcm, frames, channels, rate, rule);
    const int64_t supers = static_cast<int64_t>(shifts.size());
    Bytes data;
    std::vector<uint32_t> offsets(static_cast<size_t>(supers));
    std::vector<int32_t> y[2];
    for (auto& v : y) v.resize(static_cast<size_t>(B_));
    std::vector<int32_t> mid(static_cast<size_t>(B_)), side(static_cast<size_t>(B_));
    for (int64_t sup = 0; sup < supers; ++sup) {
      offsets[static_cast<size_t>(sup)] = static_cast<uint32_t>(data.size());
      const int s = shifts[static_cast<size_t>(sup)];
      const int32_t lo = -(8388608 >> s), hi = 8388607 >> s;
      const int64_t end = std::min<int64_t>(frames, (sup + 1) * kNfloorBlock);
      for (int64_t b0 = sup * kNfloorBlock; b0 < end; b0 += B_) {
        for (int c = 0; c < channels; ++c)
          for (int i = 0; i < B_; ++i) {
            const int64_t f = std::min<int64_t>(b0 + i, frames - 1);  // past the end: the last frame again
            const int32_t x = pcm[f * channels + c];
            int32_t v = x;
            if (s > 0) {
              const double step = static_cast<double>(1LL << s);
              double d = 0;
              if (s > 4) d = (hash01(f, 0) + hash01(f, 2) - 1.0) * step;  // the same for both channels: mid and side stay cheap
              v = static_cast<int32_t>(std::llround((static_cast<double>(x) + d) / step));
              v = std::clamp(v, lo, hi);
            }
            y[c][static_cast<size_t>(i)] = v;
          }
        Choice a[2];
        size_t costLR = 1, costMS = ~size_t{0};
        for (int c = 0; c < channels; ++c) {
          a[c] = chooseOrder(y[c].data(), B_);
          costLR += a[c].bytes;
        }
        Choice m[2];
        if (channels == 2) {
          for (int i = 0; i < B_; ++i) {
            side[static_cast<size_t>(i)] = y[0][static_cast<size_t>(i)] - y[1][static_cast<size_t>(i)];
            mid[static_cast<size_t>(i)] = y[1][static_cast<size_t>(i)] + (side[static_cast<size_t>(i)] >> 1);
          }
          m[0] = chooseOrder(mid.data(), B_);
          m[1] = chooseOrder(side.data(), B_);
          costMS = 1 + m[0].bytes + m[1].bytes;
        }
        const bool useMs = costMS < costLR;
        const Choice* ch = useMs ? m : a;
        const std::vector<int32_t>* src[2] = {useMs ? &mid : &y[0], useMs ? &side : &y[1]};
        data.push_back(useMs ? 1 : 0);
        for (int c = 0; c < channels; ++c) {
          data.push_back(static_cast<uint8_t>(ch[c].order | (ch[c].width << 2)));
          for (int k = 0; k < ch[c].order; ++k) put32(data, static_cast<uint32_t>((*src[c])[static_cast<size_t>(k)]));
          packResiduals(data, ch[c].resid, ch[c].width);
        }
      }
    }
    Bytes b;
    Header{static_cast<uint32_t>(frames), static_cast<uint8_t>(channels), static_cast<uint32_t>(rate)}.write(b);
    put16(b, static_cast<uint32_t>(B_));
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
    auto d = std::make_unique<DeltaDecoder>();
    if (!d->init(bytes, size)) return nullptr;
    return d;
  }
  double meanShift(const uint8_t* b, size_t size) const override {
    Header h;
    if (!h.read(b, size)) return 0.0;
    const uint8_t* p = b + Header::kSize;
    const int64_t supers = static_cast<int64_t>(get32(p + 2));
    double sum = 0;
    for (int64_t i = 0; i < supers; ++i)
      sum += static_cast<double>(p[6 + i * 5 + 4]) *
             static_cast<double>(std::min<int64_t>(kNfloorBlock, h.frames - i * kNfloorBlock));
    return sum / static_cast<double>(h.frames);
  }

private:
  int B_;
};

}  // namespace

std::unique_ptr<Codec> makeDelta(int blockLen) { return std::make_unique<DeltaCodec>(blockLen); }

}  // namespace cb
