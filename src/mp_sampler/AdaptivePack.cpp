// Masterpiece -- adaptive packing. See AdaptivePack.h.
#include "AdaptivePack.h"

#include <algorithm>
#include <array>
#include <cmath>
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
  // A run of no bits is nothing.
  for (auto& half : all[0].bytes)
    for (auto& b : half) b = 0x80;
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

#if defined(MP_AP_NEON) || defined(MP_AP_X86)
constexpr int kSteps = kAdaptiveFrames * 2 / kLanes;  // of a stereo group's lanes; a mono one's have half
constexpr int kEach = 4;                              // steps at a time

#if defined(MP_AP_NEON)
using Level = float32x4_t;
MP_AP_INLINE Level levelOf(float x) { return vdupq_n_f32(x); }
MP_AP_INLINE void addTo(float* out, V v, Level level) {
  vst1q_f32(out, vfmaq_f32(vld1q_f32(out), vcvtq_f32_s32(v), level));
}
MP_AP_INLINE V lowPairs(V a, V b) { return vzip1q_s32(a, b); }
MP_AP_INLINE V highPairs(V a, V b) { return vzip2q_s32(a, b); }
#else
using Level = __m128;
MP_AP_SSE41 MP_AP_INLINE Level levelOf(float x) { return _mm_set1_ps(x); }
MP_AP_SSE41 MP_AP_INLINE void addTo(float* out, V v, Level level) {
  _mm_storeu_ps(out, _mm_add_ps(_mm_loadu_ps(out), _mm_mul_ps(_mm_cvtepi32_ps(v), level)));
}
MP_AP_SSE41 MP_AP_INLINE V lowPairs(V a, V b) { return _mm_unpacklo_epi32(a, b); }
MP_AP_SSE41 MP_AP_INLINE V highPairs(V a, V b) { return _mm_unpackhi_epi32(a, b); }
#endif

// Where the values go: added to a sum, a sample's channels side by side in it,
// or written as they are, each channel by itself.
enum Into : int { kAddMono = 1, kAddStereo = 2, kHoldMono = 3, kHoldStereo = 4 };
constexpr int channelsOf(int into) { return into % 2 == 0 ? 2 : 1; }
#if defined(MP_AP_NEON)
MP_AP_INLINE void putFloats(float* out, V v) { vst1q_f32(out, vcvtq_f32_s32(v)); }
#else
MP_AP_SSE41 MP_AP_INLINE void putFloats(float* out, V v) { _mm_storeu_ps(out, _mm_cvtepi32_ps(v)); }
#endif

// The sums one step further, the order's last difference first.
#define MP_AP_SUM(x)                                   \
  if constexpr (Order > 4) x = s4 = add(s4, x);        \
  if constexpr (Order > 3) x = s3 = add(s3, x);        \
  if constexpr (Order > 2) x = s2 = add(s2, x);        \
  if constexpr (Order > 1) x = s1 = add(s1, x);        \
  if constexpr (Order > 0) x = s0 = add(s0, x);

// One group. Four steps of the four lanes come out as four frames of each lane, which lie in one place each.
template <int Order, int To>
MP_AP_FN void addGroup(const uint8_t* p, const uint8_t* bits, float gain, float* sum, ptrdiff_t apart) {
  constexpr int kLaneFrames = kSteps * channelsOf(To) / 2;
  // From lane to lane: a quarter of a mono group, or the other channel and the other half.
  const ptrdiff_t second = To == kHoldStereo ? apart : kLaneFrames;
  constexpr ptrdiff_t kThird = To == kHoldStereo ? kLaneFrames : 2 * kLaneFrames;
  V s0 = zero(), s1 = zero(), s2 = zero(), s3 = zero(), s4 = zero();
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
  const Level level = levelOf(gain);
  int at = 0;
  for (int r = 0; r < kRuns; ++r) {
    const int w = bits[r];
    const Unpack u(w);
    for (int i = 0; i < kLaneFrames / kRuns; i += kEach, at += kEach) {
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
      if constexpr (To == kAddStereo) {
        float* const x = sum + 2 * at;
        addTo(x, lows(a, b), level);
        addTo(x + 4, lows(c, d), level);
        addTo(x + 2 * kLaneFrames, highs(a, b), level);
        addTo(x + 2 * kLaneFrames + 4, highs(c, d), level);
      } else {
        const V l01 = lowPairs(a, b), h01 = highPairs(a, b), l23 = lowPairs(c, d), h23 = highPairs(c, d);
        float* const x = sum + at;
        if constexpr (To == kAddMono) {
          addTo(x, lows(l01, l23), level);
          addTo(x + second, highs(l01, l23), level);
          addTo(x + kThird, lows(h01, h23), level);
          addTo(x + kThird + second, highs(h01, h23), level);
        } else {
          putFloats(x, lows(l01, l23));
          putFloats(x + second, highs(l01, l23));
          putFloats(x + kThird, lows(h01, h23));
          putFloats(x + kThird + second, highs(h01, h23));
        }
      }
    }
  }
}
#undef MP_AP_SUM

#if defined(MP_AP_X86)
using W = __m256i;
MP_AP_AVX2 MP_AP_INLINE W both(const void* a, const void* b) {
  return _mm256_inserti128_si256(_mm256_castsi128_si256(_mm_loadu_si128(static_cast<const __m128i*>(a))),
                                 _mm_loadu_si128(static_cast<const __m128i*>(b)), 1);
}
// Two groups' runs side by side, each with a width of its own.
struct UnpackTwo {
  W b0, b1, u0, u1, down;
  int64_t second[2];
  MP_AP_AVX2 MP_AP_INLINE UnpackTwo(int v, int w) {
    const Layout &x = kLayouts[static_cast<size_t>(v)], &y = kLayouts[static_cast<size_t>(w)];
    b0 = both(x.bytes[0].data(), y.bytes[0].data());
    b1 = both(x.bytes[1].data(), y.bytes[1].data());
    u0 = both(x.up[0].data(), y.up[0].data());
    u1 = both(x.up[1].data(), y.up[1].data());
    down = _mm256_inserti128_si256(_mm256_set1_epi32(32 - v), _mm_set1_epi32(32 - w), 1);
    second[0] = x.second;
    second[1] = y.second;
  }
  MP_AP_AVX2 MP_AP_INLINE W first(const uint8_t* p, const uint8_t* q) const {
    return _mm256_srav_epi32(_mm256_sllv_epi32(_mm256_shuffle_epi8(both(p, q), b0), u0), down);
  }
  MP_AP_AVX2 MP_AP_INLINE W next(const uint8_t* p, const uint8_t* q) const {
    return _mm256_srav_epi32(_mm256_sllv_epi32(_mm256_shuffle_epi8(both(p + second[0], q + second[1]), b1), u1), down);
  }
};
MP_AP_AVX2 MP_AP_INLINE void addTo(float* out, W v, __m256 level) {
  _mm256_storeu_ps(out, _mm256_add_ps(_mm256_loadu_ps(out), _mm256_mul_ps(_mm256_cvtepi32_ps(v), level)));
}
MP_AP_AVX2 MP_AP_INLINE void addTo(float* a, float* b, W v, __m256 level) {
  const __m256 x = _mm256_mul_ps(_mm256_cvtepi32_ps(v), level);
  const __m256 y = _mm256_add_ps(x, _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_loadu_ps(a)), _mm_loadu_ps(b), 1));
  _mm_storeu_ps(a, _mm256_castps256_ps128(y));
  _mm_storeu_ps(b, _mm256_extractf128_ps(y, 1));
}

MP_AP_AVX2 MP_AP_INLINE void putFloats(float* a, float* b, W v) {
  const __m256 x = _mm256_cvtepi32_ps(v);
  _mm_storeu_ps(a, _mm256_castps256_ps128(x));
  _mm_storeu_ps(b, _mm256_extractf128_ps(x, 1));
}

// Two groups at once, `next` frames apart in the sum. A group of a lower order than the other's passes the sums above
// its own by: they start and stay at nothing (Mixed).
template <int Order, bool Mixed, int To>
MP_AP_AVX2 void addTwo(const uint8_t* p, const uint8_t* q, float gain, float* sum, ptrdiff_t apart) {
  constexpr int kLaneFrames = kSteps * channelsOf(To) / 2;
  const ptrdiff_t second = To == kHoldStereo ? apart : kLaneFrames;
  constexpr ptrdiff_t kThird = To == kHoldStereo ? kLaneFrames : 2 * kLaneFrames;
  const uint8_t *const pb = p + 1, *const qb = q + 1;
  const int po = p[0], qo = q[0];
  p += kHead;
  q += kHead;
  W s[5], keep[5];
  for (W& x : s) x = _mm256_setzero_si256();
  if constexpr (Order > 0) {
    V b[Order], c[Order];
    for (int o = 0; o < Order; ++o) {
      b[o] = o < po ? from24(p + 12 * o) : _mm_setzero_si128();
      c[o] = o < qo ? from24(q + 12 * o) : _mm_setzero_si128();
    }
    for (int o = 1; o < Order; ++o)
      for (int k = Order - 1; k >= o; --k) {
        b[k] = _mm_sub_epi32(b[k - 1], b[k]);
        c[k] = _mm_sub_epi32(c[k - 1], c[k]);
      }
    for (int o = 0; o < Order; ++o) {
      keep[o] = _mm256_inserti128_si256(_mm256_set1_epi32(o < po ? -1 : 0), _mm_set1_epi32(o < qo ? -1 : 0), 1);
      s[o] = _mm256_inserti128_si256(_mm256_castsi128_si256(b[o]), c[o], 1);
    }
    p += 12 * po;
    q += 12 * qo;
  }
  W s0 = s[0], s1 = s[1], s2 = s[2], s3 = s[3], s4 = s[4];
#define MP_AP_KEEP(k) (Mixed ? _mm256_and_si256(s##k, keep[k]) : s##k)
#define MP_AP_SUM(x)                                                          \
  if constexpr (Order > 4) x = s4 = _mm256_add_epi32(MP_AP_KEEP(4), x);       \
  if constexpr (Order > 3) x = s3 = _mm256_add_epi32(MP_AP_KEEP(3), x);       \
  if constexpr (Order > 2) x = s2 = _mm256_add_epi32(MP_AP_KEEP(2), x);       \
  if constexpr (Order > 1) x = s1 = _mm256_add_epi32(MP_AP_KEEP(1), x);       \
  if constexpr (Order > 0) x = s0 = _mm256_add_epi32(MP_AP_KEEP(0), x);
  const __m256 level = _mm256_set1_ps(gain);
  int at = 0;
  for (int r = 0; r < kRuns; ++r) {
    const int v = pb[r], w = qb[r];
    const UnpackTwo u(v, w);
    for (int i = 0; i < kLaneFrames / kRuns; i += kEach, at += kEach) {
      W a = u.first(p, q), b = u.next(p, q), c = u.first(p + v, q + w), d = u.next(p + v, q + w);
      p += 2 * v;
      q += 2 * w;
      MP_AP_SUM(a)
      MP_AP_SUM(b)
      MP_AP_SUM(c)
      MP_AP_SUM(d)
      if constexpr (To == kAddStereo) {
        // Four frames of a group in a row: its half of two pairs of steps.
        const W l01 = _mm256_unpacklo_epi64(a, b), h01 = _mm256_unpackhi_epi64(a, b);
        const W l23 = _mm256_unpacklo_epi64(c, d), h23 = _mm256_unpackhi_epi64(c, d);
        float* const x = sum + 2 * at;
        float* const y = x + 2 * kAdaptiveFrames;
        addTo(x, _mm256_permute2x128_si256(l01, l23, 0x20), level);
        addTo(x + 2 * kLaneFrames, _mm256_permute2x128_si256(h01, h23, 0x20), level);
        addTo(y, _mm256_permute2x128_si256(l01, l23, 0x31), level);
        addTo(y + 2 * kLaneFrames, _mm256_permute2x128_si256(h01, h23, 0x31), level);
      } else {
        const W l01 = _mm256_unpacklo_epi32(a, b), h01 = _mm256_unpackhi_epi32(a, b);
        const W l23 = _mm256_unpacklo_epi32(c, d), h23 = _mm256_unpackhi_epi32(c, d);
        float* const x = sum + at;
        float* const y = x + kAdaptiveFrames;
        if constexpr (To == kAddMono) {
          addTo(x, y, _mm256_unpacklo_epi64(l01, l23), level);
          addTo(x + second, y + second, _mm256_unpackhi_epi64(l01, l23), level);
          addTo(x + kThird, y + kThird, _mm256_unpacklo_epi64(h01, h23), level);
          addTo(x + kThird + second, y + kThird + second, _mm256_unpackhi_epi64(h01, h23), level);
        } else {
          putFloats(x, y, _mm256_unpacklo_epi64(l01, l23));
          putFloats(x + second, y + second, _mm256_unpackhi_epi64(l01, l23));
          putFloats(x + kThird, y + kThird, _mm256_unpacklo_epi64(h01, h23));
          putFloats(x + kThird + second, y + kThird + second, _mm256_unpackhi_epi64(h01, h23));
        }
      }
    }
  }
#undef MP_AP_SUM
#undef MP_AP_KEEP
}
using TwoFn = void (*)(const uint8_t*, const uint8_t*, float, float*, ptrdiff_t);
template <int To>
constexpr std::array<TwoFn, kAdaptiveOrder + 1> kSame = {addTwo<0, false, To>, addTwo<1, false, To>, addTwo<2, false, To>,
                                                         addTwo<3, false, To>, addTwo<4, false, To>, addTwo<5, false, To>};
template <int To>
constexpr std::array<TwoFn, kAdaptiveOrder + 1> kMixed = {addTwo<0, false, To>, addTwo<1, true, To>, addTwo<2, true, To>,
                                                          addTwo<3, true, To>, addTwo<4, true, To>, addTwo<5, true, To>};
#endif
using OneFn = void (*)(const uint8_t*, const uint8_t*, float, float*, ptrdiff_t);
template <int To>
constexpr std::array<OneFn, kAdaptiveOrder + 1> kOne = {addGroup<0, To>, addGroup<1, To>, addGroup<2, To>,
                                                        addGroup<3, To>, addGroup<4, To>, addGroup<5, To>};
#endif

// The bytes of the group at `p`, 0 when `size` bytes do not hold one.
size_t bytesOf(const uint8_t* p, size_t size, int channels) {
  if (size < static_cast<size_t>(kHead) || p[0] > kAdaptiveOrder) return 0;
  const int run = kAdaptiveFrames * channels / kRuns;
  size_t need = static_cast<size_t>(kHead + 3 * p[0] * kLanes);
  for (int r = 0; r < kRuns; ++r) {
    if (p[1 + r] > kMaxBits) return 0;
    need += static_cast<size_t>(p[1 + r] * run / 8);
  }
  return need > size ? 0 : need;
}
}  // namespace

namespace {
// What a group is written in before it goes to the stream: the head, five
// frames of each lane and 25 bits a value, and what the last store runs over.
constexpr size_t kGroupRoom = static_cast<size_t>(kHead + 3 * kLanes * kAdaptiveOrder + 2 * kAdaptiveFrames * kMaxBits / 8 + 16);

// The steps of the lanes, four values each: `x` from the first step on, with the
// kAdaptiveOrder steps before each lane ahead of it.
void toLanes(const int32_t* v, int channels, int32_t* x) {
  const int n = steps(channels);
  if (channels == 2) {
    const int32_t* const w = v + kAdaptiveFrames;
    for (int t = -kAdaptiveOrder; t < n; ++t) {
      int32_t* const to = x + t * kLanes;
      to[0] = v[2 * t];
      to[1] = v[2 * t + 1];
      to[2] = w[2 * t];
      to[3] = w[2 * t + 1];
    }
  } else {
    for (int t = -kAdaptiveOrder; t < n; ++t)
      for (int l = 0; l < kLanes; ++l) x[t * kLanes + l] = v[laneStart(l, 1) + t];
  }
}

// `count` values of `from`, each less the one four before it, into `to`: the next order's
// differences. What the values of each run have in their bits, a negative one's
// turned over, goes to `seen`: its highest bit is the largest value's.
void nextOrder(const int32_t* from, int32_t* to, int before, int run, uint32_t* seen) {
  for (int i = -before; i < 0; ++i) to[i] = from[i] - from[i - kLanes];
  for (int r = 0; r < kRuns; ++r, from += run, to += run) {
    uint32_t any[kLanes] = {}, sign[kLanes] = {};
    for (int i = 0; i < run; i += kLanes)
      for (int l = 0; l < kLanes; ++l) {
        const int32_t d = from[i + l] - from[i + l - kLanes];
        to[i + l] = d;
        any[l] |= static_cast<uint32_t>(d ^ (d >> 31));
        sign[l] |= static_cast<uint32_t>(d);
      }
    seen[2 * r] = any[0] | any[1] | any[2] | any[3];
    seen[2 * r + 1] = sign[0] | sign[1] | sign[2] | sign[3];
  }
}

// The bits a run needs: none when every value is nothing, or the sign's and what the largest needs.
int bitsOf(uint32_t any, uint32_t values) {
  if (values == 0) return 0;
  int bits = 1;
  while (any != 0) {
    any >>= 1;
    ++bits;
  }
  return bits;
}

// `count` values of `w` bits each, the first one's lowest bit first.
unsigned char* putBits(const int32_t* x, int count, int w, unsigned char* out) {
  const uint64_t mask = (uint64_t{1} << w) - 1;
  uint64_t held = 0;
  int have = 0;
  for (int i = 0; i < count; i += 2) {
    const uint64_t two = (static_cast<uint32_t>(x[i]) & mask) | (static_cast<uint32_t>(x[i + 1]) & mask) << w;
    held |= two << have;
    have += 2 * w;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    for (int b = 0; b < 8; ++b) out[b] = static_cast<unsigned char>(held >> (8 * b));
#else
    std::memcpy(out, &held, 8);
#endif
    out += have >> 3;
    held >>= have & ~7;
    have &= 7;
  }
  return out;
}
}  // namespace

void adaptivePack(const int32_t* v, int channels, SampleBytes& out) {
  const int values = kAdaptiveFrames * channels, run = values / kRuns;
  // What each order costs. One more order is one more sum to undo, so it has
  // to save about a hundredth.
  constexpr int kOrderCost = 8;
  // Each order's differences in the lanes' order, the steps before them first.
  constexpr int kBefore = kAdaptiveOrder * kLanes;
  int32_t room[kAdaptiveOrder + 1][kBefore + 2 * kAdaptiveFrames];
  int bits[kRuns] = {}, order = 0, least = -1;
  toLanes(v, channels, room[0] + kBefore);
  for (int o = 0; o <= kAdaptiveOrder; ++o) {
    uint32_t seen[2 * kRuns];
    if (o == 0) {
      const int32_t* x = room[0] + kBefore;
      for (int r = 0; r < kRuns; ++r, x += run) {
        uint32_t any = 0, sign = 0;
        for (int i = 0; i < run; ++i) {
          any |= static_cast<uint32_t>(x[i] ^ (x[i] >> 31));
          sign |= static_cast<uint32_t>(x[i]);
        }
        seen[2 * r] = any;
        seen[2 * r + 1] = sign;
      }
    } else {
      nextOrder(room[o - 1] + kBefore, room[o] + kBefore, (kAdaptiveOrder - o) * kLanes, run, seen);
    }
    int need[kRuns], cost = o * (3 * kLanes + kOrderCost);
    bool fits = true;
    for (int r = 0; r < kRuns; ++r) {
      need[r] = bitsOf(seen[2 * r], seen[2 * r + 1]);
      fits = fits && need[r] <= kMaxBits;
      cost += need[r] * run / 8;
    }
    if (!fits || (least >= 0 && cost >= least)) continue;
    order = o;
    least = cost;
    std::copy_n(need, kRuns, bits);
  }
  unsigned char group[kGroupRoom];
  unsigned char* p = group;
  *p++ = static_cast<unsigned char>(order);
  for (const int b : bits) *p++ = static_cast<unsigned char>(b);
  for (int o = 1; o <= order; ++o)
    for (int l = 0; l < kLanes; ++l)
      for (int b = 0; b < 3; ++b)
        *p++ = static_cast<unsigned char>(static_cast<uint32_t>(v[laneStart(l, channels) - o * channels]) >> (8 * b));
  const int32_t* const x = room[order] + kBefore;
  for (int r = 0; r < kRuns; ++r)
    if (bits[r] > 0) p = putBits(x + r * run, run, bits[r], p);
  out.insert(out.end(), group, p);
}

size_t adaptiveUnpack(const uint8_t* p, size_t size, int channels, int valueBytes, unsigned char* out,
                      AdaptiveCode code) {
  if (channels < 1 || channels > 2 || valueBytes < 2 || valueBytes > 4) return 0;
  const size_t need = bytesOf(p, size, channels);
  if (need == 0) return 0;
  const int order = p[0];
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

#if defined(MP_AP_NEON) || defined(MP_AP_X86)
namespace {
OneFn oneFor(int into, int order) {
  const auto o = static_cast<size_t>(order);
  return into == kAddMono ? kOne<kAddMono>[o] : into == kAddStereo ? kOne<kAddStereo>[o] : into == kHoldMono ? kOne<kHoldMono>[o] : kOne<kHoldStereo>[o];
}
#if defined(MP_AP_X86)
template <int To>
TwoFn twoOf(int a, int b) {
  return (a == b ? kSame<To> : kMixed<To>)[static_cast<size_t>(std::max(a, b))];
}
TwoFn twoFor(int into, int a, int b) {
  return into == kAddMono ? twoOf<kAddMono>(a, b) : into == kAddStereo ? twoOf<kAddStereo>(a, b) : into == kHoldMono ? twoOf<kHoldMono>(a, b) : twoOf<kHoldStereo>(a, b);
}
#endif
}  // namespace
#endif

const uint8_t* adaptiveHold(const uint8_t* p, const uint8_t* end, int count, int channels, float* l, float* r,
                            const uint8_t** starts, AdaptiveCode code) {
  if (channels < 1 || channels > 2) return nullptr;
  for (int g = 0; g < count; ++g) {
    const size_t bytes = p >= end ? 0 : bytesOf(p, static_cast<size_t>(end - p), channels);
    if (bytes == 0) return nullptr;
    starts[g] = p;
    p += bytes;
  }
  int g = 0;
#if defined(MP_AP_NEON) || defined(MP_AP_X86)
  const int into = channels == 2 ? kHoldStereo : kHoldMono;
  const ptrdiff_t apart = channels == 2 ? r - l : 0;
#endif
#if defined(MP_AP_X86)
  if (code == AdaptiveCode::Avx2)
    for (; g + 2 <= count; g += 2)
      twoFor(into, starts[g][0], starts[g + 1][0])(starts[g], starts[g + 1], 1.0f, l + g * kAdaptiveFrames, apart);
#endif
#if defined(MP_AP_NEON) || defined(MP_AP_X86)
  if (code != AdaptiveCode::Plain)
    for (; g < count; ++g)
      oneFor(into, starts[g][0])(starts[g] + kHead, starts[g] + 1, 1.0f, l + g * kAdaptiveFrames, apart);
#endif
  for (; g < count; ++g) {
    int32_t v[2 * kAdaptiveFrames];
    adaptiveUnpack(starts[g], static_cast<size_t>(end - starts[g]), channels, 4, reinterpret_cast<unsigned char*>(v), AdaptiveCode::Plain);
    for (int i = 0; i < kAdaptiveFrames; ++i) {
      l[g * kAdaptiveFrames + i] = static_cast<float>(v[i * channels]);
      if (channels == 2) r[g * kAdaptiveFrames + i] = static_cast<float>(v[2 * i + 1]);
    }
  }
  return p;
}

const uint8_t* adaptiveAdd(const uint8_t* p, const uint8_t* end, int count, int channels, float level, float* sum,
                           AdaptiveCode code) {
  if (channels < 1 || channels > 2 || count < 1 || count > kAdaptiveMostGroups) return nullptr;
  const uint8_t* at[kAdaptiveMostGroups + 1] = {p};
  for (int g = 0; g < count; ++g) {
    const size_t bytes = at[g] >= end ? 0 : bytesOf(at[g], static_cast<size_t>(end - at[g]), channels);
    if (bytes == 0) return nullptr;
    at[g + 1] = at[g] + bytes;
  }
  const size_t each = static_cast<size_t>(kAdaptiveFrames * channels);
  int g = 0;
#if defined(MP_AP_X86)
  if (code == AdaptiveCode::Avx2)
    for (; g + 2 <= count; g += 2, sum += 2 * each) {
      twoFor(channels == 2 ? kAddStereo : kAddMono, at[g][0], at[g + 1][0])(at[g], at[g + 1], level, sum, 0);
    }
#endif
#if defined(MP_AP_NEON) || defined(MP_AP_X86)
  if (code != AdaptiveCode::Plain)
    for (; g < count; ++g, sum += each)
      oneFor(channels == 2 ? kAddStereo : kAddMono, at[g][0])(at[g] + kHead, at[g] + 1, level, sum, 0);
#endif
  for (; g < count; ++g, sum += each) {
    int32_t v[2 * kAdaptiveFrames];
    adaptiveUnpack(at[g], static_cast<size_t>(end - at[g]), channels, 4, reinterpret_cast<unsigned char*>(v), AdaptiveCode::Plain);
    for (size_t i = 0; i < each; ++i) {
#if defined(MP_AP_NEON)
      sum[i] = std::fma(static_cast<float>(v[i]), level, sum[i]);  // one rounding, as addTo
#else
      sum[i] += static_cast<float>(v[i]) * level;
#endif
    }
  }
  return at[count];
}

int32_t adaptiveReaches(const uint8_t* p, int count, int channels) {
  int32_t most = 0;
  for (int g = 0; g < count; ++g) {
    const int order = p[0], run = kAdaptiveFrames * channels / kRuns;
    if (order > 0) {
      for (int l = 0; l < kLanes; ++l) {
        const uint8_t* const b = p + kHead + 3 * l;
        const uint32_t up = static_cast<uint32_t>(b[0]) << 8 | static_cast<uint32_t>(b[1]) << 16 | static_cast<uint32_t>(b[2]) << 24;
        most = std::max(most, std::abs(static_cast<int32_t>(up) >> 8));
      }
    } else {
      // The largest of a run needs all its bits: half of what they hold.
      for (int r = 0; r < kRuns; ++r) most = std::max(most, p[1 + r] > 1 ? int32_t{1} << (p[1 + r] - 2) : int32_t{p[1 + r]});
    }
    size_t need = static_cast<size_t>(kHead + 3 * order * kLanes);
    for (int r = 0; r < kRuns; ++r) need += static_cast<size_t>(p[1 + r] * run / 8);
    p += need;
  }
  return most;
}

}  // namespace mp
