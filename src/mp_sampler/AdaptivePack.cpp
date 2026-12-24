// Masterpiece -- adaptive packing. See AdaptivePack.h.
#include "AdaptivePack.h"

#include <algorithm>
#include <array>
#include <cstring>

#if defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#define MP_AP_NEON 1
#elif defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#define MP_AP_X86 1
#if defined(_MSC_VER) && !defined(__clang__)
#define MP_AP_SSE41
#define MP_AP_AVX2
#else
#define MP_AP_SSE41 __attribute__((target("sse4.1")))
#define MP_AP_AVX2 __attribute__((target("avx2")))
#endif
#endif

namespace mp {
namespace {
constexpr int kLanes = 4;
constexpr int kRuns = 4;
constexpr int kMaxBits = 25;  // a value and its odd bits in the four bytes loaded
constexpr int kHead = 1 + kRuns;

int bitsFor(int32_t lowest, int32_t highest) {
  // The sign's bit and what the larger side needs.
  const uint32_t m = static_cast<uint32_t>(highest < 0 ? 0 : highest) | static_cast<uint32_t>(lowest < 0 ? ~lowest : 0);
  if (lowest == 0 && highest == 0) return 0;
  int bits = 1;
  while (bits < 32 && (m >> (bits - 1)) != 0) ++bits;
  return bits;
}

// Where eight values of a width lie in its `width` bytes: for each half, the
// byte it is loaded from, the bytes of each value, and the shift that brings
// the value to the top of its 32 bits.
struct Layout {
  alignas(16) std::array<std::array<uint8_t, 16>, 2> bytes{};
  alignas(16) std::array<std::array<int32_t, 4>, 2> up{};
  alignas(16) std::array<std::array<int32_t, 4>, 2> times{};  // the same as a product
  int second = 0;
};
constexpr std::array<Layout, kMaxBits + 1> makeLayouts() {
  std::array<Layout, kMaxBits + 1> all{};
  for (int w = 1; w <= kMaxBits; ++w) {
    auto& t = all[static_cast<size_t>(w)];
    t.second = 4 * w / 8;
    for (int h = 0; h < 2; ++h)
      for (int i = 0; i < 4; ++i) {
        const int bit = (h * 4 + i) * w - h * t.second * 8;
        for (int b = 0; b < 4; ++b) {
          const int from = bit / 8 + b;
          // Past the load only where the value has no bits.
          t.bytes[static_cast<size_t>(h)][static_cast<size_t>(i * 4 + b)] =
              static_cast<uint8_t>(from < 16 ? from : 0x80);
        }
        const int up = 32 - w - bit % 8;
        t.up[static_cast<size_t>(h)][static_cast<size_t>(i)] = up;
        t.times[static_cast<size_t>(h)][static_cast<size_t>(i)] = static_cast<int32_t>(1u << up);
      }
  }
  return all;
}
constexpr auto kLayouts = makeLayouts();

// Where a lane's first value goes, counted in values: the halves' left and
// right, or the quarters. A lane's next value is `channels` further on.
constexpr int laneStart(int lane, int channels) {
  return channels == 2 ? (lane >> 1) * kAdaptiveFrames + (lane & 1) : lane * (kAdaptiveFrames / kLanes);
}
constexpr int steps(int channels) { return kAdaptiveFrames * channels / kLanes; }

// The sums are unsigned, so that bytes that are no group of ours give wrong
// counts and no more.
void unpackPlain(const uint8_t* p, int order, const uint8_t* bits, int channels, int bytes, unsigned char* out) {
  uint32_t s[kAdaptiveOrder + 1][kLanes] = {};
  for (int o = 0; o < order; ++o)
    for (int l = 0; l < kLanes; ++l, p += 3)
      s[o][l] = ((static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16) ^
                 0x800000u) - 0x800000u;
  for (int o = 1; o < order; ++o)
    for (int k = order - 1; k >= o; --k)
      for (int l = 0; l < kLanes; ++l) s[k][l] = s[k - 1][l] - s[k][l];
  const int run = steps(channels) / kRuns;
  for (int r = 0; r < kRuns; ++r) {
    const int w = bits[r];
    for (int i = 0; i < run * kLanes; ++i) {
      uint32_t x = 0;
      if (w > 0) {
        const int bit = i * w;
        const uint8_t* q = p + bit / 8;
        x = static_cast<uint32_t>(q[0]) | static_cast<uint32_t>(q[1]) << 8 | static_cast<uint32_t>(q[2]) << 16 |
            static_cast<uint32_t>(q[3]) << 24;
        x = static_cast<uint32_t>(static_cast<int32_t>(x << (32 - w - bit % 8)) >> (32 - w));
      }
      const int l = i % kLanes;
      for (int k = order - 1; k >= 0; --k) x = s[k][l] += x;
      unsigned char* to = out + (laneStart(l, channels) + (r * run + i / kLanes) * channels) * bytes;
      for (int b = 0; b < bytes; ++b) to[b] = static_cast<unsigned char>(x >> (8 * b));
    }
    p += run * kLanes * w / 8;
  }
}

#if defined(MP_AP_NEON) || defined(MP_AP_X86)
#if defined(_MSC_VER) && !defined(__clang__)
#define MP_AP_INLINE __forceinline
#else
#define MP_AP_INLINE inline __attribute__((always_inline))
#endif
alignas(16) constexpr uint8_t kFrom24[16] = {0x80, 0, 1, 2, 0x80, 3, 4, 5, 0x80, 6, 7, 8, 0x80, 9, 10, 11};
alignas(16) constexpr uint8_t kTo24[16] = {0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14, 0x80, 0x80, 0x80, 0x80};
#endif
#if defined(MP_AP_NEON)
#define MP_AP_FN
using V = int32x4_t;
MP_AP_INLINE V zero() { return vdupq_n_s32(0); }
MP_AP_INLINE V add(V a, V b) { return vaddq_s32(a, b); }
MP_AP_INLINE V sub(V a, V b) { return vsubq_s32(a, b); }
struct Unpack {
  uint8x16_t b0, b1;
  int32x4_t u0, u1, down;
  int second;
  MP_AP_INLINE explicit Unpack(int w)
      : b0(vld1q_u8(kLayouts[static_cast<size_t>(w)].bytes[0].data())),
        b1(vld1q_u8(kLayouts[static_cast<size_t>(w)].bytes[1].data())),
        u0(vld1q_s32(kLayouts[static_cast<size_t>(w)].up[0].data())),
        u1(vld1q_s32(kLayouts[static_cast<size_t>(w)].up[1].data())),
        down(vdupq_n_s32(w - 32)),
        second(kLayouts[static_cast<size_t>(w)].second) {}
  MP_AP_INLINE V first(const uint8_t* p) const {
    return vshlq_s32(vshlq_s32(vreinterpretq_s32_u8(vqtbl1q_u8(vld1q_u8(p), b0)), u0), down);
  }
  MP_AP_INLINE V next(const uint8_t* p) const {
    return vshlq_s32(vshlq_s32(vreinterpretq_s32_u8(vqtbl1q_u8(vld1q_u8(p + second), b1)), u1), down);
  }
};
MP_AP_INLINE V from24(const uint8_t* p) {
  return vshrq_n_s32(vreinterpretq_s32_u8(vqtbl1q_u8(vld1q_u8(p), vld1q_u8(kFrom24))), 8);
}
MP_AP_INLINE V lows(V a, V b) { return vcombine_s32(vget_low_s32(a), vget_low_s32(b)); }
MP_AP_INLINE V highs(V a, V b) { return vcombine_s32(vget_high_s32(a), vget_high_s32(b)); }
MP_AP_INLINE V evens(V a, V b) { return vtrn1q_s32(a, b); }
MP_AP_INLINE V odds(V a, V b) { return vtrn2q_s32(a, b); }
template <int Bytes, bool Over>
MP_AP_INLINE void put(unsigned char* out, V v) {
  if constexpr (Bytes == 4) {
    vst1q_u8(out, vreinterpretq_u8_s32(v));
  } else if constexpr (Bytes == 3) {
    const uint8x16_t t = vqtbl1q_u8(vreinterpretq_u8_s32(v), vld1q_u8(kTo24));
    if constexpr (Over) {
      vst1q_u8(out, t);
    } else {
      vst1_u8(out, vget_low_u8(t));
      const uint32_t last = vgetq_lane_u32(vreinterpretq_u32_u8(t), 2);
      std::memcpy(out + 8, &last, 4);
    }
  } else {
    vst1_u8(out, vreinterpret_u8_s16(vmovn_s32(v)));
  }
}
#elif defined(MP_AP_X86)
#define MP_AP_FN MP_AP_SSE41
using V = __m128i;
MP_AP_SSE41 MP_AP_INLINE V load(const void* p) { return _mm_loadu_si128(static_cast<const __m128i*>(p)); }
MP_AP_SSE41 MP_AP_INLINE V zero() { return _mm_setzero_si128(); }
MP_AP_SSE41 MP_AP_INLINE V add(V a, V b) { return _mm_add_epi32(a, b); }
MP_AP_SSE41 MP_AP_INLINE V sub(V a, V b) { return _mm_sub_epi32(a, b); }
struct Unpack {
  V b0, b1, u0, u1, down;
  int second;
  MP_AP_SSE41 MP_AP_INLINE explicit Unpack(int w)
      : b0(load(kLayouts[static_cast<size_t>(w)].bytes[0].data())),
        b1(load(kLayouts[static_cast<size_t>(w)].bytes[1].data())),
        u0(load(kLayouts[static_cast<size_t>(w)].times[0].data())),
        u1(load(kLayouts[static_cast<size_t>(w)].times[1].data())),
        down(_mm_cvtsi32_si128(32 - w)),
        second(kLayouts[static_cast<size_t>(w)].second) {}
  MP_AP_SSE41 MP_AP_INLINE V first(const uint8_t* p) const {
    return _mm_sra_epi32(_mm_mullo_epi32(_mm_shuffle_epi8(load(p), b0), u0), down);
  }
  MP_AP_SSE41 MP_AP_INLINE V next(const uint8_t* p) const {
    return _mm_sra_epi32(_mm_mullo_epi32(_mm_shuffle_epi8(load(p + second), b1), u1), down);
  }
};
MP_AP_SSE41 MP_AP_INLINE V from24(const uint8_t* p) { return _mm_srai_epi32(_mm_shuffle_epi8(load(p), load(kFrom24)), 8); }
MP_AP_SSE41 MP_AP_INLINE V lows(V a, V b) { return _mm_unpacklo_epi64(a, b); }
MP_AP_SSE41 MP_AP_INLINE V highs(V a, V b) { return _mm_unpackhi_epi64(a, b); }
MP_AP_SSE41 MP_AP_INLINE V evens(V a, V b) { return _mm_blend_epi16(a, _mm_slli_si128(b, 4), 0xCC); }
MP_AP_SSE41 MP_AP_INLINE V odds(V a, V b) { return _mm_blend_epi16(_mm_srli_si128(a, 4), b, 0xCC); }
template <int Bytes, bool Over>
MP_AP_SSE41 MP_AP_INLINE void put(unsigned char* out, V v) {
  if constexpr (Bytes == 4) {
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out), v);
  } else if constexpr (Bytes == 3) {
    const V t = _mm_shuffle_epi8(v, load(kTo24));
    if constexpr (Over) {
      _mm_storeu_si128(reinterpret_cast<__m128i*>(out), t);
    } else {
      _mm_storel_epi64(reinterpret_cast<__m128i*>(out), t);
      const int last = _mm_extract_epi32(t, 2);
      std::memcpy(out + 8, &last, 4);
    }
  } else {
    alignas(16) static constexpr uint8_t kTo16[16] = {0, 1, 4, 5, 8, 9, 12, 13, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80};
    _mm_storel_epi64(reinterpret_cast<__m128i*>(out), _mm_shuffle_epi8(v, load(kTo16)));
  }
}
#endif

#if defined(MP_AP_NEON) || defined(MP_AP_X86)
// Four steps of the lanes, each to its place. With `Over` a 24-bit store
// writes four bytes past its values, which the next step's cover: not for the
// group's last ones.
template <int Channels, int Bytes, bool Over>
MP_AP_FN MP_AP_INLINE void store(unsigned char* out, V a, V b, V c, V d) {
  constexpr int kQuarter = kAdaptiveFrames * Channels / 4 * Bytes;
  if constexpr (Channels == 2) {
    put<Bytes, Over>(out, lows(a, b));
    put<Bytes, Over>(out + 4 * Bytes, lows(c, d));
    put<Bytes, Over>(out + 2 * kQuarter, highs(a, b));
    put<Bytes, Over>(out + 2 * kQuarter + 4 * Bytes, highs(c, d));
  } else {
    const V e = evens(a, b), f = odds(a, b), g = evens(c, d), h = odds(c, d);
    put<Bytes, Over>(out, lows(e, g));
    put<Bytes, Over>(out + kQuarter, lows(f, h));
    put<Bytes, Over>(out + 2 * kQuarter, highs(e, g));
    put<Bytes, Over>(out + 3 * kQuarter, highs(f, h));
  }
}

// Four steps of the lanes at a time: sixteen values in, sixteen counts out.
template <int Order, int Channels, int Bytes>
MP_AP_FN void unpackVector(const uint8_t* p, const uint8_t* bits, unsigned char* out) {
  V s0 = zero(), s1 = zero(), s2 = zero(), s3 = zero(), s4 = zero();
  // What the sums start at: the frames before each lane, differenced.
  if constexpr (Order > 0) {
    V b[Order];
    for (int o = 0; o < Order; ++o) b[o] = from24(p + 12 * o);
    for (int o = 1; o < Order; ++o)
      for (int k = Order - 1; k >= o; --k) b[k] = sub(b[k - 1], b[k]);
    s0 = b[0];
    if constexpr (Order > 1) s1 = b[1];
    if constexpr (Order > 2) s2 = b[2];
    if constexpr (Order > 3) s3 = b[3];
    if constexpr (Order > 4) s4 = b[4];
    p += 12 * Order;
  }
#define MP_AP_SUM(x)                                   \
  if constexpr (Order > 4) x = s4 = add(s4, x);        \
  if constexpr (Order > 3) x = s3 = add(s3, x);        \
  if constexpr (Order > 2) x = s2 = add(s2, x);        \
  if constexpr (Order > 1) x = s1 = add(s1, x);        \
  if constexpr (Order > 0) x = s0 = add(s0, x);
  for (int r = 0; r < kRuns; ++r) {
    const int w = bits[r];
    const Unpack u(w);
    for (int i = 0; i < steps(Channels) / kRuns; i += 4) {
      V a = zero(), b = zero(), c = zero(), d = zero();
      if (w > 0) {
        a = u.first(p);
        b = u.next(p);
        c = u.first(p + w);
        d = u.next(p + w);
        p += 2 * w;
      }
      MP_AP_SUM(a)
      MP_AP_SUM(b)
      MP_AP_SUM(c)
      MP_AP_SUM(d)
      if (r < kRuns - 1 || i + 4 < steps(Channels) / kRuns) store<Channels, Bytes, true>(out, a, b, c, d);
      else store<Channels, Bytes, false>(out, a, b, c, d);
      out += (Channels == 2 ? 8 : 4) * Bytes;
    }
  }
#undef MP_AP_SUM
}
#if defined(MP_AP_X86)
struct Unpack8 {
  __m256i bytes, up;
  __m128i down;
  int second;
  MP_AP_AVX2 MP_AP_INLINE explicit Unpack8(int w)
      : bytes(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(kLayouts[static_cast<size_t>(w)].bytes.data()))),
        up(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(kLayouts[static_cast<size_t>(w)].up.data()))),
        down(_mm_cvtsi32_si128(32 - w)),
        second(kLayouts[static_cast<size_t>(w)].second) {}
  MP_AP_AVX2 MP_AP_INLINE __m256i both(const uint8_t* p) const {
    const __m256i x = _mm256_inserti128_si256(_mm256_castsi128_si256(load(p)), load(p + second), 1);
    return _mm256_sra_epi32(_mm256_sllv_epi32(_mm256_shuffle_epi8(x, bytes), up), down);
  }
};
// The same with the bits unpacked eight values at a time. The sums stay four
// wide: the lanes are.
template <int Order, int Channels, int Bytes>
MP_AP_AVX2 void unpackAvx2(const uint8_t* p, const uint8_t* bits, unsigned char* out) {
  V s0 = zero(), s1 = zero(), s2 = zero(), s3 = zero(), s4 = zero();
  // What the sums start at: the frames before each lane, differenced.
  if constexpr (Order > 0) {
    V b[Order];
    for (int o = 0; o < Order; ++o) b[o] = from24(p + 12 * o);
    for (int o = 1; o < Order; ++o)
      for (int k = Order - 1; k >= o; --k) b[k] = sub(b[k - 1], b[k]);
    s0 = b[0];
    if constexpr (Order > 1) s1 = b[1];
    if constexpr (Order > 2) s2 = b[2];
    if constexpr (Order > 3) s3 = b[3];
    if constexpr (Order > 4) s4 = b[4];
    p += 12 * Order;
  }
#define MP_AP_SUM(x)                                   \
  if constexpr (Order > 4) x = s4 = add(s4, x);        \
  if constexpr (Order > 3) x = s3 = add(s3, x);        \
  if constexpr (Order > 2) x = s2 = add(s2, x);        \
  if constexpr (Order > 1) x = s1 = add(s1, x);        \
  if constexpr (Order > 0) x = s0 = add(s0, x);
  for (int r = 0; r < kRuns; ++r) {
    const int w = bits[r];
    const Unpack8 u(w);
    for (int i = 0; i < steps(Channels) / kRuns; i += 4) {
      V a = zero(), b = zero(), c = zero(), d = zero();
      if (w > 0) {
        const __m256i ab = u.both(p), cd = u.both(p + w);
        a = _mm256_castsi256_si128(ab);
        b = _mm256_extracti128_si256(ab, 1);
        c = _mm256_castsi256_si128(cd);
        d = _mm256_extracti128_si256(cd, 1);
        p += 2 * w;
      }
      MP_AP_SUM(a)
      MP_AP_SUM(b)
      MP_AP_SUM(c)
      MP_AP_SUM(d)
      if (r < kRuns - 1 || i + 4 < steps(Channels) / kRuns) store<Channels, Bytes, true>(out, a, b, c, d);
      else store<Channels, Bytes, false>(out, a, b, c, d);
      out += (Channels == 2 ? 8 : 4) * Bytes;
    }
  }
#undef MP_AP_SUM
}
#endif
using UnpackFn = void (*)(const uint8_t*, const uint8_t*, unsigned char*);
template <int Channels, int Bytes>
constexpr std::array<UnpackFn, kAdaptiveOrder + 1> kOrders = {
    unpackVector<0, Channels, Bytes>, unpackVector<1, Channels, Bytes>, unpackVector<2, Channels, Bytes>,
    unpackVector<3, Channels, Bytes>, unpackVector<4, Channels, Bytes>, unpackVector<5, Channels, Bytes>};
#if defined(MP_AP_X86)
template <int Channels, int Bytes>
constexpr std::array<UnpackFn, kAdaptiveOrder + 1> kOrders8 = {
    unpackAvx2<0, Channels, Bytes>, unpackAvx2<1, Channels, Bytes>, unpackAvx2<2, Channels, Bytes>,
    unpackAvx2<3, Channels, Bytes>, unpackAvx2<4, Channels, Bytes>, unpackAvx2<5, Channels, Bytes>};
UnpackFn avx2For(int order, int channels, int bytes) {
  const auto o = static_cast<size_t>(order);
  if (channels == 2) return bytes == 2 ? kOrders8<2, 2>[o] : bytes == 3 ? kOrders8<2, 3>[o] : kOrders8<2, 4>[o];
  return bytes == 2 ? kOrders8<1, 2>[o] : bytes == 3 ? kOrders8<1, 3>[o] : kOrders8<1, 4>[o];
}
#endif
UnpackFn vectorFor(int order, int channels, int bytes) {
  const auto o = static_cast<size_t>(order);
  if (channels == 2) return bytes == 2 ? kOrders<2, 2>[o] : bytes == 3 ? kOrders<2, 3>[o] : kOrders<2, 4>[o];
  return bytes == 2 ? kOrders<1, 2>[o] : bytes == 3 ? kOrders<1, 3>[o] : kOrders<1, 4>[o];
}
#endif
}  // namespace

void adaptivePack(const int32_t* v, int channels, std::vector<uint8_t>& out) {
  const int values = kAdaptiveFrames * channels, run = values / kRuns;
  // What each order costs. One more order is one more sum to undo, so it has
  // to save about a hundredth.
  constexpr int kOrderCost = 8;
  int32_t e[2 * (kAdaptiveFrames + kAdaptiveOrder)];
  std::copy(v - kAdaptiveOrder * channels, v + values, e);
  int32_t best[2 * kAdaptiveFrames], x[2 * kAdaptiveFrames];
  int bestBits[kRuns] = {}, order = 0, least = -1;
  for (int o = 0; o <= kAdaptiveOrder; ++o) {
    // The differences of the order before, from the end back.
    if (o > 0)
      for (int i = values + kAdaptiveOrder * channels - 1; i >= o * channels; --i) e[i] -= e[i - channels];
    for (int l = 0; l < kLanes; ++l)
      for (int t = 0; t < steps(channels); ++t)
        x[t * kLanes + l] = e[kAdaptiveOrder * channels + laneStart(l, channels) + t * channels];
    int bits[kRuns], cost = o * (3 * kLanes + kOrderCost);
    bool fits = true;
    for (int r = 0; r < kRuns; ++r) {
      const auto [lo, hi] = std::minmax_element(x + r * run, x + (r + 1) * run);
      bits[r] = bitsFor(*lo, *hi);
      fits = fits && bits[r] <= kMaxBits;
      cost += bits[r] * run / 8;
    }
    if (!fits || (least >= 0 && cost >= least)) continue;
    order = o;
    least = cost;
    std::copy_n(x, values, best);
    std::copy_n(bits, kRuns, bestBits);
  }
  out.push_back(static_cast<uint8_t>(order));
  for (const int b : bestBits) out.push_back(static_cast<uint8_t>(b));
  for (int o = 1; o <= order; ++o)
    for (int l = 0; l < kLanes; ++l)
      for (int b = 0; b < 3; ++b)
        out.push_back(static_cast<uint8_t>(static_cast<uint32_t>(v[laneStart(l, channels) - o * channels]) >> (8 * b)));
  for (int r = 0; r < kRuns; ++r) {
    uint64_t held = 0;
    int have = 0;
    const int w = bestBits[r];
    for (int i = 0; i < run && w > 0; ++i) {
      held |= static_cast<uint64_t>(static_cast<uint32_t>(best[r * run + i]) & ((1u << w) - 1u)) << have;
      for (have += w; have >= 8; have -= 8, held >>= 8) out.push_back(static_cast<uint8_t>(held));
    }
  }
}

size_t adaptiveUnpack(const uint8_t* p, size_t size, int channels, int valueBytes, unsigned char* out,
                      AdaptiveCode code) {
  if (size < static_cast<size_t>(kHead) || channels < 1 || channels > 2 || valueBytes < 2 || valueBytes > 4) return 0;
  const int order = p[0], run = kAdaptiveFrames * channels / kRuns;
  if (order > kAdaptiveOrder) return 0;
  size_t need = static_cast<size_t>(kHead + 3 * order * kLanes);
  for (int r = 0; r < kRuns; ++r) {
    if (p[1 + r] > kMaxBits) return 0;
    need += static_cast<size_t>(p[1 + r] * run / 8);
  }
  if (need > size) return 0;
#if defined(MP_AP_NEON) || defined(MP_AP_X86)
#if defined(MP_AP_X86)
  if (code == AdaptiveCode::Avx2) {
    avx2For(order, channels, valueBytes)(p + kHead, p + 1, out);
    return need;
  }
#endif
  if (code != AdaptiveCode::Plain) {
    vectorFor(order, channels, valueBytes)(p + kHead, p + 1, out);
    return need;
  }
#else
  (void)code;
#endif
  unpackPlain(p + kHead, order, p + 1, channels, valueBytes, out);
  return need;
}

}  // namespace mp
