// adpcm: block-predictive ADPCM, 3 or 4 bits a sample, written for this
// benchmark.
//
// A record holds 128 frames of one channel:
//
//   u8     bits 0-4 the step shift s (0-24), bits 5-7 the predictor index
//   3 B    h1: the decoded value one frame before the record, signed
//   3 B    h2: the decoded value two frames before
//   16*bits bytes: 128 residual codes of `bits` bits, least significant first
//
// The predictor is one of eight fixed pairs of taps (a1, a2), in sixteenths:
//
//   p = (a1 * h1 + a2 * h2) >> 4
//
// and each frame is  x' = clamp24(p + (q << s)), q the signed code, then
// h2 = h1, h1 = x'. The encoder runs the loop closed, on the decoded values,
// so the error does not accumulate; for each record it tries every
// predictor at the few shifts around the one that fits the residual, and
// keeps the pair with the least squared error. A record carries the two
// frames before it, so a voice that jumps decodes from its record's start,
// at most 127 frames. Records are a fixed size: a frame's record is found by
// arithmetic. Records lie in order, the channels of one block side by side.
//
// Stream: Header, u8 bits, records, 8 spare bytes.
#include "../Codec.h"

#include <algorithm>
#include <cmath>

namespace cb {

namespace {

constexpr int kBlock = 128;
constexpr int kPred = 8;
constexpr int kTaps[kPred][2] = {{0, 0},   {16, 0},  {32, -16}, {24, -8},
                                 {28, -12}, {30, -14}, {20, -8},  {8, 0}};

inline int32_t sext24(uint32_t v) { return static_cast<int32_t>((v ^ 0x800000u) - 0x800000u); }

size_t recordSize(int bits) { return 7 + static_cast<size_t>(kBlock) * static_cast<size_t>(bits) / 8; }

class AdpcmDecoder final : public Decoder {
public:
  AdpcmDecoder(const uint8_t* bytes, const Header& h) {
    frames_ = h.frames;
    channels_ = h.channels;
    bits_ = bytes[Header::kSize];
    rec_ = bytes + Header::kSize + 1;
    recSize_ = recordSize(bits_);
    state_.resize(static_cast<size_t>(channels_));
    cache_.resize(static_cast<size_t>(kBlock * channels_));
  }
  void seek(int64_t f) override { pos_ = std::max<int64_t>(0, f); }
  int64_t read(int64_t n, int32_t* out) override {
    n = std::min(n, frames_ - pos_);
    int64_t done = 0;
    while (done < n) {
      const int64_t blk = pos_ / kBlock;
      const int off = static_cast<int>(pos_ % kBlock);
      if (blk != blk_) startBlock(blk);
      const int upto = static_cast<int>(std::min<int64_t>(kBlock, off + (n - done)));
      if (upto > have_) decodeTo(upto);
      const int take = upto - off;
      std::memcpy(out + done * channels_, cache_.data() + static_cast<size_t>(off) * channels_,
                  sizeof(int32_t) * static_cast<size_t>(take) * static_cast<size_t>(channels_));
      done += take;
      pos_ += take;
    }
    return n;
  }

private:
  struct Chan {
    const uint8_t* rec = nullptr;
    int s = 0, pred = 0;
    int32_t h1 = 0, h2 = 0;
  };
  void startBlock(int64_t blk) {
    blk_ = blk;
    have_ = 0;
    for (int c = 0; c < channels_; ++c) {
      Chan& ch = state_[static_cast<size_t>(c)];
      ch.rec = rec_ + (static_cast<size_t>(blk) * static_cast<size_t>(channels_) + static_cast<size_t>(c)) * recSize_;
      ch.s = ch.rec[0] & 31;
      ch.pred = ch.rec[0] >> 5;
      ch.h1 = sext24(get16(ch.rec + 1) | static_cast<uint32_t>(ch.rec[3]) << 16);
      ch.h2 = sext24(get16(ch.rec + 4) | static_cast<uint32_t>(ch.rec[6]) << 16);
    }
  }
  void decodeTo(int upto) {
    const uint32_t mask = (1u << bits_) - 1, sign = 1u << (bits_ - 1);
    for (int c = 0; c < channels_; ++c) {
      Chan& ch = state_[static_cast<size_t>(c)];
      const int a1 = kTaps[ch.pred][0], a2 = kTaps[ch.pred][1];
      const uint8_t* codes = ch.rec + 7;
      for (int i = have_; i < upto; ++i) {
        const uint32_t code = peekBits(codes, static_cast<uint64_t>(i) * static_cast<uint64_t>(bits_), bits_) & mask;
        const int32_t q = static_cast<int32_t>((code ^ sign) - sign);
        const int64_t p = (static_cast<int64_t>(a1) * ch.h1 + static_cast<int64_t>(a2) * ch.h2) >> 4;
        const int32_t x = clamp24(p + (static_cast<int64_t>(q) << ch.s));
        ch.h2 = ch.h1;
        ch.h1 = x;
        cache_[static_cast<size_t>(i * channels_ + c)] = x;
      }
    }
    have_ = upto;
  }
  const uint8_t* rec_;
  int bits_;
  size_t recSize_;
  int64_t pos_ = 0, blk_ = -1;
  int have_ = 0;
  std::vector<Chan> state_;
  std::vector<int32_t> cache_;
};

class AdpcmCodec final : public Codec {
public:
  std::string name() const override { return "adpcm"; }
  Bytes encode(const int32_t* pcm, int64_t frames, int channels, int rate, double quality) const override {
    const int bits = quality >= 3.5 ? 4 : 3;
    Bytes b;
    Header{static_cast<uint32_t>(frames), static_cast<uint8_t>(channels), static_cast<uint32_t>(rate)}.write(b);
    b.push_back(static_cast<uint8_t>(bits));
    const int64_t blocks = (frames + kBlock - 1) / kBlock;
    std::vector<int32_t> h1(static_cast<size_t>(channels), 0), h2(static_cast<size_t>(channels), 0);
    const int32_t qlo = -(1 << (bits - 1)), qhi = (1 << (bits - 1)) - 1;
    std::vector<int32_t> x(kBlock);
    for (int64_t blk = 0; blk < blocks; ++blk)
      for (int c = 0; c < channels; ++c) {
        int n = 0;
        for (int i = 0; i < kBlock; ++i) {
          const int64_t f = blk * kBlock + i;
          x[static_cast<size_t>(i)] = f < frames ? pcm[f * channels + c] : (i > 0 ? x[static_cast<size_t>(i - 1)] : 0);
          if (f < frames) n = i + 1;
        }
        (void)n;
        const int32_t s1 = h1[static_cast<size_t>(c)], s2 = h2[static_cast<size_t>(c)];
        double bestErr = 1e300;
        int bestP = 0, bestS = 0;
        std::vector<int8_t> bestQ(kBlock), q(kBlock);
        for (int p = 0; p < kPred; ++p) {
          const int a1 = kTaps[p][0], a2 = kTaps[p][1];
          // The shift that fits the open-loop residual.
          int32_t m1 = s1, m2 = s2;
          int64_t peak = 0;
          for (int i = 0; i < kBlock; ++i) {
            const int64_t pr = (static_cast<int64_t>(a1) * m1 + static_cast<int64_t>(a2) * m2) >> 4;
            peak = std::max<int64_t>(peak, std::llabs(x[static_cast<size_t>(i)] - pr));
            m2 = m1;
            m1 = x[static_cast<size_t>(i)];
          }
          int s0 = 0;
          while (s0 < 24 && (peak >> s0) > qhi) ++s0;
          for (int s = std::max(0, s0 - 2); s <= std::min(24, s0 + 1); ++s) {
            int32_t g1 = s1, g2 = s2;
            double err = 0;
            for (int i = 0; i < kBlock; ++i) {
              const int64_t pr = (static_cast<int64_t>(a1) * g1 + static_cast<int64_t>(a2) * g2) >> 4;
              const int64_t e = x[static_cast<size_t>(i)] - pr;
              int64_t qq = s == 0 ? e : (e + (1LL << (s - 1))) >> s;
              qq = std::clamp<int64_t>(qq, qlo, qhi);
              q[static_cast<size_t>(i)] = static_cast<int8_t>(qq);
              const int32_t y = clamp24(pr + (qq << s));
              const double d = static_cast<double>(x[static_cast<size_t>(i)] - y);
              err += d * d;
              g2 = g1;
              g1 = y;
            }
            if (err < bestErr) {
              bestErr = err;
              bestP = p;
              bestS = s;
              bestQ = q;
            }
          }
        }
        // Write the record and advance the channel's history by decoding it.
        b.push_back(static_cast<uint8_t>(bestS | (bestP << 5)));
        for (const int32_t v : {s1, s2}) {
          b.push_back(static_cast<uint8_t>(v));
          b.push_back(static_cast<uint8_t>(v >> 8));
          b.push_back(static_cast<uint8_t>(v >> 16));
        }
        BitWriter w(b);
        int32_t g1 = s1, g2 = s2;
        const int a1 = kTaps[bestP][0], a2 = kTaps[bestP][1];
        for (int i = 0; i < kBlock; ++i) {
          w.put(static_cast<uint32_t>(bestQ[static_cast<size_t>(i)]), bits);
          const int64_t pr = (static_cast<int64_t>(a1) * g1 + static_cast<int64_t>(a2) * g2) >> 4;
          const int32_t y = clamp24(pr + (static_cast<int64_t>(bestQ[static_cast<size_t>(i)]) << bestS));
          g2 = g1;
          g1 = y;
        }
        w.flush();
        h1[static_cast<size_t>(c)] = g1;
        h2[static_cast<size_t>(c)] = g2;
      }
    b.insert(b.end(), 8, 0);
    return b;
  }
  std::unique_ptr<Decoder> open(const uint8_t* bytes, size_t size) const override {
    Header h;
    if (!h.read(bytes, size) || size < Header::kSize + 1) return nullptr;
    return std::make_unique<AdpcmDecoder>(bytes, h);
  }
};

}  // namespace

std::unique_ptr<Codec> makeAdpcm() { return std::make_unique<AdpcmCodec>(); }

}  // namespace cb
