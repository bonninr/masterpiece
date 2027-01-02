// SPDX-License-Identifier: GPL-3.0-only
#include "ReleaseAlign.h"

#include <cstring>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define MP_ALIGN_SSE2 1
#elif defined(__ARM_NEON) || defined(__ARM_NEON__) || defined(_M_ARM64)
#include <arm_neon.h>
#define MP_ALIGN_NEON 1
#endif
// Positions are doubles: two of them in a register.
#if defined(MP_ALIGN_SSE2) || defined(__aarch64__) || defined(_M_ARM64)
#define MP_ALIGN_FOUR 1
#endif

namespace mp::releasealign {
namespace {

// Four floats at once: the few operations the bins need.
#if defined(MP_ALIGN_SSE2)
using F4 = __m128;
inline F4 load(const float* p) { return _mm_loadu_ps(p); }
inline F4 all(float v) { return _mm_set1_ps(v); }
inline F4 add(F4 a, F4 b) { return _mm_add_ps(a, b); }
inline F4 sub(F4 a, F4 b) { return _mm_sub_ps(a, b); }
inline F4 mul(F4 a, F4 b) { return _mm_mul_ps(a, b); }
inline void store(float* p, F4 v) { _mm_storeu_ps(p, v); }
#elif defined(MP_ALIGN_NEON)
using F4 = float32x4_t;
inline F4 load(const float* p) { return vld1q_f32(p); }
inline F4 all(float v) { return vdupq_n_f32(v); }
inline F4 add(F4 a, F4 b) { return vaddq_f32(a, b); }
inline F4 sub(F4 a, F4 b) { return vsubq_f32(a, b); }
inline F4 mul(F4 a, F4 b) { return vmulq_f32(a, b); }
inline void store(float* p, F4 v) { vst1q_f32(p, v); }
#else
struct F4 { float v[4]; };
inline F4 load(const float* p) { return {{p[0], p[1], p[2], p[3]}}; }
inline F4 all(float v) { return {{v, v, v, v}}; }
template <class Op> inline F4 each(F4 a, F4 b, Op op) {
  return {{op(a.v[0], b.v[0]), op(a.v[1], b.v[1]), op(a.v[2], b.v[2]), op(a.v[3], b.v[3])}};
}
inline F4 add(F4 a, F4 b) { return each(a, b, [](float x, float y) { return x + y; }); }
inline F4 sub(F4 a, F4 b) { return each(a, b, [](float x, float y) { return x - y; }); }
inline F4 mul(F4 a, F4 b) { return each(a, b, [](float x, float y) { return x * y; }); }
inline void store(float* p, F4 v) { for (int i = 0; i < 4; ++i) p[i] = v.v[i]; }
#endif
inline double total(F4 v) {
  float f[4];
  store(f, v);
  return static_cast<double>(f[0]) + f[1] + f[2] + f[3];
}

constexpr double kTurnRadians = 2.0 * 3.14159265358979323846;
// The starts tried: kGrid over one period, then kFine either side of the best
// in steps an eighth as long. Every one is a whole number of 384ths of a
// period, and so is each harmonic's turn there: a table holds them all.
constexpr int kGrid = 48, kFine = 8, kSteps = kGrid * kFine;
struct Turns {
  float cs[kSteps], sn[kSteps];
  float gridCs[kHarmonics][kGrid], gridSn[kHarmonics][kGrid];
  Turns() {
    for (int i = 0; i < kSteps; ++i) {
      cs[i] = static_cast<float>(std::cos(kTurnRadians * i / kSteps));
      sn[i] = static_cast<float>(std::sin(kTurnRadians * i / kSteps));
    }
    for (int h = 0; h < kHarmonics; ++h)
      for (int g = 0; g < kGrid; ++g) {
        gridCs[h][g] = cs[(h + 1) * g * kFine % kSteps];
        gridSn[h][g] = sn[(h + 1) * g * kFine % kSteps];
      }
  }
};
const Turns kTurns;

// Loads four at a time, the last ones past n as silence.
inline F4 loadUpTo(const float* x, int k, int n) {
  if (k + 4 <= n) return load(x + k);
  float v[4] = {};
  for (int i = 0; k + i < n; ++i) v[i] = x[k + i];
  return load(v);
}

#if defined(MP_ALIGN_FOUR)
inline uint32_t fourBytes(const unsigned char* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return v;
}
// Four whole numbers, and the few operations the sums need.
#if defined(MP_ALIGN_SSE2)
using I4 = __m128i;
inline F4 floats(I4 v) { return _mm_cvtepi32_ps(v); }
inline I4 evens(I4 a, I4 b) { return _mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(a), _mm_castsi128_ps(b), _MM_SHUFFLE(2, 0, 2, 0))); }
inline I4 odds(I4 a, I4 b) { return _mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(a), _mm_castsi128_ps(b), _MM_SHUFFLE(3, 1, 3, 1))); }
// Two neighbours added: a0 + a1, a2 + a3, b0 + b1, b2 + b3.
inline I4 pairs(I4 a, I4 b) { return _mm_add_epi32(evens(a, b), odds(a, b)); }
inline I4 downEight(I4 v) { return _mm_srai_epi32(v, 8); }
inline I4 fourOf(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
  return _mm_set_epi32(static_cast<int>(d), static_cast<int>(c), static_cast<int>(b), static_cast<int>(a));
}
// Eight counts of two bytes, neighbours added; four of them as they are.
inline I4 pairsOf16(const unsigned char* a, const unsigned char* b) {
  const I4 v = _mm_unpacklo_epi64(_mm_loadl_epi64(reinterpret_cast<const I4*>(a)), _mm_loadl_epi64(reinterpret_cast<const I4*>(b)));
  return _mm_madd_epi16(v, _mm_set1_epi16(1));
}
inline I4 four16(uint32_t a, uint32_t b) {
  const I4 v = _mm_unpacklo_epi32(_mm_cvtsi32_si128(static_cast<int>(a)), _mm_cvtsi32_si128(static_cast<int>(b)));
  return _mm_srai_epi32(_mm_unpacklo_epi16(v, v), 16);
}
#else
using I4 = int32x4_t;
inline F4 floats(I4 v) { return vcvtq_f32_s32(v); }
inline I4 evens(I4 a, I4 b) { return vuzp1q_s32(a, b); }
inline I4 odds(I4 a, I4 b) { return vuzp2q_s32(a, b); }
inline I4 pairs(I4 a, I4 b) { return vpaddq_s32(a, b); }
inline I4 downEight(I4 v) { return vshrq_n_s32(v, 8); }
inline I4 fourOf(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
  const uint32x2_t ab = vset_lane_u32(b, vdup_n_u32(a), 1), cd = vset_lane_u32(d, vdup_n_u32(c), 1);
  return vreinterpretq_s32_u32(vcombine_u32(ab, cd));
}
inline I4 pairsOf16(const unsigned char* a, const unsigned char* b) {
  return vpaddlq_s16(vreinterpretq_s16_u8(vcombine_u8(vld1_u8(a), vld1_u8(b))));
}
inline I4 four16(uint32_t a, uint32_t b) { return vmovl_s16(vreinterpret_s16_u32(vset_lane_u32(b, vdup_n_u32(a), 1))); }
#endif

// The channels' sums of two reads, of each the frame it stands on and the one
// after it: i, i + 1, j, j + 1. A float holds every one of them exactly. A
// count of three bytes comes at the top of four, its neighbour's byte below
// it, and is shifted down: nothing past the two frames is loaded.
template <int Bytes, int Channels>
inline I4 twoReads(const unsigned char* data, int64_t i, int64_t j) {
  const unsigned char* const a = data + i * (Bytes * Channels);
  const unsigned char* const b = data + j * (Bytes * Channels);
  if constexpr (Bytes == 2 && Channels == 2) return pairsOf16(a, b);
  else if constexpr (Bytes == 2) return four16(fourBytes(a), fourBytes(b));
  else if constexpr (Channels == 1)
    return downEight(fourOf(fourBytes(a) << 8, fourBytes(a + 2), fourBytes(b) << 8, fourBytes(b + 2)));
  else
    return pairs(downEight(fourOf(fourBytes(a) << 8, fourBytes(a + 2), fourBytes(a + 6) << 8, fourBytes(a + 8))),
                 downEight(fourOf(fourBytes(b) << 8, fourBytes(b + 2), fourBytes(b + 6) << 8, fourBytes(b + 8))));
}

// Four places a step apart: the frame each stands on and how far past it.
// They are added up one after the other, as Path::go() does.
inline F4 fourPlaces(double& p, double step, int64_t* i) {
  const double p1 = p + step, p2 = p1 + step, p3 = p2 + step;
#if defined(MP_ALIGN_SSE2)
  const __m128d a = _mm_set_pd(p1, p), b = _mm_set_pd(p3, p2);
  const __m128i ka = _mm_cvttpd_epi32(a), kb = _mm_cvttpd_epi32(b);
  i[0] = _mm_cvtsi128_si32(ka);
  i[1] = _mm_cvtsi128_si32(_mm_shuffle_epi32(ka, 1));
  i[2] = _mm_cvtsi128_si32(kb);
  i[3] = _mm_cvtsi128_si32(_mm_shuffle_epi32(kb, 1));
  p = p3 + step;
  return _mm_movelh_ps(_mm_cvtpd_ps(_mm_sub_pd(a, _mm_cvtepi32_pd(ka))), _mm_cvtpd_ps(_mm_sub_pd(b, _mm_cvtepi32_pd(kb))));
#else
  const float64x2_t a = vsetq_lane_f64(p1, vdupq_n_f64(p), 1), b = vsetq_lane_f64(p3, vdupq_n_f64(p2), 1);
  const int64x2_t ka = vcvtq_s64_f64(a), kb = vcvtq_s64_f64(b);
  i[0] = vgetq_lane_s64(ka, 0);
  i[1] = vgetq_lane_s64(ka, 1);
  i[2] = vgetq_lane_s64(kb, 0);
  i[3] = vgetq_lane_s64(kb, 1);
  p = p3 + step;
  return vcvt_high_f32_f64(vcvt_f32_f64(vsubq_f64(a, vcvtq_f64_s64(ka))), vsubq_f64(b, vcvtq_f64_s64(kb)));
#endif
}

// `n` reads, a multiple of four, none of them at the loop's end: the numbers
// the plain sums give, to the bit.
template <int Bytes, int Channels>
void sumsFour(const unsigned char* data, float scale, Path& path, int n, float* out) {
  const F4 gain = all(scale);
  double p = path.pos;
  const double step = path.step;
  if (p == std::floor(p) && step == std::floor(step)) {
    auto i = static_cast<int64_t>(p);
    const auto by = static_cast<int64_t>(step);
    for (int k = 0; k < n; k += 4, i += 4 * by) {
      // One after another, two frames to a load.
      if (Bytes == 2 && Channels == 2 && by == 1)
        store(out + k, mul(floats(twoReads<Bytes, Channels>(data, i, i + 2)), gain));
      else
        store(out + k, mul(floats(evens(twoReads<Bytes, Channels>(data, i, i + by),
                                        twoReads<Bytes, Channels>(data, i + 2 * by, i + 3 * by))), gain));
    }
    path.pos = static_cast<double>(i);
    return;
  }
  for (int k = 0; k < n; k += 4) {
    int64_t i[4];
    const F4 t = fourPlaces(p, step, i);
    const I4 x = twoReads<Bytes, Channels>(data, i[0], i[1]), y = twoReads<Bytes, Channels>(data, i[2], i[3]);
    const F4 a = floats(evens(x, y)), b = floats(odds(x, y));
    store(out + k, mul(add(a, mul(sub(b, a), t)), gain));
  }
  path.pos = p;
}
#endif

// `n` reads of counts of `Bytes` bytes each.
template <int Bytes, class Value>
void sumsOfCounts(const unsigned char* data, Value value, int channels, double scale, Path path, int n, float* out) {
#if defined(MP_ALIGN_FOUR)
  const auto four = channels == 2 ? sumsFour<Bytes, 2> : sumsFour<Bytes, 1>;
  const bool fits = channels <= 2 && path.pos + path.step * n < 2.0e9;
  path.wrap();
  while (fits && n >= 4) {
    // As far as the loop's end, a read short of it.
    double clear = n;
    if (path.loopLen > 0.0) clear = std::min(clear, (path.loopEnd - 1.0 - path.pos) / path.step);
    const int run = static_cast<int>(clear) & ~3;
    if (run > 0) {
      four(data, static_cast<float>(scale), path, run, out);
      path.wrap();
      n -= run;
      out += run;
    } else {
      sumsOf(value, channels, scale, path, 1, out);
      path.go();
      --n;
      ++out;
    }
  }
#else
  (void)data;
#endif
  sumsOf(value, channels, scale, path, n, out);
}

}  // namespace

bool sumsOf(const SampleBuffer& b, const Unpacked& unpacked, const Path& path, int n, float* out) {
  const auto wide = [&](const Pcm24* p, const Path& from) {
    sumsOfCounts<3>(reinterpret_cast<const unsigned char*>(p), [p](size_t i) { return static_cast<float>(p[i]); },
                    b.numChannels, b.pcmScale, from, n, out);
  };
  const auto narrow = [&](const int16_t* p, const Path& from) {
    sumsOfCounts<2>(reinterpret_cast<const unsigned char*>(p), [p](size_t i) { return p[i]; }, b.numChannels, b.pcmScale,
                    from, n, out);
  };
  if (b.coded != nullptr) {
    if (!holds(unpacked, path, n)) return false;
    Path from = path;
    from.pos -= static_cast<double>(unpacked.start);
    from.loopLen = 0.0;
    if (unpacked.wide) wide(reinterpret_cast<const Pcm24*>(unpacked.data), from);
    else narrow(reinterpret_cast<const int16_t*>(unpacked.data), from);
    return true;
  }
  if (!b.pcm20.empty())
    sumsOf([p = b.pcm20.data()](size_t i) { return pcm20At(p, i); }, b.numChannels, b.pcmScale, path, n, out);
  else if (!b.pcm24.empty()) wide(b.pcm24.data(), path);
  else if (!b.pcm16.empty()) narrow(b.pcm16.data(), path);
  else sumsOf([p = b.frames.data()](size_t i) { return p[i]; }, b.numChannels, 1.0, path, n, out);
  return true;
}

Turn turnOf(double step) {
  Turn t;
  for (int i = 0; i < 4; ++i) {
    t.c[i] = static_cast<float>(std::cos(step * i));
    t.s[i] = static_cast<float>(std::sin(step * i));
  }
  t.cs = static_cast<float>(std::cos(4.0 * step));
  t.sn = static_cast<float>(std::sin(4.0 * step));
  return t;
}

void bins(const float* side, int n, const Turn& turn, Bins& out) {
  const F4 cs = all(turn.cs), sn = all(turn.sn);
  const F4 zero = all(0.0f);
  F4 c1 = load(turn.c), s1 = load(turn.s);
  F4 re[kHarmonics] = {zero, zero, zero}, im[kHarmonics] = {zero, zero, zero};
  F4 energy = zero;
  for (int k = 0; k < n; k += 4) {
    const F4 x = loadUpTo(side, k, n);
    energy = add(energy, mul(x, x));
    F4 c = c1, s = s1;  // harmonic h's phasor, as a power of the fundamental's
    for (int h = 0; h < kHarmonics; ++h) {
      re[h] = add(re[h], mul(x, c));
      im[h] = sub(im[h], mul(x, s));
      const F4 next = sub(mul(c, c1), mul(s, s1));
      s = add(mul(c, s1), mul(s, c1));
      c = next;
    }
    const F4 next = sub(mul(c1, cs), mul(s1, sn));
    s1 = add(mul(c1, sn), mul(s1, cs));
    c1 = next;
  }
  for (int h = 0; h < kHarmonics; ++h) {
    out.re[h] = total(re[h]);
    out.im[h] = total(im[h]);
  }
  out.energy = total(energy);
}
double bestStart(const Bins& a, const Bins& r) {
  // |A||R| cos(arg A - arg R - t) is Re(A conj R) cos t + Im(A conj R) sin t.
  float x[kHarmonics], y[kHarmonics];
  double most = 0.0;
  for (int h = 0; h < kHarmonics; ++h)
    most = std::max({most, std::fabs(a.re[h] * r.re[h] + a.im[h] * r.im[h]), std::fabs(a.im[h] * r.re[h] - a.re[h] * r.im[h])});
  if (!(most > 0.0)) return 0.0;
  for (int h = 0; h < kHarmonics; ++h) {
    x[h] = static_cast<float>((a.re[h] * r.re[h] + a.im[h] * r.im[h]) / most);
    y[h] = static_cast<float>((a.im[h] * r.re[h] - a.re[h] * r.im[h]) / most);
  }
  float score[kGrid];
  for (int g = 0; g < kGrid; ++g)
    score[g] = x[0] * kTurns.gridCs[0][g] + y[0] * kTurns.gridSn[0][g] + x[1] * kTurns.gridCs[1][g] +
               y[1] * kTurns.gridSn[1][g] + x[2] * kTurns.gridCs[2][g] + y[2] * kTurns.gridSn[2][g];
  int grid = 0;
  for (int g = 1; g < kGrid; ++g)
    if (score[g] > score[grid]) grid = g;
  float best = score[grid];
  int at = grid * kFine;
  for (int f = -kFine; f <= kFine; ++f) {
    const int i = (grid * kFine + f + kSteps) % kSteps;
    float v = 0.0f;
    for (int h = 0; h < kHarmonics; ++h) v += x[h] * kTurns.cs[(h + 1) * i % kSteps] + y[h] * kTurns.sn[(h + 1) * i % kSteps];
    if (v > best) best = v, at = i;
  }
  return static_cast<double>(at) / kSteps;
}

}  // namespace mp::releasealign
