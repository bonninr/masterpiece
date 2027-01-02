#include "SimdRun.h"

#include "VoiceEngine.h"

#include <type_traits>
#include <algorithm>
#include <cmath>
#include <cstdlib>

#if defined(_M_X64) || defined(__x86_64__)
#define MP_SIMD_X86 1
#include <immintrin.h>
#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#define MP_AVX2
#else
#define MP_AVX2 __attribute__((target("avx2")))
#endif
#if defined(_MSC_VER) && !defined(__clang__)
#define MP_SSSE3
#else
#define MP_SSSE3 __attribute__((target("ssse3")))
#endif
#elif defined(__ARM_NEON) || defined(__ARM_NEON__)
#define MP_SIMD_NEON 1
#include <arm_neon.h>
#endif

namespace mp::simd {

namespace {

// The engine's interpolation, operation for operation (VoiceEngine.cpp).
inline float hermite(float xm1, float x0, float x1, float x2, float t) {
  const float c = (x1 - xm1) * 0.5f;
  const float v = x0 - x1;
  const float w = c + v;
  const float a = w + v + (x2 - x0) * 0.5f;
  const float b = w + a;
  return ((((a * t) - b) * t + c) * t + x0);
}

// One frame the way the per-frame reader does it, for the few frames at the
// end of a run that do not fill a vector.
template <typename T>
inline void scalarFrame(const T* data, int channels, int64_t k, float t, float env,
                        float* const* out, int numChannels, int i) {
  for (int ch = 0; ch < numChannels; ++ch) {
    const int srcCh = ch < channels ? ch : channels - 1;
    const T* p = data + (k - 1) * channels + srcCh;
    out[ch][i] += hermite(static_cast<float>(p[0]), static_cast<float>(p[channels]),
                          static_cast<float>(p[2 * channels]),
                          static_cast<float>(p[3 * channels]), t) *
                  env;
  }
}

// Twenty-bit samples are packed, so a frame's four taps are four decoded
// values rather than four neighbours in an array.
inline void scalarFrame(const Pcm20* data, int channels, int64_t k, float t, float env,
                        float* const* out, int numChannels, int i) {
  for (int ch = 0; ch < numChannels; ++ch) {
    const int srcCh = ch < channels ? ch : channels - 1;
    const size_t base = static_cast<size_t>((k - 1) * channels + srcCh);
    const size_t step = static_cast<size_t>(channels);
    out[ch][i] += hermite(static_cast<float>(pcm20At(data, base)),
                          static_cast<float>(pcm20At(data, base + step)),
                          static_cast<float>(pcm20At(data, base + 2 * step)),
                          static_cast<float>(pcm20At(data, base + 3 * step)), t) *
                  env;
  }
}

// A run whose pitch and level move from frame to frame -- a tremulant -- is
// given as two arrays, one step and one level per frame; without them every
// frame takes `ratio` and `env`. A step that moves in a straight line needs no
// array: it grows by `grow` a frame (renderRunSweep).
struct PerFrame {
  const double* ratios = nullptr;
  const float* envs = nullptr;
  double grow = 0.0;
  Taps taps = Taps::Four;
};

// Every run takes `base`, the frame `data` starts at (SimdRun.h). The frame a
// tap is read from is counted from there; its fraction comes from the whole
// position, as it does for a sample held whole.
template <typename T>
double runScalar(const T* data, int channels, double cursor, double ratio, float env,
                 float* const* out, int numChannels, int start, int frames, PerFrame pf = {},
                 int first = 0, int64_t base = 0) {
  double p = cursor;
  for (int j = 0; j < frames; ++j) {
    const auto k = static_cast<int64_t>(p);
    scalarFrame(data, channels, k - base, static_cast<float>(p - static_cast<double>(k)),
                pf.envs != nullptr ? pf.envs[first + j] : env, out, numChannels, start + j);
    p += pf.ratios != nullptr ? pf.ratios[first + j] : ratio;
    ratio += pf.grow;
  }
  return p;
}

#if defined(MP_SIMD_X86)
// One frame's four taps for up to two channels, defined with the SSE2 path
// below; the AVX2 path takes them too when its frames read consecutive taps.
inline void tapsSse(const float* data, int channels, int64_t k, __m128* ch);
inline void tapsSse(const int16_t* data, int channels, int64_t k, __m128* ch);
inline void tapsSse(const Pcm24* data, int channels, int64_t k, __m128* ch);
inline void tapsSse(const Pcm20* data, int channels, int64_t k, __m128* ch);

// Four frames at consecutive positions k .. k+3 read the seven frames k-1 to
// k+5 between them: the taps of the first frame (k-1 .. k+2) and of the last
// (k+2 .. k+5) hold all seven. Each tap across the four frames is that run
// moved on by one, so three shuffles make what four tap loads and a
// transpose made, from the same values: the result is the same to the bit.
// Organ samples play close to the pitch they were recorded at, so nearly
// every group of frames reads this way.
inline void slideTaps(__m128 first, __m128 last, __m128& xm1, __m128& x0, __m128& x1, __m128& x2) {
  const __m128 u = _mm_shuffle_ps(first, last, _MM_SHUFFLE(1, 1, 3, 3));  // f3 f3 l1 l1
  xm1 = first;                                                            // k-1 .. k+2
  x0 = _mm_shuffle_ps(first, u, _MM_SHUFFLE(2, 0, 2, 1));                 // k   .. k+3
  x1 = _mm_shuffle_ps(first, last, _MM_SHUFFLE(2, 1, 3, 2));              // k+1 .. k+4
  x2 = last;                                                              // k+2 .. k+5
}

// ---------------------------------------------------------------- AVX2

MP_AVX2 inline __m256 hermite8(__m256 xm1, __m256 x0, __m256 x1, __m256 x2, __m256 t) {
  const __m256 half = _mm256_set1_ps(0.5f);
  const __m256 c = _mm256_mul_ps(_mm256_sub_ps(x1, xm1), half);
  const __m256 v = _mm256_sub_ps(x0, x1);
  const __m256 w = _mm256_add_ps(c, v);
  const __m256 a = _mm256_add_ps(_mm256_add_ps(w, v), _mm256_mul_ps(_mm256_sub_ps(x2, x0), half));
  const __m256 b = _mm256_add_ps(w, a);
  __m256 r = _mm256_sub_ps(_mm256_mul_ps(a, t), b);
  r = _mm256_add_ps(_mm256_mul_ps(r, t), c);
  return _mm256_add_ps(_mm256_mul_ps(r, t), x0);
}

// Eight taps, one per frame, at element indices `e` (frame * channels +
// channel) past `data`. The integer formats fetch 32 bits and sign-extend,
// reading up to two bytes beyond the tap: kRunMargin keeps that inside the
// resident storage.
MP_AVX2 inline __m256 gather8(const float* data, __m256i e) {
  return _mm256_i32gather_ps(data, e, 4);
}
MP_AVX2 inline __m256 gather8(const int16_t* data, __m256i e) {
  const __m256i g = _mm256_i32gather_epi32(reinterpret_cast<const int*>(data), e, 2);
  return _mm256_cvtepi32_ps(_mm256_srai_epi32(_mm256_slli_epi32(g, 16), 16));
}
MP_AVX2 inline __m256 gather8(const Pcm24* data, __m256i e) {
  const __m256i bytes = _mm256_add_epi32(_mm256_add_epi32(e, e), e);
  const __m256i g = _mm256_i32gather_epi32(reinterpret_cast<const int*>(data), bytes, 1);
  return _mm256_cvtepi32_ps(_mm256_srai_epi32(_mm256_slli_epi32(g, 8), 8));
}
// Packed twenty-bit samples: sample i lives at byte (i*5)>>1, at bit
// (i&1)*4 of the little-endian word there. The gather reads four bytes and
// the shift brings the sample to the bottom of the word; twenty bits are
// then sign-extended, which is what the two shifts do.
//
// The byte offset and the shift come out of one shift of the index: i*5 is
// (i<<2)+i, and the bit the sample starts at is the low bit of i, which the
// same (i<<2) carries.
MP_AVX2 inline __m256 gather8(const Pcm20* data, __m256i e) {
  const __m256i four = _mm256_slli_epi32(e, 2);
  const __m256i bytes = _mm256_srli_epi32(_mm256_add_epi32(four, e), 1);
  const __m256i shift = _mm256_and_si256(four, _mm256_set1_epi32(4));
  const __m256i g = _mm256_i32gather_epi32(reinterpret_cast<const int*>(data), bytes, 1);
  const __m256i v = _mm256_srlv_epi32(g, shift);
  return _mm256_cvtepi32_ps(_mm256_srai_epi32(_mm256_slli_epi32(v, 12), 12));
}

// Whether a run's positions are exact in double arithmetic: the cursor and
// the step on a grid of 2^-28 frame and every position under 2^24 frames. A
// sum of such numbers has no rounding, so the positions summed a frame at a
// time, as the per-frame reader sums them, are the same numbers as
// cursor + l * step: the eight of a group are then made at once, with no
// chain of additions from one frame to the next.
inline bool exactRun(double cursor, double ratio, int frames) { return gridExact(cursor, ratio, frames); }

// Eight consecutive frames from `p`, the left and the right as floats (a mono
// sample gives the same in both). False for a format with no such load.
MP_AVX2 inline bool frames8(const int16_t* p, int channels, __m256& l, __m256& r) {
  if (channels == 1) {
    l = r = _mm256_cvtepi32_ps(
        _mm256_cvtepi16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p))));
    return true;
  }
  const __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p));
  const __m256i pick = _mm256_setr_epi8(0, 1, 4, 5, 8, 9, 12, 13, 2, 3, 6, 7, 10, 11, 14, 15,
                                        0, 1, 4, 5, 8, 9, 12, 13, 2, 3, 6, 7, 10, 11, 14, 15);
  const __m256i s = _mm256_permute4x64_epi64(_mm256_shuffle_epi8(v, pick), 0xD8);
  l = _mm256_cvtepi32_ps(_mm256_cvtepi16_epi32(_mm256_castsi256_si128(s)));
  r = _mm256_cvtepi32_ps(_mm256_cvtepi16_epi32(_mm256_extracti128_si256(s, 1)));
  return true;
}
MP_AVX2 inline bool frames8(const float* p, int channels, __m256& l, __m256& r) {
  if (channels == 1) {
    l = r = _mm256_loadu_ps(p);
    return true;
  }
  const __m256 a = _mm256_loadu_ps(p), b = _mm256_loadu_ps(p + 8);
  // L0 L1 L4 L5 | L2 L3 L6 L7 in the lanes, then the quarters put in order.
  l = _mm256_castpd_ps(_mm256_permute4x64_pd(
      _mm256_castps_pd(_mm256_shuffle_ps(a, b, _MM_SHUFFLE(2, 0, 2, 0))), 0xD8));
  r = _mm256_castpd_ps(_mm256_permute4x64_pd(
      _mm256_castps_pd(_mm256_shuffle_ps(a, b, _MM_SHUFFLE(3, 1, 3, 1))), 0xD8));
  return true;
}
// Eight 24-bit counts from twenty-four bytes, sign-extended: two 16-byte
// loads twelve bytes apart, each count's three bytes moved to the top of its
// lane and shifted down with the sign. The second load reads four bytes past
// the twenty-four; kRunMargin leaves at least two frames there.
MP_AVX2 inline __m256 widen24x8(const Pcm24* p) {
  const __m256i v = _mm256_set_m128i(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + 4)),
                                     _mm_loadu_si128(reinterpret_cast<const __m128i*>(p)));
  const __m256i pick = _mm256_setr_epi8(-1, 0, 1, 2, -1, 3, 4, 5, -1, 6, 7, 8, -1, 9, 10, 11,
                                        -1, 0, 1, 2, -1, 3, 4, 5, -1, 6, 7, 8, -1, 9, 10, 11);
  return _mm256_cvtepi32_ps(_mm256_srai_epi32(_mm256_shuffle_epi8(v, pick), 8));
}
MP_AVX2 inline bool frames8(const Pcm24* p, int channels, __m256& l, __m256& r) {
  if (channels == 1) {
    l = r = widen24x8(p);
    return true;
  }
  const __m256 a = widen24x8(p), b = widen24x8(p + 8);
  l = _mm256_castpd_ps(_mm256_permute4x64_pd(
      _mm256_castps_pd(_mm256_shuffle_ps(a, b, _MM_SHUFFLE(2, 0, 2, 0))), 0xD8));
  r = _mm256_castpd_ps(_mm256_permute4x64_pd(
      _mm256_castps_pd(_mm256_shuffle_ps(a, b, _MM_SHUFFLE(3, 1, 3, 1))), 0xD8));
  return true;
}
MP_AVX2 inline bool frames8(const Pcm20*, int, __m256&, __m256&) { return false; }
template <typename T>
constexpr bool kHasFrames8 =
    std::is_same_v<T, int16_t> || std::is_same_v<T, float> || std::is_same_v<T, Pcm24>;

// A run at exactly the recorded pitch from a whole frame: every fraction is
// zero and the interpolation of four taps at zero is the second of them, so
// the frames are read and added at their level with no interpolation. The
// same values as the general run, to the bit.
template <typename T, int Channels>
MP_AVX2 bool runAvx2Unity(const T* data, int64_t k, float env, const float* envs, float* o0,
                          float* o1, int frames, int& done) {
  if constexpr (!kHasFrames8<T>) return false;
  __m256 l, r;
  const __m256 envv = _mm256_set1_ps(env);
  int j = 0;
  for (; j + 8 <= frames; j += 8) {
    frames8(data + (k + j) * Channels, Channels, l, r);
    const __m256 level = envs != nullptr ? _mm256_loadu_ps(envs + j) : envv;
    _mm256_storeu_ps(o0 + j, _mm256_add_ps(_mm256_loadu_ps(o0 + j), _mm256_mul_ps(l, level)));
    _mm256_storeu_ps(o1 + j, _mm256_add_ps(_mm256_loadu_ps(o1 + j), _mm256_mul_ps(r, level)));
  }
  done = j;
  return true;
}

// A run whose positions are exact (exactRun): the eight of a group at once.
// A group of consecutive frames, nearly every group of a voice near its
// recorded pitch, reads its taps as four runs of eight frames.
// With Sweep the step grows by `grow` a frame.
template <typename T, int Channels, bool Sweep>
MP_AVX2 double runAvx2Exact(const T* data, double cursor, double& ratio, double grow, float env,
                            const float* envs, float* const* out, int start, int frames,
                            int64_t origin, int& done) {
  const __m256 envv = _mm256_set1_ps(env);
  const __m256i step = _mm256_set1_epi32(Channels);
  float* const o0 = out[0] + start;
  float* const o1 = out[1] + start;
  const __m256d toLo = _mm256_setr_pd(0.0, 1.0, 2.0, 3.0), toHi = _mm256_setr_pd(4.0, 5.0, 6.0, 7.0);
  __m256d lanesLo = _mm256_mul_pd(toLo, _mm256_set1_pd(ratio));
  __m256d lanesHi = _mm256_mul_pd(toHi, _mm256_set1_pd(ratio));
  // What the growing step adds to each frame of a group: l * (l - 1) / 2.
  const __m256d grownLo = _mm256_mul_pd(_mm256_setr_pd(0.0, 0.0, 1.0, 3.0), _mm256_set1_pd(grow));
  const __m256d grownHi = _mm256_mul_pd(_mm256_setr_pd(6.0, 10.0, 15.0, 21.0), _mm256_set1_pd(grow));
  constexpr bool whole = kHasFrames8<T>;
  double p = cursor;
  int j = 0;
  for (; j + 8 <= frames; j += 8) {
    const __m256d pv = _mm256_set1_pd(p);
    if constexpr (Sweep) {
      const __m256d now = _mm256_set1_pd(ratio);
      lanesLo = _mm256_add_pd(_mm256_mul_pd(toLo, now), grownLo);
      lanesHi = _mm256_add_pd(_mm256_mul_pd(toHi, now), grownHi);
    }
    const __m256d plo = _mm256_add_pd(pv, lanesLo), phi = _mm256_add_pd(pv, lanesHi);
    const __m128i klo = _mm256_cvttpd_epi32(plo), khi = _mm256_cvttpd_epi32(phi);
    const __m256 t = _mm256_set_m128(_mm256_cvtpd_ps(_mm256_sub_pd(phi, _mm256_cvtepi32_pd(khi))),
                                     _mm256_cvtpd_ps(_mm256_sub_pd(plo, _mm256_cvtepi32_pd(klo))));
    const int64_t k0 = _mm_cvtsi128_si32(klo);
    // At one step a group that spans seven frames is consecutive. A step that
    // passes the recorded pitch inside the group can stand on a frame and
    // jump the next: every frame is looked at.
    bool slide = _mm_extract_epi32(khi, 3) == static_cast<int>(k0) + 7;
    if constexpr (Sweep)
      slide = slide && _mm256_movemask_epi8(_mm256_cmpeq_epi32(
                           _mm256_set_m128i(khi, klo),
                           _mm256_add_epi32(_mm256_set1_epi32(static_cast<int>(k0)),
                                            _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7)))) == -1;
    const __m256 level = envs != nullptr ? _mm256_loadu_ps(envs + j) : envv;
    __m256 y[2];
    if (slide && whole) {
      const T* d = data + (k0 - origin) * Channels;
      __m256 lm, rm, l0, r0, l1, r1, l2, r2;
      frames8(d - Channels, Channels, lm, rm);
      frames8(d, Channels, l0, r0);
      frames8(d + Channels, Channels, l1, r1);
      frames8(d + 2 * Channels, Channels, l2, r2);
      y[0] = _mm256_mul_ps(hermite8(lm, l0, l1, l2, t), level);
      if (Channels == 2) y[1] = _mm256_mul_ps(hermite8(rm, r0, r1, r2, t), level);
    } else if (slide) {
      __m128 a0[2], a3[2], b0[2], b3[2];
      tapsSse(data, Channels, k0 - origin, a0);
      tapsSse(data, Channels, k0 + 3 - origin, a3);
      tapsSse(data, Channels, k0 + 4 - origin, b0);
      tapsSse(data, Channels, k0 + 7 - origin, b3);
      for (int c = 0; c < Channels; ++c) {
        __m128 lm1, l0, l1, l2, hm1, h0, h1, h2;
        slideTaps(a0[c], a3[c], lm1, l0, l1, l2);
        slideTaps(b0[c], b3[c], hm1, h0, h1, h2);
        y[c] = _mm256_mul_ps(hermite8(_mm256_set_m128(hm1, lm1), _mm256_set_m128(h0, l0),
                                      _mm256_set_m128(h1, l1), _mm256_set_m128(h2, l2), t),
                             level);
      }
    } else {
      const __m256i kv = _mm256_set_m128i(khi, klo);
      const __m256i b = _mm256_mullo_epi32(
          _mm256_sub_epi32(kv, _mm256_set1_epi32(static_cast<int>(1 + origin))), step);
      for (int c = 0; c < Channels; ++c) {
        const __m256i e0 = _mm256_add_epi32(b, _mm256_set1_epi32(c));
        const __m256i e1 = _mm256_add_epi32(e0, step);
        const __m256i e2 = _mm256_add_epi32(e1, step);
        const __m256i e3 = _mm256_add_epi32(e2, step);
        y[c] = _mm256_mul_ps(
            hermite8(gather8(data, e0), gather8(data, e1), gather8(data, e2), gather8(data, e3), t),
            level);
      }
    }
    _mm256_storeu_ps(o0 + j, _mm256_add_ps(_mm256_loadu_ps(o0 + j), y[0]));
    _mm256_storeu_ps(o1 + j, _mm256_add_ps(_mm256_loadu_ps(o1 + j), y[Channels - 1]));
    p += 8.0 * ratio;
    if constexpr (Sweep) {
      p += 28.0 * grow;
      ratio += 8.0 * grow;
    }
  }
  done = j;
  return p;
}

// Two outputs from a mono or a stereo sample, as runSse2Two below: the
// channel counts fixed, each group's taps in registers and both output
// pointers set once for the run. The same arithmetic in the same order as the
// general loop: the result is the same to the bit.
template <typename T, int Channels>
MP_AVX2 double runAvx2Two(const T* data, double cursor, double ratio, float env,
                          float* const* out, int start, int frames, PerFrame pf, int64_t origin) {
  alignas(32) int32_t base[8];
  alignas(32) float frac[8];
  const __m256 envv = _mm256_set1_ps(env);
  const __m256i step = _mm256_set1_epi32(Channels);
  float* const o0 = out[0] + start;
  float* const o1 = out[1] + start;
  double p = cursor;
  int j = 0;
  // One step for the whole run, on the exact grid: no interpolation at all at
  // the recorded pitch, and no chain of positions otherwise.
  if (pf.ratios == nullptr && origin < (int64_t{1} << 24) &&
      (pf.grow == 0.0 ? exactRun(cursor, ratio, frames) : sweepExact(cursor, ratio, pf.grow, frames))) {
    const auto k = static_cast<int64_t>(cursor);
    if (pf.grow != 0.0) {
      p = runAvx2Exact<T, Channels, true>(data, cursor, ratio, pf.grow, env, pf.envs, out, start, frames, origin, j);
    } else if (ratio == 1.0 && cursor == static_cast<double>(k) &&
        runAvx2Unity<T, Channels>(data, k - origin, env, pf.envs, o0, o1, frames, j)) {
      p = cursor + static_cast<double>(j);
    } else {
      p = runAvx2Exact<T, Channels, false>(data, cursor, ratio, 0.0, env, pf.envs, out, start, frames, origin, j);
    }
    return runScalar(data, Channels, p, ratio, env, out, 2, start + j, frames - j, pf, j, origin);
  }
  for (; j + 8 <= frames; j += 8) {
    int64_t k0 = 0;
    bool slide = true;
    for (int l = 0; l < 8; ++l) {
      const auto k = static_cast<int64_t>(p);
      if (l == 0) k0 = k;
      slide = slide && k == k0 + l;
      frac[l] = static_cast<float>(p - static_cast<double>(k));
      base[l] = static_cast<int32_t>((k - 1 - origin) * Channels);
      p += pf.ratios != nullptr ? pf.ratios[j + l] : ratio;
      ratio += pf.grow;
    }
    const __m256 t = _mm256_load_ps(frac);
    const __m256 level = pf.envs != nullptr ? _mm256_loadu_ps(pf.envs + j) : envv;
    __m256 y[2];
    if (slide) {
      __m128 a0[2], a3[2], b0[2], b3[2];
      tapsSse(data, Channels, k0 - origin, a0);
      tapsSse(data, Channels, k0 + 3 - origin, a3);
      tapsSse(data, Channels, k0 + 4 - origin, b0);
      tapsSse(data, Channels, k0 + 7 - origin, b3);
      for (int c = 0; c < Channels; ++c) {
        __m128 lm1, l0, l1, l2, hm1, h0, h1, h2;
        slideTaps(a0[c], a3[c], lm1, l0, l1, l2);
        slideTaps(b0[c], b3[c], hm1, h0, h1, h2);
        y[c] = _mm256_mul_ps(hermite8(_mm256_set_m128(hm1, lm1), _mm256_set_m128(h0, l0),
                                      _mm256_set_m128(h1, l1), _mm256_set_m128(h2, l2), t),
                             level);
      }
    } else {
      const __m256i b = _mm256_load_si256(reinterpret_cast<const __m256i*>(base));
      for (int c = 0; c < Channels; ++c) {
        const __m256i e0 = _mm256_add_epi32(b, _mm256_set1_epi32(c));
        const __m256i e1 = _mm256_add_epi32(e0, step);
        const __m256i e2 = _mm256_add_epi32(e1, step);
        const __m256i e3 = _mm256_add_epi32(e2, step);
        y[c] = _mm256_mul_ps(
            hermite8(gather8(data, e0), gather8(data, e1), gather8(data, e2), gather8(data, e3), t),
            level);
      }
    }
    // A mono sample sounds the same in both outputs.
    _mm256_storeu_ps(o0 + j, _mm256_add_ps(_mm256_loadu_ps(o0 + j), y[0]));
    _mm256_storeu_ps(o1 + j, _mm256_add_ps(_mm256_loadu_ps(o1 + j), y[Channels - 1]));
  }
  return runScalar(data, Channels, p, ratio, env, out, 2, start + j, frames - j, pf, j, origin);
}

template <typename T>
MP_AVX2 double runAvx2(const T* data, int channels, double cursor, double ratio, float env,
                       float* const* out, int numChannels, int start, int frames, PerFrame pf,
                       int64_t origin) {
  if (numChannels == 2 && channels == 1)
    return runAvx2Two<T, 1>(data, cursor, ratio, env, out, start, frames, pf, origin);
  if (numChannels == 2 && channels == 2)
    return runAvx2Two<T, 2>(data, cursor, ratio, env, out, start, frames, pf, origin);
  // `origin` is the run's base frame; `base` the element each lane reads from.
  alignas(32) int32_t base[8];
  alignas(32) float frac[8];
  const __m256 envv = _mm256_set1_ps(env);
  const __m256i step = _mm256_set1_epi32(channels);
  double p = cursor;
  int j = 0;
  for (; j + 8 <= frames; j += 8) {
    // Positions advance one frame at a time, as in the per-frame reader, so
    // every frame reads the same taps at the same fraction.
    int64_t k0 = 0;
    bool slide = channels <= 2;
    for (int l = 0; l < 8; ++l) {
      const auto k = static_cast<int64_t>(p);
      if (l == 0) k0 = k;
      slide = slide && k == k0 + l;
      frac[l] = static_cast<float>(p - static_cast<double>(k));
      base[l] = static_cast<int32_t>((k - 1 - origin) * channels);
      p += pf.ratios != nullptr ? pf.ratios[j + l] : ratio;
      ratio += pf.grow;
    }
    const __m256 t = _mm256_load_ps(frac);
    const __m256 level = pf.envs != nullptr ? _mm256_loadu_ps(pf.envs + j) : envv;
    const int sources = channels == 1 ? 1 : numChannels;
    if (slide) {
      // Eight frames reading consecutive taps: two runs of four (slideTaps),
      // four contiguous loads where eight gathers were.
      __m128 a0[2], a3[2], b0[2], b3[2];
      tapsSse(data, channels, k0 - origin, a0);
      tapsSse(data, channels, k0 + 3 - origin, a3);
      tapsSse(data, channels, k0 + 4 - origin, b0);
      tapsSse(data, channels, k0 + 7 - origin, b3);
      for (int s = 0; s < sources; ++s) {
        const int c = s < channels ? s : channels - 1;
        __m128 lm1, l0, l1, l2, hm1, h0, h1, h2;
        slideTaps(a0[c], a3[c], lm1, l0, l1, l2);
        slideTaps(b0[c], b3[c], hm1, h0, h1, h2);
        const __m256 y = _mm256_mul_ps(hermite8(_mm256_set_m128(hm1, lm1), _mm256_set_m128(h0, l0),
                                                _mm256_set_m128(h1, l1), _mm256_set_m128(h2, l2), t),
                                       level);
        const int from = channels == 1 ? 0 : s;
        const int to = channels == 1 ? numChannels : s + 1;
        for (int ch = from; ch < to; ++ch) {
          float* o = out[ch] + start + j;
          _mm256_storeu_ps(o, _mm256_add_ps(_mm256_loadu_ps(o), y));
        }
      }
      continue;
    }
    const __m256i b = _mm256_load_si256(reinterpret_cast<const __m256i*>(base));
    for (int s = 0; s < sources; ++s) {
      const int srcCh = s < channels ? s : channels - 1;
      const __m256i e0 = _mm256_add_epi32(b, _mm256_set1_epi32(srcCh));
      const __m256i e1 = _mm256_add_epi32(e0, step);
      const __m256i e2 = _mm256_add_epi32(e1, step);
      const __m256i e3 = _mm256_add_epi32(e2, step);
      const __m256 y = _mm256_mul_ps(
          hermite8(gather8(data, e0), gather8(data, e1), gather8(data, e2), gather8(data, e3), t),
          level);
      // A mono sample sounds the same in every output channel.
      const int from = channels == 1 ? 0 : s;
      const int to = channels == 1 ? numChannels : s + 1;
      for (int ch = from; ch < to; ++ch) {
        float* o = out[ch] + start + j;
        _mm256_storeu_ps(o, _mm256_add_ps(_mm256_loadu_ps(o), y));
      }
    }
  }
  const double rest = runScalar(data, channels, p, ratio, env, out, numChannels, start + j,
                                frames - j, pf, j, origin);
  return rest;
}

// ---------------------------------------------------------------- SSE2
// Every x86-64 processor has it, so this is the vector path for those
// without AVX2: budget Celeron and Pentium Silver mini PCs, older Core
// chips, and the Intel build under Rosetta. Four frames at a time, built the
// way the NEON path builds them: a frame's taps are contiguous, so each is
// one load, then a transpose puts frames across and taps down.

inline __m128 hermite4(__m128 xm1, __m128 x0, __m128 x1, __m128 x2, __m128 t) {
  const __m128 half = _mm_set1_ps(0.5f);
  const __m128 c = _mm_mul_ps(_mm_sub_ps(x1, xm1), half);
  const __m128 v = _mm_sub_ps(x0, x1);
  const __m128 w = _mm_add_ps(c, v);
  const __m128 a = _mm_add_ps(_mm_add_ps(w, v), _mm_mul_ps(_mm_sub_ps(x2, x0), half));
  const __m128 b = _mm_add_ps(w, a);
  __m128 r = _mm_sub_ps(_mm_mul_ps(a, t), b);
  r = _mm_add_ps(_mm_mul_ps(r, t), c);
  return _mm_add_ps(_mm_mul_ps(r, t), x0);
}

// One frame's four taps for up to two channels.
inline void tapsSse(const float* data, int channels, int64_t k, __m128* ch) {
  if (channels == 1) {
    ch[0] = _mm_loadu_ps(data + (k - 1));
  } else {
    const __m128 lo = _mm_loadu_ps(data + (k - 1) * 2);      // L0 R0 L1 R1
    const __m128 hi = _mm_loadu_ps(data + (k - 1) * 2 + 4);  // L2 R2 L3 R3
    ch[0] = _mm_shuffle_ps(lo, hi, _MM_SHUFFLE(2, 0, 2, 0));
    ch[1] = _mm_shuffle_ps(lo, hi, _MM_SHUFFLE(3, 1, 3, 1));
  }
}
// 16-bit samples, the resident format most players use: a frame's four taps
// are 64 bits mono or 128 bits stereo, so one load takes them all, and each
// count is widened in place (paired with itself, then shifted down, which
// keeps its sign). Widening them one value at a time cost the SSE2 path as
// much as its arithmetic.
inline void tapsSse(const int16_t* data, int channels, int64_t k, __m128* ch) {
  if (channels == 1) {
    const __m128i v = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(data + (k - 1)));
    ch[0] = _mm_cvtepi32_ps(_mm_srai_epi32(_mm_unpacklo_epi16(v, v), 16));
  } else {
    const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + (k - 1) * 2));
    const __m128 lo = _mm_cvtepi32_ps(_mm_srai_epi32(_mm_unpacklo_epi16(v, v), 16));  // L0 R0 L1 R1
    const __m128 hi = _mm_cvtepi32_ps(_mm_srai_epi32(_mm_unpackhi_epi16(v, v), 16));  // L2 R2 L3 R3
    ch[0] = _mm_shuffle_ps(lo, hi, _MM_SHUFFLE(2, 0, 2, 0));
    ch[1] = _mm_shuffle_ps(lo, hi, _MM_SHUFFLE(3, 1, 3, 1));
  }
}
// Four 24-bit counts from twelve bytes, sign-extended, from one 16-byte load.
// Each lane is moved to the bytes its count starts at, the top byte shifted
// out and the sign brought back. The load reads four bytes past the twelve;
// kRunMargin leaves at least two frames there.
inline __m128i widen24(const Pcm24* p) {
  const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
  const __m128i a = _mm_unpacklo_epi32(v, _mm_srli_si128(v, 3));                     // 0 3 4 7
  const __m128i b = _mm_unpacklo_epi32(_mm_srli_si128(v, 6), _mm_srli_si128(v, 9));  // 6 9 ...
  const __m128i w = _mm_unpacklo_epi64(a, b);                                         // 0 3 6 9
  return _mm_srai_epi32(_mm_slli_epi32(w, 8), 8);
}
// 24-bit samples, widened four at a time: a frame's taps are twelve bytes
// mono, twenty-four stereo.
inline void tapsSse(const Pcm24* data, int channels, int64_t k, __m128* ch) {
  if (channels == 1) {
    ch[0] = _mm_cvtepi32_ps(widen24(data + (k - 1)));
  } else {
    const __m128 lo = _mm_cvtepi32_ps(widen24(data + (k - 1) * 2));      // L0 R0 L1 R1
    const __m128 hi = _mm_cvtepi32_ps(widen24(data + (k - 1) * 2 + 4));  // L2 R2 L3 R3
    ch[0] = _mm_shuffle_ps(lo, hi, _MM_SHUFFLE(2, 0, 2, 0));
    ch[1] = _mm_shuffle_ps(lo, hi, _MM_SHUFFLE(3, 1, 3, 1));
  }
}
template <typename T>
inline void tapsSse(const T* data, int channels, int64_t k, __m128* ch) {
  // The integer formats are widened one value at a time; the arithmetic
  // still runs four frames wide.
  for (int c = 0; c < channels; ++c) {
    alignas(16) float f[4];
    for (int m = 0; m < 4; ++m) f[m] = static_cast<float>(data[(k - 1 + m) * channels + c]);
    ch[c] = _mm_load_ps(f);
  }
}
// Packed twenty-bit samples have no vector load either: each tap is decoded
// on its own, and the arithmetic still runs four frames wide.
inline void tapsSse(const Pcm20* data, int channels, int64_t k, __m128* ch) {
  for (int c = 0; c < channels; ++c) {
    alignas(16) float f[4];
    for (int m = 0; m < 4; ++m)
      f[m] = static_cast<float>(
          pcm20At(data, static_cast<size_t>((k - 1 + m) * channels + c)));
    ch[c] = _mm_load_ps(f);
  }
}

// Two outputs, as nearly every player has, from a mono or a stereo sample:
// the run below with the channel counts fixed, so each group's taps stay in
// registers and both output pointers are set once for the run, where the
// general loop reloads them for every group. The same arithmetic in the same
// order: the result is the same to the bit.
// SSSE3, on every x86-64 processor since 2006 but not part of the baseline:
// asked for once.
bool ssse3Present() {
#if defined(_MSC_VER) && !defined(__clang__)
  int r[4];
  __cpuid(r, 1);
  return (r[2] & (1 << 9)) != 0;
#else
  __builtin_cpu_init();
  return __builtin_cpu_supports("ssse3");
#endif
}
bool ssse3Unity() {
  static const bool on = ssse3Present();
  return on;
}
// 24-bit frames at the recorded pitch, four at a time: each count's three
// bytes moved to the top of its lane by one byte shuffle and shifted down with
// the sign, where SSE2 takes five shifts and unpacks. The same counts, the same
// floats and the same sums as the SSE2 loop, read from the same bytes.
// Returns the frames done, a multiple of four.
MP_SSSE3 int unity24Ssse3(const Pcm24* p, int channels, float env, const float* envs, float* o0,
                          float* o1, int frames) {
  const __m128i pick = _mm_setr_epi8(-1, 0, 1, 2, -1, 3, 4, 5, -1, 6, 7, 8, -1, 9, 10, 11);
  const __m128 envv = _mm_set1_ps(env);
  int j = 0;
  if (channels == 2) {
    for (; j + 4 <= frames; j += 4) {
      const Pcm24* q = p + j * 2;
      const __m128 lo = _mm_cvtepi32_ps(_mm_srai_epi32(
          _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(q)), pick), 8));
      const __m128 hi = _mm_cvtepi32_ps(_mm_srai_epi32(
          _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(q + 4)), pick), 8));
      const __m128 l = _mm_shuffle_ps(lo, hi, _MM_SHUFFLE(2, 0, 2, 0));
      const __m128 r = _mm_shuffle_ps(lo, hi, _MM_SHUFFLE(3, 1, 3, 1));
      const __m128 level = envs != nullptr ? _mm_loadu_ps(envs + j) : envv;
      _mm_storeu_ps(o0 + j, _mm_add_ps(_mm_loadu_ps(o0 + j), _mm_mul_ps(l, level)));
      _mm_storeu_ps(o1 + j, _mm_add_ps(_mm_loadu_ps(o1 + j), _mm_mul_ps(r, level)));
    }
  } else {
    for (; j + 4 <= frames; j += 4) {
      const __m128 x = _mm_cvtepi32_ps(_mm_srai_epi32(
          _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + j)), pick), 8));
      const __m128 level = envs != nullptr ? _mm_loadu_ps(envs + j) : envv;
      const __m128 y = _mm_mul_ps(x, level);
      _mm_storeu_ps(o0 + j, _mm_add_ps(_mm_loadu_ps(o0 + j), y));
      _mm_storeu_ps(o1 + j, _mm_add_ps(_mm_loadu_ps(o1 + j), y));
    }
  }
  return j;
}

// Four positions to the whole frame of each and its fraction.
inline __m128 splitPositions(__m128d p01, __m128d p23, int64_t* ks) {
  const __m128i k01 = _mm_cvttpd_epi32(p01), k23 = _mm_cvttpd_epi32(p23);
  ks[0] = _mm_cvtsi128_si32(k01);
  ks[1] = _mm_cvtsi128_si32(_mm_shuffle_epi32(k01, 1));
  ks[2] = _mm_cvtsi128_si32(k23);
  ks[3] = _mm_cvtsi128_si32(_mm_shuffle_epi32(k23, 1));
  return _mm_movelh_ps(_mm_cvtpd_ps(_mm_sub_pd(p01, _mm_cvtepi32_pd(k01))),
                       _mm_cvtpd_ps(_mm_sub_pd(p23, _mm_cvtepi32_pd(k23))));
}

template <typename T, int Channels>
double runSse2Two(const T* data, double cursor, double ratio, float env, float* const* out,
                  int start, int frames, PerFrame pf, int64_t base) {
  const __m128 envv = _mm_set1_ps(env);
  float* const o0 = out[0] + start;
  float* const o1 = out[1] + start;
  double p = cursor;
  int j = 0;
  // One step for the run on the exact grid (SimdRun.h): frame l of a group
  // is at p + l * ratio, the number the chain of additions reaches.
  const bool sweep = pf.grow != 0.0;
  const bool exact = pf.ratios == nullptr &&
                     (sweep ? sweepExact(cursor, ratio, pf.grow, frames) : gridExact(cursor, ratio, frames));
  // At the recorded pitch from a whole frame the fraction is zero and the
  // interpolation of four taps is the second of them: four frames read and
  // added at their level, the same values to the bit.
  if (exact && !sweep && ratio == 1.0 && cursor == static_cast<double>(static_cast<int64_t>(cursor))) {
    const int64_t k = static_cast<int64_t>(cursor) - base;
    if constexpr (std::is_same_v<T, Pcm24>) {
      if (ssse3Unity()) j = unity24Ssse3(data + k * Channels, Channels, env, pf.envs, o0, o1, frames);
    }
    for (; j + 4 <= frames; j += 4) {
      __m128 row[2];
      tapsSse(data, Channels, k + j + 1, row);  // frames k+j .. k+j+3
      const __m128 level = pf.envs != nullptr ? _mm_loadu_ps(pf.envs + j) : envv;
      _mm_storeu_ps(o0 + j, _mm_add_ps(_mm_loadu_ps(o0 + j), _mm_mul_ps(row[0], level)));
      _mm_storeu_ps(o1 + j, _mm_add_ps(_mm_loadu_ps(o1 + j), _mm_mul_ps(row[Channels - 1], level)));
    }
    p = cursor + static_cast<double>(j);
    return runScalar(data, Channels, p, ratio, env, out, 2, start + j, frames - j, pf, j, base);
  }
  // Positions in 32 bits, which SSE2 converts two at a time: samples of up to
  // twelve hours at 48 kHz.
  const bool wide = exact && cursor < 2000000000.0;
  const __m128d step01 = _mm_setr_pd(0.0, ratio), step2 = _mm_set1_pd(2.0 * ratio);
  for (; j + 4 <= frames; j += 4) {
    __m128 rows[4][2];
    int64_t ks[4];
    // On the exact grid the fractions stay in one register: four written one by
    // one and read back as a vector wait for the writes to land. A tremulant's
    // steps come one after another, and there the plain way is the faster.
    __m128 t;
    if (wide && sweep) {
      const double g = pf.grow;
      const __m128d pv = _mm_set1_pd(p);
      const __m128d p01 = _mm_add_pd(pv, _mm_setr_pd(0.0, ratio));
      const __m128d p23 = _mm_add_pd(pv, _mm_setr_pd(2.0 * ratio + g, 3.0 * ratio + 3.0 * g));
      t = splitPositions(p01, p23, ks);
      p += 4.0 * ratio + 6.0 * g;
      ratio += 4.0 * g;
    } else if (wide) {
      const __m128d p01 = _mm_add_pd(_mm_set1_pd(p), step01), p23 = _mm_add_pd(p01, step2);
      t = splitPositions(p01, p23, ks);
      p += 4.0 * ratio;
    } else {
      alignas(16) float frac[4];
      for (int l = 0; l < 4; ++l) {
        ks[l] = static_cast<int64_t>(p);
        frac[l] = static_cast<float>(p - static_cast<double>(ks[l]));
        p += pf.ratios != nullptr ? pf.ratios[j + l] : ratio;
        ratio += pf.grow;
      }
      t = _mm_load_ps(frac);
    }
    const bool slide = ks[1] == ks[0] + 1 && ks[2] == ks[0] + 2 && ks[3] == ks[0] + 3;
    if (slide) {
      tapsSse(data, Channels, ks[0] - base, rows[0]);
      tapsSse(data, Channels, ks[3] - base, rows[3]);
    } else {
      for (int l = 0; l < 4; ++l) tapsSse(data, Channels, ks[l] - base, rows[l]);
    }
    const __m128 level = pf.envs != nullptr ? _mm_loadu_ps(pf.envs + j) : envv;
    __m128 y[2];
    for (int c = 0; c < Channels; ++c) {
      __m128 xm1, x0, x1, x2;
      if (slide) {
        slideTaps(rows[0][c], rows[3][c], xm1, x0, x1, x2);
      } else {
        xm1 = rows[0][c];
        x0 = rows[1][c];
        x1 = rows[2][c];
        x2 = rows[3][c];
        _MM_TRANSPOSE4_PS(xm1, x0, x1, x2);
      }
      y[c] = _mm_mul_ps(hermite4(xm1, x0, x1, x2, t), level);
    }
    // A mono sample sounds the same in both outputs.
    _mm_storeu_ps(o0 + j, _mm_add_ps(_mm_loadu_ps(o0 + j), y[0]));
    _mm_storeu_ps(o1 + j, _mm_add_ps(_mm_loadu_ps(o1 + j), y[Channels - 1]));
  }
  return runScalar(data, Channels, p, ratio, env, out, 2, start + j, frames - j, pf, j, base);
}

template <typename T>
double runSse2(const T* data, int channels, double cursor, double ratio, float env,
               float* const* out, int numChannels, int start, int frames, PerFrame pf,
               int64_t base) {
  if (numChannels == 2 && channels == 1)
    return runSse2Two<T, 1>(data, cursor, ratio, env, out, start, frames, pf, base);
  if (numChannels == 2 && channels == 2)
    return runSse2Two<T, 2>(data, cursor, ratio, env, out, start, frames, pf, base);
  const __m128 envv = _mm_set1_ps(env);
  double p = cursor;
  int j = 0;
  for (; j + 4 <= frames; j += 4) {
    __m128 rows[4][2];
    alignas(16) float frac[4];
    int64_t ks[4];
    for (int l = 0; l < 4; ++l) {
      ks[l] = static_cast<int64_t>(p);
      frac[l] = static_cast<float>(p - static_cast<double>(ks[l]));
      p += pf.ratios != nullptr ? pf.ratios[j + l] : ratio;
      ratio += pf.grow;
    }
    // Consecutive positions: the first frame's taps and the last's hold all
    // the group reads (slideTaps).
    const bool slide = ks[1] == ks[0] + 1 && ks[2] == ks[0] + 2 && ks[3] == ks[0] + 3;
    if (slide) {
      tapsSse(data, channels, ks[0] - base, rows[0]);
      tapsSse(data, channels, ks[3] - base, rows[3]);
    } else {
      for (int l = 0; l < 4; ++l) tapsSse(data, channels, ks[l] - base, rows[l]);
    }
    const __m128 t = _mm_load_ps(frac);
    const __m128 level = pf.envs != nullptr ? _mm_loadu_ps(pf.envs + j) : envv;
    const int sources = channels == 1 ? 1 : numChannels;
    for (int s = 0; s < sources; ++s) {
      const int c = s < channels ? s : channels - 1;
      // Frames across, taps down.
      __m128 xm1, x0, x1, x2;
      if (slide) {
        slideTaps(rows[0][c], rows[3][c], xm1, x0, x1, x2);
      } else {
        xm1 = rows[0][c];
        x0 = rows[1][c];
        x1 = rows[2][c];
        x2 = rows[3][c];
        _MM_TRANSPOSE4_PS(xm1, x0, x1, x2);
      }
      const __m128 y = _mm_mul_ps(hermite4(xm1, x0, x1, x2, t), level);
      const int from = channels == 1 ? 0 : s;
      const int to = channels == 1 ? numChannels : s + 1;
      for (int ch = from; ch < to; ++ch) {
        float* o = out[ch] + start + j;
        _mm_storeu_ps(o, _mm_add_ps(_mm_loadu_ps(o), y));
      }
    }
  }
  return runScalar(data, channels, p, ratio, env, out, numChannels, start + j, frames - j, pf,
                   j, base);
}

bool avx2Present() {
#if defined(_MSC_VER) && !defined(__clang__)
  int r[4];
  __cpuid(r, 0);
  if (r[0] < 7) return false;
  __cpuid(r, 1);
  const bool osxsave = (r[2] & (1 << 27)) != 0;
  const bool avx = (r[2] & (1 << 28)) != 0;
  if (!osxsave || !avx) return false;
  if ((_xgetbv(0) & 6) != 6) return false;  // the OS saves the AVX registers
  __cpuidex(r, 7, 0);
  return (r[1] & (1 << 5)) != 0;
#else
  __builtin_cpu_init();
  return __builtin_cpu_supports("avx2");
#endif
}
#endif  // MP_SIMD_X86

#if defined(MP_SIMD_NEON)
// ---------------------------------------------------------------- NEON

inline float32x4_t hermite4(float32x4_t xm1, float32x4_t x0, float32x4_t x1, float32x4_t x2,
                            float32x4_t t) {
  const float32x4_t half = vdupq_n_f32(0.5f);
  const float32x4_t c = vmulq_f32(vsubq_f32(x1, xm1), half);
  const float32x4_t v = vsubq_f32(x0, x1);
  const float32x4_t w = vaddq_f32(c, v);
  const float32x4_t a = vaddq_f32(vaddq_f32(w, v), vmulq_f32(vsubq_f32(x2, x0), half));
  const float32x4_t b = vaddq_f32(w, a);
  float32x4_t r = vsubq_f32(vmulq_f32(a, t), b);
  r = vaddq_f32(vmulq_f32(r, t), c);
  return vaddq_f32(vmulq_f32(r, t), x0);
}

// One frame's four taps for up to two channels. NEON has no gather, but a
// frame's taps are contiguous (or interleaved with the other channel), so
// each is a single load.
inline void taps(const float* data, int channels, int64_t k, float32x4_t* ch) {
  if (channels == 1) {
    ch[0] = vld1q_f32(data + (k - 1));
  } else {
    const float32x4x2_t v = vld2q_f32(data + (k - 1) * 2);
    ch[0] = v.val[0];
    ch[1] = v.val[1];
  }
}
inline void taps(const int16_t* data, int channels, int64_t k, float32x4_t* ch) {
  if (channels == 1) {
    ch[0] = vcvtq_f32_s32(vmovl_s16(vld1_s16(data + (k - 1))));
  } else {
    const int16x4x2_t v = vld2_s16(data + (k - 1) * 2);
    ch[0] = vcvtq_f32_s32(vmovl_s16(v.val[0]));
    ch[1] = vcvtq_f32_s32(vmovl_s16(v.val[1]));
  }
}
// Four 24-bit counts from twelve bytes, sign-extended, from one 16-byte load:
// each count goes to the top three bytes of its lane and is shifted down. The
// load reads four bytes past the twelve; kRunMargin leaves at least two
// frames there.
inline int32x4_t widen24(const Pcm24* p) {
  static const uint8_t kPick[16] = {255, 0, 1, 2, 255, 3, 4, 5, 255, 6, 7, 8, 255, 9, 10, 11};
  const uint8x16_t v = vld1q_u8(reinterpret_cast<const uint8_t*>(p));
#if defined(__aarch64__)
  const uint8x16_t w = vqtbl1q_u8(v, vld1q_u8(kPick));
#else
  const uint8x8x2_t t = {{vget_low_u8(v), vget_high_u8(v)}};
  const uint8x16_t w = vcombine_u8(vtbl2_u8(t, vld1_u8(kPick)), vtbl2_u8(t, vld1_u8(kPick + 8)));
#endif
  return vshrq_n_s32(vreinterpretq_s32_u8(w), 8);
}
inline void taps(const Pcm24* data, int channels, int64_t k, float32x4_t* ch) {
  if (channels == 1) {
    ch[0] = vcvtq_f32_s32(widen24(data + (k - 1)));
  } else {
    const int32x4x2_t v = vuzpq_s32(widen24(data + (k - 1) * 2), widen24(data + (k - 1) * 2 + 4));
    ch[0] = vcvtq_f32_s32(v.val[0]);
    ch[1] = vcvtq_f32_s32(v.val[1]);
  }
}
// Packed twenty-bit samples: each tap is decoded on its own.
inline void taps(const Pcm20* data, int channels, int64_t k, float32x4_t* ch) {
  for (int c = 0; c < channels; ++c) {
    float f[4];
    for (int m = 0; m < 4; ++m)
      f[m] = static_cast<float>(
          pcm20At(data, static_cast<size_t>((k - 1 + m) * channels + c)));
    ch[c] = vld1q_f32(f);
  }
}

// Where four frames are read: the whole frame of each and its fraction. In
// registers on 64-bit ARM: four fractions written one by one and read back as
// one vector wait for the writes to land.
#if defined(__aarch64__)
inline float32x4_t splitPositions(float64x2_t p01, float64x2_t p23, int64_t* ks) {
  const int64x2_t k01 = vcvtq_s64_f64(p01), k23 = vcvtq_s64_f64(p23);
  ks[0] = vgetq_lane_s64(k01, 0);
  ks[1] = vgetq_lane_s64(k01, 1);
  ks[2] = vgetq_lane_s64(k23, 0);
  ks[3] = vgetq_lane_s64(k23, 1);
  return vcvt_high_f32_f64(vcvt_f32_f64(vsubq_f64(p01, vcvtq_f64_s64(k01))), vsubq_f64(p23, vcvtq_f64_s64(k23)));
}
#endif

// Two outputs, as nearly every player has, from a mono or a stereo sample:
// the run below with the channel counts fixed, so each group's taps stay in
// registers. The same arithmetic in the same order: the same to the bit.
template <typename T, int Channels>
double runNeonTwo(const T* data, double cursor, double ratio, float env, float* const* out, int start,
                  int frames, PerFrame pf, int64_t base) {
  const float32x4_t envv = vdupq_n_f32(env);
  float* const o0 = out[0] + start;
  float* const o1 = out[1] + start;
  double p = cursor;
  int j = 0;
  const bool sweep = pf.grow != 0.0;
  const bool exact = pf.ratios == nullptr && !sweep && gridExact(cursor, ratio, frames);
#if defined(__aarch64__)
  const bool swept = pf.ratios == nullptr && sweep && sweepExact(cursor, ratio, pf.grow, frames);
#endif
  if (exact && ratio == 1.0 && cursor == static_cast<double>(static_cast<int64_t>(cursor))) {
    const int64_t k = static_cast<int64_t>(cursor) - base;
    for (; j + 4 <= frames; j += 4) {
      float32x4_t row[2];
      taps(data, Channels, k + j + 1, row);  // frames k+j .. k+j+3
      const float32x4_t level = pf.envs != nullptr ? vld1q_f32(pf.envs + j) : envv;
      vst1q_f32(o0 + j, vaddq_f32(vld1q_f32(o0 + j), vmulq_f32(row[0], level)));
      vst1q_f32(o1 + j, vaddq_f32(vld1q_f32(o1 + j), vmulq_f32(row[Channels - 1], level)));
    }
    p = cursor + static_cast<double>(j);
    return runScalar(data, Channels, p, ratio, env, out, 2, start + j, frames - j, pf, j, base);
  }
#if defined(__aarch64__)
  const float64x2_t step01 = vsetq_lane_f64(ratio, vdupq_n_f64(0.0), 1), step2 = vdupq_n_f64(2.0 * ratio);
  const double even[4] = {ratio, ratio, ratio, ratio};
#endif
  for (; j + 4 <= frames; j += 4) {
    int64_t ks[4];
#if defined(__aarch64__)
    float64x2_t p01, p23;
    if (exact) {
      // Every sum here is exact, so the four are the numbers the chain reaches.
      p01 = vaddq_f64(vdupq_n_f64(p), step01);
      p23 = vaddq_f64(p01, step2);
      p += 4.0 * ratio;
    } else if (swept) {
      const double g = pf.grow;
      const float64x2_t pv = vdupq_n_f64(p);
      p01 = vaddq_f64(pv, vsetq_lane_f64(ratio, vdupq_n_f64(0.0), 1));
      p23 = vaddq_f64(pv, vsetq_lane_f64(3.0 * ratio + 3.0 * g, vdupq_n_f64(2.0 * ratio + g), 1));
      p += 4.0 * ratio + 6.0 * g;
      ratio += 4.0 * g;
    } else {
      const double grown[4] = {ratio, ratio + pf.grow, ratio + 2.0 * pf.grow, ratio + 3.0 * pf.grow};
      ratio += 4.0 * pf.grow;
      const double* const r = pf.ratios != nullptr ? pf.ratios + j : sweep ? grown : even;
      const double p1 = p + r[0], p2 = p1 + r[1], p3 = p2 + r[2];
      p01 = vsetq_lane_f64(p1, vdupq_n_f64(p), 1);
      p23 = vsetq_lane_f64(p3, vdupq_n_f64(p2), 1);
      p = p3 + r[3];
    }
    const float32x4_t t = splitPositions(p01, p23, ks);
#else
    float frac[4];
    for (int l = 0; l < 4; ++l) {
      const double q = exact ? p + static_cast<double>(l) * ratio : p;
      ks[l] = static_cast<int64_t>(q);
      frac[l] = static_cast<float>(q - static_cast<double>(ks[l]));
      if (!exact) p += pf.ratios != nullptr ? pf.ratios[j + l] : ratio;
      ratio += pf.grow;
    }
    if (exact) p += 4.0 * ratio;
    const float32x4_t t = vld1q_f32(frac);
#endif
    const float32x4_t level = pf.envs != nullptr ? vld1q_f32(pf.envs + j) : envv;
    // Consecutive positions: the first frame's taps and the last's hold all
    // seven the group reads.
    const bool slide = ks[1] == ks[0] + 1 && ks[2] == ks[0] + 2 && ks[3] == ks[0] + 3;
    float32x4_t rows[4][2];
    taps(data, Channels, ks[0] - base, rows[0]);
    taps(data, Channels, ks[3] - base, rows[3]);
    if (!slide) {
      taps(data, Channels, ks[1] - base, rows[1]);
      taps(data, Channels, ks[2] - base, rows[2]);
    }
    float32x4_t y[2];
    for (int c = 0; c < Channels; ++c) {
      float32x4_t xm1, x0, x1, x2;
      if (slide) {
        const float32x4_t next = vextq_f32(rows[3][c], rows[3][c], 1);
        xm1 = rows[0][c];
        x0 = vextq_f32(rows[0][c], next, 1);
        x1 = vextq_f32(rows[0][c], next, 2);
        x2 = rows[3][c];
      } else {
        const float32x4x2_t t01 = vtrnq_f32(rows[0][c], rows[1][c]);
        const float32x4x2_t t23 = vtrnq_f32(rows[2][c], rows[3][c]);
        xm1 = vcombine_f32(vget_low_f32(t01.val[0]), vget_low_f32(t23.val[0]));
        x0 = vcombine_f32(vget_low_f32(t01.val[1]), vget_low_f32(t23.val[1]));
        x1 = vcombine_f32(vget_high_f32(t01.val[0]), vget_high_f32(t23.val[0]));
        x2 = vcombine_f32(vget_high_f32(t01.val[1]), vget_high_f32(t23.val[1]));
      }
      y[c] = vmulq_f32(hermite4(xm1, x0, x1, x2, t), level);
    }
    // A mono sample sounds the same in both outputs.
    vst1q_f32(o0 + j, vaddq_f32(vld1q_f32(o0 + j), y[0]));
    vst1q_f32(o1 + j, vaddq_f32(vld1q_f32(o1 + j), y[Channels - 1]));
  }
  return runScalar(data, Channels, p, ratio, env, out, 2, start + j, frames - j, pf, j, base);
}

template <typename T>
double runNeon(const T* data, int channels, double cursor, double ratio, float env,
               float* const* out, int numChannels, int start, int frames, PerFrame pf,
               int64_t base) {
  if (numChannels == 2 && channels == 1)
    return runNeonTwo<T, 1>(data, cursor, ratio, env, out, start, frames, pf, base);
  if (numChannels == 2 && channels == 2)
    return runNeonTwo<T, 2>(data, cursor, ratio, env, out, start, frames, pf, base);
  const float32x4_t envv = vdupq_n_f32(env);
  double p = cursor;
  int j = 0;
  // One step for the run on the exact grid (SimdRun.h): frame l of a group
  // is at p + l * ratio, the number the chain of additions reaches.
  const bool exact = pf.ratios == nullptr && pf.grow == 0.0 && gridExact(cursor, ratio, frames);
  // At the recorded pitch from a whole frame the fraction is zero and the
  // interpolation of four taps is the second of them: four frames read and
  // added at their level, the same values to the bit.
  if (exact && ratio == 1.0 && cursor == static_cast<double>(static_cast<int64_t>(cursor))) {
    const int64_t k = static_cast<int64_t>(cursor) - base;
    const int sources = channels == 1 ? 1 : numChannels;
    for (; j + 4 <= frames; j += 4) {
      float32x4_t row[2];
      taps(data, channels, k + j + 1, row);  // frames k+j .. k+j+3
      const float32x4_t level = pf.envs != nullptr ? vld1q_f32(pf.envs + j) : envv;
      for (int s = 0; s < sources; ++s) {
        const int c = s < channels ? s : channels - 1;
        const float32x4_t y = vmulq_f32(row[c], level);
        const int from = channels == 1 ? 0 : s;
        const int to = channels == 1 ? numChannels : s + 1;
        for (int ch = from; ch < to; ++ch) {
          float* o = out[ch] + start + j;
          vst1q_f32(o, vaddq_f32(vld1q_f32(o), y));
        }
      }
    }
    p = cursor + static_cast<double>(j);
    return runScalar(data, channels, p, ratio, env, out, numChannels, start + j, frames - j, pf,
                     j, base);
  }
  for (; j + 4 <= frames; j += 4) {
    float32x4_t rows[4][2];
    float frac[4];
    int64_t ks[4];
    if (exact) {
      for (int l = 0; l < 4; ++l) {
        const double q = p + static_cast<double>(l) * ratio;
        ks[l] = static_cast<int64_t>(q);
        frac[l] = static_cast<float>(q - static_cast<double>(ks[l]));
      }
      p += 4.0 * ratio;
    } else {
      for (int l = 0; l < 4; ++l) {
        ks[l] = static_cast<int64_t>(p);
        frac[l] = static_cast<float>(p - static_cast<double>(ks[l]));
        p += pf.ratios != nullptr ? pf.ratios[j + l] : ratio;
        ratio += pf.grow;
      }
    }
    for (int l = 0; l < 4; ++l) taps(data, channels, ks[l] - base, rows[l]);
    // Four consecutive frames: the taps read for each are already the four
    // rows the interpolation takes, with nothing to turn round.
    const bool slide = ks[1] == ks[0] + 1 && ks[2] == ks[0] + 2 && ks[3] == ks[0] + 3;
    const float32x4_t t = vld1q_f32(frac);
    const float32x4_t level = pf.envs != nullptr ? vld1q_f32(pf.envs + j) : envv;
    const int sources = channels == 1 ? 1 : numChannels;
    for (int s = 0; s < sources; ++s) {
      const int c = s < channels ? s : channels - 1;
      // Frames across, taps down.
      const float32x4x2_t t01 = vtrnq_f32(rows[0][c], rows[1][c]);
      const float32x4x2_t t23 = vtrnq_f32(rows[2][c], rows[3][c]);
      const float32x4_t xm1 = slide ? rows[0][c] : vcombine_f32(vget_low_f32(t01.val[0]), vget_low_f32(t23.val[0]));
      const float32x4_t x0 = slide ? rows[1][c] : vcombine_f32(vget_low_f32(t01.val[1]), vget_low_f32(t23.val[1]));
      const float32x4_t x1 = slide ? rows[2][c] : vcombine_f32(vget_high_f32(t01.val[0]), vget_high_f32(t23.val[0]));
      const float32x4_t x2 = slide ? rows[3][c] : vcombine_f32(vget_high_f32(t01.val[1]), vget_high_f32(t23.val[1]));
      const float32x4_t y = vmulq_f32(hermite4(xm1, x0, x1, x2, t), level);
      const int from = channels == 1 ? 0 : s;
      const int to = channels == 1 ? numChannels : s + 1;
      for (int ch = from; ch < to; ++ch) {
        float* o = out[ch] + start + j;
        vst1q_f32(o, vaddq_f32(vld1q_f32(o), y));
      }
    }
  }
  return runScalar(data, channels, p, ratio, env, out, numChannels, start + j, frames - j, pf,
                   j, base);
}
#endif  // MP_SIMD_NEON

// ------------------------------------------------------------ eight taps
// A run goes in passes: where every frame reads, then the frames between the
// first tap and the last as floats, one channel after the other, then the
// taps. A group of frames that reads consecutive ones, nearly every group,
// takes each tap with one load; so does a group that skips or repeats one,
// with a second load a frame on. The arithmetic of a frame is the same in the
// same order on every processor and in every place of a group.
constexpr int kPassFrames = 128;  // the frames of a pass
constexpr int kPassHeld = 384;    // the frames of the sample a pass can reach
constexpr int kPassLanes = 8;     // what the arrays are filled up to
constexpr int kPassBefore = 1;    // a frame of silence before the first tap, for the second load
constexpr double kPassTop = 16.0;  // the longest step a pass has room for

struct EightPass {
  alignas(32) int32_t at[kPassFrames + kPassLanes];  // each frame's, from the first one's
  alignas(32) float t[kPassFrames + kPassLanes];
  alignas(32) float x[2][kPassHeld];  // from three frames before the first one's
};

template <typename T>
inline float valueAt(const T* data, int64_t i) {
  return static_cast<float>(data[i]);
}
inline float valueAt(const Pcm20* data, int64_t i) {
  return static_cast<float>(pcm20At(data, static_cast<size_t>(i)));
}

// Frames `from` to `to` of a pass, a frame at a time.
inline void eightScalar(const EightPass& s, int channels, int from, int to, float env, const float* envs,
                       float* const* out, int numChannels, int start) {
  for (int j = from; j < to; ++j) {
    const float level = envs != nullptr ? envs[j] : env;
    for (int ch = 0; ch < numChannels; ++ch) {
      const int c = ch < channels ? ch : channels - 1;
      out[ch][start + j] += eightTaps(s.x[c] + kPassBefore + s.at[j], s.t[j]) * level;
    }
  }
}

// `count` frames of the sample from frame `first` on as floats, the left and
// the right. By their number: a 20-bit value can start inside a byte.
template <typename T>
inline void eightHeldScalar(const T* data, int channels, int64_t first, int from, int count, float* l, float* r) {
  for (int i = from; i < count; ++i) l[i] = valueAt(data, (first + i) * channels);
  if (channels == 2)
    for (int i = from; i < count; ++i) r[i] = valueAt(data, (first + i) * 2 + 1);
}

#if defined(MP_SIMD_X86)
template <typename T>
MP_AVX2 void eightHeldAvx2(const T* data, int channels, int64_t first, int count, float* l, float* r) {
  int i = 0;
  if constexpr (kHasFrames8<T>) {
    const T* const from = data + first * channels;
    // A load of eight 24-bit frames reads four bytes past them.
    constexpr int kPast = std::is_same_v<T, Pcm24> ? 2 : 0;
    __m256 a, b;
    if (channels == 2) {
      for (; i + 8 + kPast <= count; i += 8) {
        frames8(from + static_cast<int64_t>(i) * 2, 2, a, b);
        _mm256_storeu_ps(l + i, a);
        _mm256_storeu_ps(r + i, b);
      }
    } else {
      for (; i + 8 + kPast <= count; i += 8) {
        frames8(from + i, 1, a, b);
        _mm256_storeu_ps(l + i, a);
      }
    }
  }
  eightHeldScalar(data, channels, first, i, count, l, r);
}

// Where the frames of a pass read, for positions on the grid: `n` rounded up
// to whole groups. `whole` is the frame the pass counts from.
MP_AVX2 void eightPlacesAvx2(EightPass& s, double cursor, double ratio, double grow, double whole, int n) {
  const __m256d toLo = _mm256_setr_pd(0.0, 1.0, 2.0, 3.0), toHi = _mm256_setr_pd(4.0, 5.0, 6.0, 7.0);
  const __m256d grownLo = _mm256_mul_pd(_mm256_setr_pd(0.0, 0.0, 1.0, 3.0), _mm256_set1_pd(grow));
  const __m256d grownHi = _mm256_mul_pd(_mm256_setr_pd(6.0, 10.0, 15.0, 21.0), _mm256_set1_pd(grow));
  double p = cursor - whole;
  for (int j = 0; j < n; j += 8) {
    const __m256d pv = _mm256_set1_pd(p), now = _mm256_set1_pd(ratio);
    const __m256d plo = _mm256_add_pd(pv, _mm256_add_pd(_mm256_mul_pd(toLo, now), grownLo));
    const __m256d phi = _mm256_add_pd(pv, _mm256_add_pd(_mm256_mul_pd(toHi, now), grownHi));
    const __m128i klo = _mm256_cvttpd_epi32(plo), khi = _mm256_cvttpd_epi32(phi);
    _mm256_store_si256(reinterpret_cast<__m256i*>(s.at + j), _mm256_set_m128i(khi, klo));
    _mm256_store_ps(s.t + j, _mm256_set_m128(_mm256_cvtpd_ps(_mm256_sub_pd(phi, _mm256_cvtepi32_pd(khi))),
                                             _mm256_cvtpd_ps(_mm256_sub_pd(plo, _mm256_cvtepi32_pd(klo)))));
    p += 8.0 * ratio + 28.0 * grow;
    ratio += 8.0 * grow;
  }
}

MP_AVX2 inline __m256 tapSum8(__m256 x0, __m256 x1, __m256 x2, __m256 x3, __m256 x4, __m256 x5, __m256 x6,
                               __m256 x7, const __m256* w) {
  const __m256 a = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(x0, w[0]), _mm256_mul_ps(x1, w[1])),
                                 _mm256_add_ps(_mm256_mul_ps(x2, w[2]), _mm256_mul_ps(x3, w[3])));
  const __m256 b = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(x4, w[4]), _mm256_mul_ps(x5, w[5])),
                                 _mm256_add_ps(_mm256_mul_ps(x6, w[6]), _mm256_mul_ps(x7, w[7])));
  return _mm256_add_ps(a, b);
}
MP_AVX2 inline __m256 tapPick8(const float* x, __m256 later) {
  return _mm256_blendv_ps(_mm256_loadu_ps(x), _mm256_loadu_ps(x + 1), later);
}

template <int Channels>
MP_AVX2 void eightAvx2(const EightPass& s, int n, float env, const float* envs, float* const* out,
                      int numChannels, int start) {
  const __m256 envv = _mm256_set1_ps(env), half = _mm256_set1_ps(0.5f);
  const __m256i lanes = _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7);
  const int sources = Channels == 1 || numChannels == 1 ? 1 : 2;
  for (int j = 0; j < n; j += 8) {
    const __m256 u = _mm256_sub_ps(_mm256_load_ps(s.t + j), half);
    const __m256 v = _mm256_mul_ps(u, u);
    __m256 w[8];
    for (int p = 0; p < 4; ++p) {
      const __m256 e = _mm256_add_ps(_mm256_set1_ps(kEight[p].e0), _mm256_mul_ps(_mm256_set1_ps(kEight[p].e1), v));
      const __m256 o = _mm256_mul_ps(
          _mm256_add_ps(_mm256_set1_ps(kEight[p].o0), _mm256_mul_ps(_mm256_set1_ps(kEight[p].o1), v)), u);
      w[4 + p] = _mm256_add_ps(e, o);
      w[3 - p] = _mm256_sub_ps(e, o);
    }
    const int a = s.at[j];
    const __m256i at = _mm256_load_si256(reinterpret_cast<const __m256i*>(s.at + j));
    const __m256i off = _mm256_sub_epi32(at, _mm256_add_epi32(_mm256_set1_epi32(a), lanes));
    const __m256i still = _mm256_cmpeq_epi32(off, _mm256_setzero_si256());
    const int same = _mm256_movemask_ps(_mm256_castsi256_ps(still));
    __m256 y[2];
    if (same == 0xff) {
      for (int c = 0; c < sources; ++c) {
        const float* const x = s.x[c] + kPassBefore + a;
        y[c] = tapSum8(_mm256_loadu_ps(x), _mm256_loadu_ps(x + 1), _mm256_loadu_ps(x + 2), _mm256_loadu_ps(x + 3),
                        _mm256_loadu_ps(x + 4), _mm256_loadu_ps(x + 5), _mm256_loadu_ps(x + 6),
                        _mm256_loadu_ps(x + 7), w);
      }
    } else {
      const __m256i on = _mm256_cmpeq_epi32(off, _mm256_set1_epi32(1));
      const __m256i back = _mm256_cmpeq_epi32(off, _mm256_set1_epi32(-1));
      const bool skips = (same | _mm256_movemask_ps(_mm256_castsi256_ps(on))) == 0xff;
      const bool repeats = (same | _mm256_movemask_ps(_mm256_castsi256_ps(back))) == 0xff;
      for (int c = 0; c < sources; ++c) {
        if (skips || repeats) {
          const __m256 later = _mm256_castsi256_ps(skips ? on : still);
          const float* const x = s.x[c] + kPassBefore + a - (skips ? 0 : 1);
          y[c] = tapSum8(tapPick8(x, later), tapPick8(x + 1, later), tapPick8(x + 2, later),
                          tapPick8(x + 3, later), tapPick8(x + 4, later), tapPick8(x + 5, later),
                          tapPick8(x + 6, later), tapPick8(x + 7, later), w);
        } else {
          const float* const x = s.x[c] + kPassBefore;
          y[c] = tapSum8(_mm256_i32gather_ps(x, at, 4), _mm256_i32gather_ps(x + 1, at, 4),
                          _mm256_i32gather_ps(x + 2, at, 4), _mm256_i32gather_ps(x + 3, at, 4),
                          _mm256_i32gather_ps(x + 4, at, 4), _mm256_i32gather_ps(x + 5, at, 4),
                          _mm256_i32gather_ps(x + 6, at, 4), _mm256_i32gather_ps(x + 7, at, 4), w);
        }
      }
    }
    const int left = n - j;
    if (left >= 8) {
      const __m256 level = envs != nullptr ? _mm256_loadu_ps(envs + j) : envv;
      for (int ch = 0; ch < numChannels; ++ch) {
        float* const o = out[ch] + start + j;
        _mm256_storeu_ps(o, _mm256_add_ps(_mm256_loadu_ps(o), _mm256_mul_ps(y[ch < sources ? ch : sources - 1], level)));
      }
    } else {
      alignas(32) float last[8];
      for (int ch = 0; ch < numChannels; ++ch) {
        _mm256_store_ps(last, y[ch < sources ? ch : sources - 1]);
        for (int m = 0; m < left; ++m) out[ch][start + j + m] += last[m] * (envs != nullptr ? envs[j + m] : env);
      }
    }
  }
}

template <typename T>
void eightHeldSse2(const T* data, int channels, int64_t first, int count, float* l, float* r) {
  int i = 0;
  constexpr int kPast = std::is_same_v<T, Pcm24> ? 2 : 0;
  __m128 row[2];
  if (channels == 2) {
    for (; i + 4 + kPast <= count; i += 4) {
      tapsSse(data, 2, first + i + 1, row);
      _mm_storeu_ps(l + i, row[0]);
      _mm_storeu_ps(r + i, row[1]);
    }
  } else {
    for (; i + 4 + kPast <= count; i += 4) {
      tapsSse(data, 1, first + i + 1, row);
      _mm_storeu_ps(l + i, row[0]);
    }
  }
  eightHeldScalar(data, channels, first, i, count, l, r);
}

void eightPlacesSse2(EightPass& s, double cursor, double ratio, double grow, double whole, int n) {
  double p = cursor - whole;
  for (int j = 0; j < n; j += 4) {
    const __m128d pv = _mm_set1_pd(p);
    const __m128d p01 = _mm_add_pd(pv, _mm_setr_pd(0.0, ratio));
    const __m128d p23 = _mm_add_pd(pv, _mm_setr_pd(2.0 * ratio + grow, 3.0 * ratio + 3.0 * grow));
    const __m128i k01 = _mm_cvttpd_epi32(p01), k23 = _mm_cvttpd_epi32(p23);
    _mm_store_si128(reinterpret_cast<__m128i*>(s.at + j), _mm_unpacklo_epi64(k01, k23));
    _mm_store_ps(s.t + j, _mm_movelh_ps(_mm_cvtpd_ps(_mm_sub_pd(p01, _mm_cvtepi32_pd(k01))),
                                        _mm_cvtpd_ps(_mm_sub_pd(p23, _mm_cvtepi32_pd(k23)))));
    p += 4.0 * ratio + 6.0 * grow;
    ratio += 4.0 * grow;
  }
}

inline __m128 tapSum4(__m128 x0, __m128 x1, __m128 x2, __m128 x3, __m128 x4, __m128 x5, __m128 x6, __m128 x7,
                       const __m128* w) {
  const __m128 a = _mm_add_ps(_mm_add_ps(_mm_mul_ps(x0, w[0]), _mm_mul_ps(x1, w[1])),
                              _mm_add_ps(_mm_mul_ps(x2, w[2]), _mm_mul_ps(x3, w[3])));
  const __m128 b = _mm_add_ps(_mm_add_ps(_mm_mul_ps(x4, w[4]), _mm_mul_ps(x5, w[5])),
                              _mm_add_ps(_mm_mul_ps(x6, w[6]), _mm_mul_ps(x7, w[7])));
  return _mm_add_ps(a, b);
}
inline __m128 tapPick4(const float* x, __m128 later) {
  return _mm_or_ps(_mm_andnot_ps(later, _mm_loadu_ps(x)), _mm_and_ps(later, _mm_loadu_ps(x + 1)));
}
inline __m128 tapEach4(const float* x, const int32_t* at) {
  return _mm_setr_ps(x[at[0]], x[at[1]], x[at[2]], x[at[3]]);
}

template <int Channels>
void eightSse2(const EightPass& s, int n, float env, const float* envs, float* const* out, int numChannels,
              int start) {
  const __m128 envv = _mm_set1_ps(env), half = _mm_set1_ps(0.5f);
  const __m128i lanes = _mm_setr_epi32(0, 1, 2, 3);
  const int sources = Channels == 1 || numChannels == 1 ? 1 : 2;
  for (int j = 0; j < n; j += 4) {
    const __m128 u = _mm_sub_ps(_mm_load_ps(s.t + j), half);
    const __m128 v = _mm_mul_ps(u, u);
    __m128 w[8];
    for (int p = 0; p < 4; ++p) {
      const __m128 e = _mm_add_ps(_mm_set1_ps(kEight[p].e0), _mm_mul_ps(_mm_set1_ps(kEight[p].e1), v));
      const __m128 o =
          _mm_mul_ps(_mm_add_ps(_mm_set1_ps(kEight[p].o0), _mm_mul_ps(_mm_set1_ps(kEight[p].o1), v)), u);
      w[4 + p] = _mm_add_ps(e, o);
      w[3 - p] = _mm_sub_ps(e, o);
    }
    const int a = s.at[j];
    const __m128i at = _mm_load_si128(reinterpret_cast<const __m128i*>(s.at + j));
    const __m128i off = _mm_sub_epi32(at, _mm_add_epi32(_mm_set1_epi32(a), lanes));
    const __m128i still = _mm_cmpeq_epi32(off, _mm_setzero_si128());
    const int same = _mm_movemask_ps(_mm_castsi128_ps(still));
    __m128 y[2];
    if (same == 0xf) {
      for (int c = 0; c < sources; ++c) {
        const float* const x = s.x[c] + kPassBefore + a;
        y[c] = tapSum4(_mm_loadu_ps(x), _mm_loadu_ps(x + 1), _mm_loadu_ps(x + 2), _mm_loadu_ps(x + 3),
                        _mm_loadu_ps(x + 4), _mm_loadu_ps(x + 5), _mm_loadu_ps(x + 6), _mm_loadu_ps(x + 7), w);
      }
    } else {
      const __m128i on = _mm_cmpeq_epi32(off, _mm_set1_epi32(1));
      const __m128i back = _mm_cmpeq_epi32(off, _mm_set1_epi32(-1));
      const bool skips = (same | _mm_movemask_ps(_mm_castsi128_ps(on))) == 0xf;
      const bool repeats = (same | _mm_movemask_ps(_mm_castsi128_ps(back))) == 0xf;
      for (int c = 0; c < sources; ++c) {
        if (skips || repeats) {
          const __m128 later = _mm_castsi128_ps(skips ? on : still);
          const float* const x = s.x[c] + kPassBefore + a - (skips ? 0 : 1);
          y[c] = tapSum4(tapPick4(x, later), tapPick4(x + 1, later), tapPick4(x + 2, later),
                          tapPick4(x + 3, later), tapPick4(x + 4, later), tapPick4(x + 5, later),
                          tapPick4(x + 6, later), tapPick4(x + 7, later), w);
        } else {
          const float* const x = s.x[c] + kPassBefore;
          const int32_t* const k = s.at + j;
          y[c] = tapSum4(tapEach4(x, k), tapEach4(x + 1, k), tapEach4(x + 2, k), tapEach4(x + 3, k),
                          tapEach4(x + 4, k), tapEach4(x + 5, k), tapEach4(x + 6, k), tapEach4(x + 7, k), w);
        }
      }
    }
    const int left = n - j;
    if (left >= 4) {
      const __m128 level = envs != nullptr ? _mm_loadu_ps(envs + j) : envv;
      for (int ch = 0; ch < numChannels; ++ch) {
        float* const o = out[ch] + start + j;
        _mm_storeu_ps(o, _mm_add_ps(_mm_loadu_ps(o), _mm_mul_ps(y[ch < sources ? ch : sources - 1], level)));
      }
    } else {
      alignas(16) float last[4];
      for (int ch = 0; ch < numChannels; ++ch) {
        _mm_store_ps(last, y[ch < sources ? ch : sources - 1]);
        for (int m = 0; m < left; ++m) out[ch][start + j + m] += last[m] * (envs != nullptr ? envs[j + m] : env);
      }
    }
  }
}
#endif  // MP_SIMD_X86

#if defined(MP_SIMD_NEON)
template <typename T>
void eightHeldNeon(const T* data, int channels, int64_t first, int count, float* l, float* r) {
  int i = 0;
  constexpr int kPast = std::is_same_v<T, Pcm24> ? 2 : 0;
  float32x4_t row[2];
  if (channels == 2) {
    for (; i + 4 + kPast <= count; i += 4) {
      taps(data, 2, first + i + 1, row);
      vst1q_f32(l + i, row[0]);
      vst1q_f32(r + i, row[1]);
    }
  } else {
    for (; i + 4 + kPast <= count; i += 4) {
      taps(data, 1, first + i + 1, row);
      vst1q_f32(l + i, row[0]);
    }
  }
  eightHeldScalar(data, channels, first, i, count, l, r);
}

#if defined(__aarch64__)
void eightPlacesNeon(EightPass& s, double cursor, double ratio, double grow, double whole, int n) {
  double p = cursor - whole;
  for (int j = 0; j < n; j += 4) {
    const float64x2_t pv = vdupq_n_f64(p);
    const float64x2_t p01 = vaddq_f64(pv, vsetq_lane_f64(ratio, vdupq_n_f64(0.0), 1));
    const float64x2_t p23 = vaddq_f64(pv, vsetq_lane_f64(3.0 * ratio + 3.0 * grow, vdupq_n_f64(2.0 * ratio + grow), 1));
    const int64x2_t k01 = vcvtq_s64_f64(p01), k23 = vcvtq_s64_f64(p23);
    vst1q_s32(s.at + j, vcombine_s32(vmovn_s64(k01), vmovn_s64(k23)));
    vst1q_f32(s.t + j, vcvt_high_f32_f64(vcvt_f32_f64(vsubq_f64(p01, vcvtq_f64_s64(k01))),
                                         vsubq_f64(p23, vcvtq_f64_s64(k23))));
    p += 4.0 * ratio + 6.0 * grow;
    ratio += 4.0 * grow;
  }
}
#endif

inline float32x4_t tapSum4(float32x4_t x0, float32x4_t x1, float32x4_t x2, float32x4_t x3, float32x4_t x4,
                            float32x4_t x5, float32x4_t x6, float32x4_t x7, const float32x4_t* w) {
#if defined(__aarch64__)
  const float32x4_t a = vfmaq_f32(vfmaq_f32(vfmaq_f32(vmulq_f32(x0, w[0]), x1, w[1]), x2, w[2]), x3, w[3]);
  const float32x4_t b = vfmaq_f32(vfmaq_f32(vfmaq_f32(vmulq_f32(x4, w[4]), x5, w[5]), x6, w[6]), x7, w[7]);
#else
  const float32x4_t a = vaddq_f32(vaddq_f32(vmulq_f32(x0, w[0]), vmulq_f32(x1, w[1])),
                                  vaddq_f32(vmulq_f32(x2, w[2]), vmulq_f32(x3, w[3])));
  const float32x4_t b = vaddq_f32(vaddq_f32(vmulq_f32(x4, w[4]), vmulq_f32(x5, w[5])),
                                  vaddq_f32(vmulq_f32(x6, w[6]), vmulq_f32(x7, w[7])));
#endif
  return vaddq_f32(a, b);
}
inline float32x4_t tapPick4(const float* x, uint32x4_t later) {
  return vbslq_f32(later, vld1q_f32(x + 1), vld1q_f32(x));
}
inline float32x4_t tapEach4(const float* x, const int32_t* at) {
  const float f[4] = {x[at[0]], x[at[1]], x[at[2]], x[at[3]]};
  return vld1q_f32(f);
}

template <int Channels>
void eightNeon(const EightPass& s, int n, float env, const float* envs, float* const* out, int numChannels,
              int start) {
  const float32x4_t envv = vdupq_n_f32(env), half = vdupq_n_f32(0.5f);
  static const int32_t kLanes[4] = {0, 1, 2, 3};
  const int32x4_t lanes = vld1q_s32(kLanes);
  const int sources = Channels == 1 || numChannels == 1 ? 1 : 2;
  for (int j = 0; j < n; j += 4) {
    const float32x4_t u = vsubq_f32(vld1q_f32(s.t + j), half);
    const float32x4_t v = vmulq_f32(u, u);
    float32x4_t w[8];
    for (int p = 0; p < 4; ++p) {
#if defined(__aarch64__)
      const float32x4_t e = vfmaq_f32(vdupq_n_f32(kEight[p].e0), vdupq_n_f32(kEight[p].e1), v);
      const float32x4_t o = vfmaq_f32(vdupq_n_f32(kEight[p].o0), vdupq_n_f32(kEight[p].o1), v);
      w[4 + p] = vfmaq_f32(e, o, u);
      w[3 - p] = vfmsq_f32(e, o, u);
#else
      const float32x4_t e = vaddq_f32(vdupq_n_f32(kEight[p].e0), vmulq_f32(vdupq_n_f32(kEight[p].e1), v));
      const float32x4_t o =
          vmulq_f32(vaddq_f32(vdupq_n_f32(kEight[p].o0), vmulq_f32(vdupq_n_f32(kEight[p].o1), v)), u);
      w[4 + p] = vaddq_f32(e, o);
      w[3 - p] = vsubq_f32(e, o);
#endif
    }
    const int32_t* const k = s.at + j;
    const int a = k[0];
    const int off1 = k[1] - a - 1, off2 = k[2] - a - 2, off3 = k[3] - a - 3;
    float32x4_t y[2];
    if ((off1 | off2 | off3) == 0) {
      for (int c = 0; c < sources; ++c) {
        const float* const x = s.x[c] + kPassBefore + a;
        y[c] = tapSum4(vld1q_f32(x), vld1q_f32(x + 1), vld1q_f32(x + 2), vld1q_f32(x + 3), vld1q_f32(x + 4),
                        vld1q_f32(x + 5), vld1q_f32(x + 6), vld1q_f32(x + 7), w);
      }
    } else {
      const int32x4_t off = vsubq_s32(vld1q_s32(k), vaddq_s32(vdupq_n_s32(a), lanes));
      const bool skips = ((off1 | off2 | off3) & ~1) == 0;
      const bool repeats = off1 >= -1 && off1 <= 0 && off2 >= -1 && off2 <= 0 && off3 >= -1 && off3 <= 0;
      for (int c = 0; c < sources; ++c) {
        if (skips || repeats) {
          const uint32x4_t later = vceqq_s32(off, vdupq_n_s32(skips ? 1 : 0));
          const float* const x = s.x[c] + kPassBefore + a - (skips ? 0 : 1);
          y[c] = tapSum4(tapPick4(x, later), tapPick4(x + 1, later), tapPick4(x + 2, later),
                          tapPick4(x + 3, later), tapPick4(x + 4, later), tapPick4(x + 5, later),
                          tapPick4(x + 6, later), tapPick4(x + 7, later), w);
        } else {
          const float* const x = s.x[c] + kPassBefore;
          y[c] = tapSum4(tapEach4(x, k), tapEach4(x + 1, k), tapEach4(x + 2, k), tapEach4(x + 3, k),
                          tapEach4(x + 4, k), tapEach4(x + 5, k), tapEach4(x + 6, k), tapEach4(x + 7, k), w);
        }
      }
    }
    const int left = n - j;
    if (left >= 4) {
      const float32x4_t level = envs != nullptr ? vld1q_f32(envs + j) : envv;
      for (int ch = 0; ch < numChannels; ++ch) {
        float* const o = out[ch] + start + j;
        vst1q_f32(o, vaddq_f32(vld1q_f32(o), vmulq_f32(y[ch < sources ? ch : sources - 1], level)));
      }
    } else {
      float last[4];
      for (int ch = 0; ch < numChannels; ++ch) {
        vst1q_f32(last, y[ch < sources ? ch : sources - 1]);
        for (int m = 0; m < left; ++m) out[ch][start + j + m] += last[m] * (envs != nullptr ? envs[j + m] : env);
      }
    }
  }
}
#endif  // MP_SIMD_NEON

// The longest step of a run.
inline double longestStep(double ratio, int frames, const PerFrame& pf) {
  double top = std::max(ratio, ratio + static_cast<double>(frames) * pf.grow);
  if (pf.ratios != nullptr) {
    top = 0.0;
    for (int j = 0; j < frames; ++j) top = std::max(top, pf.ratios[j]);
  }
  return top;
}

template <typename T>
double runEight(Isa isa, const T* data, int channels, double cursor, double ratio, float env, float* const* out,
               int numChannels, int start, int frames, PerFrame pf, int64_t base) {
  EightPass s;
  const double top = longestStep(ratio, frames, pf);
  double p = cursor;
  int done = 0;
  while (done < frames) {
    // As many frames as the pass has room for, at the longest step of the run.
    int n = std::min(frames - done, kPassFrames);
    const double room = static_cast<double>(kPassHeld - 24) - static_cast<double>(kPassLanes) * top;
    if (static_cast<double>(n) * top > room) n = std::max(1, static_cast<int>(room / std::max(top, 1.0e-9)));
    const int filled = (n + kPassLanes - 1) / kPassLanes * kPassLanes;
    const auto first = static_cast<int64_t>(p);
    const auto whole = static_cast<double>(first);
    double next = p;
    const bool onGrid = pf.ratios == nullptr && sweepExact(p, ratio, pf.grow, filled);
    if (onGrid) next = sweepAt(p, ratio, pf.grow, n);
#if defined(MP_SIMD_X86)
    if (onGrid && isa == Isa::Avx2) eightPlacesAvx2(s, p, ratio, pf.grow, whole, filled);
    else if (onGrid && isa == Isa::Sse2) eightPlacesSse2(s, p, ratio, pf.grow, whole, filled);
    else
#elif defined(MP_SIMD_NEON) && defined(__aarch64__)
    if (onGrid && isa == Isa::Neon) eightPlacesNeon(s, p, ratio, pf.grow, whole, filled);
    else
#endif
    {
      double q = p, r = ratio;
      for (int j = 0; j < filled; ++j) {
        if (j == n) next = q;
        const double from = q - whole;
        s.at[j] = static_cast<int32_t>(from);
        s.t[j] = static_cast<float>(from - static_cast<double>(s.at[j]));
        q += pf.ratios != nullptr ? (j < n ? pf.ratios[done + j] : top) : r;
        r += pf.grow;
      }
      if (n == filled) next = q;
    }
    // The frames from three before the first position to four after the last,
    // silence before the sample's first one.
    const int count = s.at[n - 1] + 8;
    const int end = s.at[filled - 1] + 8 + kPassBefore + 1;
    const auto missing = static_cast<int>(std::clamp<int64_t>(base + 3 - first, 0, 3));
    const int64_t from = first - 3 + missing - base;
    for (int c = 0; c < channels; ++c) {
      std::fill_n(s.x[c], kPassBefore + missing, 0.0f);
      std::fill(s.x[c] + kPassBefore + count, s.x[c] + kPassBefore + end, 0.0f);
    }
    float* const l = s.x[0] + kPassBefore + missing;
    float* const r = s.x[1] + kPassBefore + missing;
    const float* const envs = pf.envs != nullptr ? pf.envs + done : nullptr;
#if defined(MP_SIMD_X86)
    if (isa == Isa::Avx2) {
      eightHeldAvx2(data, channels, from, count - missing, l, r);
      if (channels == 1) eightAvx2<1>(s, n, env, envs, out, numChannels, start + done);
      else eightAvx2<2>(s, n, env, envs, out, numChannels, start + done);
    } else if (isa == Isa::Sse2) {
      eightHeldSse2(data, channels, from, count - missing, l, r);
      if (channels == 1) eightSse2<1>(s, n, env, envs, out, numChannels, start + done);
      else eightSse2<2>(s, n, env, envs, out, numChannels, start + done);
    } else
#elif defined(MP_SIMD_NEON)
    if (isa == Isa::Neon) {
      eightHeldNeon(data, channels, from, count - missing, l, r);
      if (channels == 1) eightNeon<1>(s, n, env, envs, out, numChannels, start + done);
      else eightNeon<2>(s, n, env, envs, out, numChannels, start + done);
    } else
#endif
    {
      eightHeldScalar(data, channels, from, 0, count - missing, l, r);
      eightScalar(s, channels, 0, n, env, envs, out, numChannels, start + done);
    }
    ratio += static_cast<double>(n) * pf.grow;
    p = next;
    done += n;
  }
  return p;
}

template <typename T>
void hold(Isa isa, const T* data, int channels, int64_t first, int count, float* l, float* r) {
#if defined(MP_SIMD_X86)
  if (isa == Isa::Avx2) return eightHeldAvx2(data, channels, first, count, l, r);
  if (isa == Isa::Sse2) return eightHeldSse2(data, channels, first, count, l, r);
#elif defined(MP_SIMD_NEON)
  if (isa == Isa::Neon) return eightHeldNeon(data, channels, first, count, l, r);
#endif
  (void)isa;
  eightHeldScalar(data, channels, first, 0, count, l, r);
}

// One step and one level, as most voices have: the short way (addShifted), from
// the frames a pass reads as floats.
template <typename T>
double runSteady(Isa isa, const T* data, int channels, double cursor, double ratio, float env, float* const* out,
                 int numChannels, int start, int frames, int64_t base, Taps taps) {
  constexpr int kPass = 256, kBefore = 1;
  float held[2][kBefore + 2 * kPass + 8 + kShiftPast];
  // Four taps read one frame before the place and two after it, eight three and four.
  const int skip = taps == Taps::Eight ? 0 : 2;
  double p = cursor;
  for (int done = 0; done < frames;) {
    const int n = std::min(frames - done, kPass);
    const auto first = static_cast<int64_t>(p);
    const double from = p - static_cast<double>(first);
    const int count = static_cast<int>(from + static_cast<double>(n - 1) * ratio) + 8 - skip;
    // Silence before the sample's first frame.
    const int missing = std::max(skip, static_cast<int>(std::clamp<int64_t>(base + kShiftBefore - first, 0, kShiftBefore)));
    for (int c = 0; c < channels; ++c) std::fill_n(held[c], kBefore + missing, 0.0f);
    hold(isa, data, channels, first - kShiftBefore + missing - base, count - missing, held[0] + kBefore + missing,
         held[1] + kBefore + missing);
    const float* const x[2] = {held[0] + kBefore, held[1] + kBefore};
    const auto at = static_cast<uint64_t>(from * 4294967296.0), step = static_cast<uint64_t>(ratio * 4294967296.0);
    if (channels == numChannels) {
      float* const into[2] = {out[0] + start + done, out[channels - 1] + start + done};
      addShifted(isa, x, channels, at, step, n, env, into, taps);
    } else {
      // One channel into every output.
      float alone[kPass];
      std::fill_n(alone, n, 0.0f);
      float* const into[2] = {alone, alone};
      addShifted(isa, x, 1, at, step, n, env, into, taps);
      for (int ch = 0; ch < numChannels; ++ch)
        for (int j = 0; j < n; ++j) out[ch][start + done + j] += alone[j];
    }
    p += static_cast<double>(n) * ratio;
    done += n;
  }
  return p;
}

#if defined(MP_SIMD_X86)
// The upper halves of the registers are given back: a compiler can leave them in
// use on the way out of a run, and some processors then take hundreds of cycles
// for the first SSE instruction after it.
MP_AVX2 void clearUpper() { _mm256_zeroupper(); }
#endif

template <typename T>
double run(Isa isa, const T* data, int channels, double cursor, double ratio, float env,
           float* const* out, int numChannels, int start, int frames, PerFrame pf,
           int64_t base) {
  // At the recorded pitch from a whole frame there is nothing between frames.
  const bool between = !(pf.ratios == nullptr && pf.grow == 0.0 && ratio == 1.0 &&
                         cursor == static_cast<double>(static_cast<int64_t>(cursor)));
  if (between && isa != Isa::None && pf.ratios == nullptr && pf.envs == nullptr && pf.grow == 0.0 &&
      ratio <= 2.0 && gridExact(cursor, ratio, frames) && (channels == numChannels ? channels <= 2 : channels == 1))
    return runSteady(isa, data, channels, cursor, ratio, env, out, numChannels, start, frames, base, pf.taps);
  if (between && pf.taps == Taps::Eight && channels <= 2 && longestStep(ratio, frames, pf) <= kPassTop)
    return runEight(isa, data, channels, cursor, ratio, env, out, numChannels, start, frames, pf, base);
#if defined(MP_SIMD_X86)
  if (isa == Isa::Avx2) {
    const double end = runAvx2(data, channels, cursor, ratio, env, out, numChannels, start, frames, pf,
                               base);
    clearUpper();
    return end;
  }
  if (isa == Isa::Sse2)
    return runSse2(data, channels, cursor, ratio, env, out, numChannels, start, frames, pf,
                   base);
#endif
#if defined(MP_SIMD_NEON)
  if (isa == Isa::Neon)
    return runNeon(data, channels, cursor, ratio, env, out, numChannels, start, frames, pf,
                   base);
#endif
  (void)isa;
  return runScalar(data, channels, cursor, ratio, env, out, numChannels, start, frames, pf, 0,
                   base);
}

// How far the twenty-bit index may run: the byte offset of a sample is
// (i*5)>>1, so the product i*5 has to fit in an int. Past this the vector
// path would wrap round, and the scalar path takes over.
constexpr int64_t kPcm20IndexLimit = 400000000;

// The twenty-bit run. As every other width's, except that the index range is
// checked first: the packed layout costs an address computation per sample,
// and that computation has to fit.
double runPcm20(Isa isa, const Pcm20* data, int channels, double cursor, double ratio,
                float env, float* const* out, int numChannels, int start, int frames,
                PerFrame pf, int64_t base) {
  // How far the run reads: the cursor plus the steps it takes.
  double span = std::max(std::abs(ratio), std::abs(ratio + static_cast<double>(frames) * pf.grow)) *
                static_cast<double>(frames);
  if (pf.ratios != nullptr) {
    double worst = 0.0;
    for (int j = 0; j < frames; ++j) worst = std::max(worst, std::abs(pf.ratios[j]));
    span = worst * static_cast<double>(frames);
  }
  const double last = cursor - static_cast<double>(base) + span + 4.0;
  if (last * static_cast<double>(channels) > static_cast<double>(kPcm20IndexLimit))
    return runScalar(data, channels, cursor, ratio, env, out, numChannels, start, frames, pf, 0,
                     base);
  return run(isa, data, channels, cursor, ratio, env, out, numChannels, start, frames, pf, base);
}

// ---------------------------------------------------------------- a step that rests

// The arithmetic is the plain code's (eightTaps, hermite) in its order, with no
// step joined to the next on x86: a voice sounds the same to the bit whichever
// way it is read and wherever its runs are cut. Positions are on the grid
// (onGrid), so a fraction is a whole number of 2^-28 and becomes a float with
// the one rounding the plain code gives it.
constexpr float kFraction = 1.0f / 268435456.0f;
// The fraction's 32 bits with their top one turned, to compare them as signed.
inline uint32_t turned(uint64_t at) { return static_cast<uint32_t>(at) ^ 0x80000000u; }
// How many frames of the sample lie between the first and the last a group reads from.
inline int shiftSpan(uint64_t at, uint64_t step, int last) {
  return static_cast<int>((static_cast<uint64_t>(static_cast<uint32_t>(at)) + step * static_cast<uint64_t>(last)) >> 32);
}

void shiftedScalar(const float* const* x, int channels, uint64_t at, uint64_t step, int count, float level,
                   float* const* sum, Taps taps) {
  for (int j = 0; j < count; ++j, at += step) {
    const auto a = static_cast<int64_t>(at >> 32);
    const float t = static_cast<float>(static_cast<double>(static_cast<uint32_t>(at)) / 4294967296.0);
    for (int c = 0; c < channels; ++c) {
      const float* const f = x[c] + a;
      sum[c][j] += (taps == Taps::Eight ? eightTaps(f, t) : hermite(f[2], f[3], f[4], f[5], t)) * level;
    }
  }
}

#if defined(MP_SIMD_X86)
// The eight frames of one tap. By how far the group reads: frames one after
// another, one skipped on the way, all within one load, within two, or wide apart.
enum class Reads { Straight, Skip, One, Two, Wide };
struct Places8 {
  __m256i k, up;  // each frame's from the first; the upper four from their own first
  __m256 later;   // Skip: the frames past it
  int h;
};
template <Reads How>
MP_AVX2 inline __m256 tapOf8(const float* f, const Places8& p) {
  if constexpr (How == Reads::Straight) return _mm256_loadu_ps(f);
  else if constexpr (How == Reads::Skip) return _mm256_blendv_ps(_mm256_loadu_ps(f), _mm256_loadu_ps(f + 1), p.later);
  else if constexpr (How == Reads::One) return _mm256_permutevar8x32_ps(_mm256_loadu_ps(f), p.k);
  else if constexpr (How == Reads::Two)
    return _mm256_blend_ps(_mm256_permutevar8x32_ps(_mm256_loadu_ps(f), p.k),
                           _mm256_permutevar8x32_ps(_mm256_loadu_ps(f + p.h), p.up), 0xf0);
  else return _mm256_i32gather_ps(f, p.k, 4);
}
// Written out, tap by tap: a loop over arrays of them goes through memory.
template <Reads How>
MP_AVX2 inline __m256 tapsOf8(const float* f, const Places8& p, __m256 w0, __m256 w1, __m256 w2, __m256 w3, __m256 w4,
                              __m256 w5, __m256 w6, __m256 w7) {
  const __m256 a = _mm256_add_ps(_mm256_mul_ps(tapOf8<How>(f, p), w0), _mm256_mul_ps(tapOf8<How>(f + 1, p), w1));
  const __m256 b = _mm256_add_ps(_mm256_mul_ps(tapOf8<How>(f + 2, p), w2), _mm256_mul_ps(tapOf8<How>(f + 3, p), w3));
  const __m256 c = _mm256_add_ps(_mm256_mul_ps(tapOf8<How>(f + 4, p), w4), _mm256_mul_ps(tapOf8<How>(f + 5, p), w5));
  const __m256 d = _mm256_add_ps(_mm256_mul_ps(tapOf8<How>(f + 6, p), w6), _mm256_mul_ps(tapOf8<How>(f + 7, p), w7));
  return _mm256_add_ps(_mm256_add_ps(a, b), _mm256_add_ps(c, d));
}
template <Reads How>
MP_AVX2 inline __m256 fourOf8(const float* f, const Places8& p, __m256 t) {
  return hermite8(tapOf8<How>(f + 2, p), tapOf8<How>(f + 3, p), tapOf8<How>(f + 4, p), tapOf8<How>(f + 5, p), t);
}

// Whole groups of eight. From the position to the sum is one short chain: with
// a long one a processor cannot take up the next groups beside it.
template <int Channels, int Pairs>
MP_AVX2 void shiftedAvx2(const float* const* x, uint64_t at, uint64_t step, int count, float level, float* const* sum) {
  alignas(32) int32_t whole[8], part[8];
  for (int i = 0; i < 8; ++i) {
    const uint64_t q = step * static_cast<uint64_t>(i);
    whole[i] = static_cast<int32_t>(q >> 32);
    part[i] = static_cast<int32_t>(static_cast<uint32_t>(q));
  }
  const __m256i m = _mm256_load_si256(reinterpret_cast<const __m256i*>(whole));
  const __m256i fr = _mm256_load_si256(reinterpret_cast<const __m256i*>(part));
  const __m256i lanes = _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7);
  const __m256 envv = _mm256_set1_ps(level);
  const bool longer = step >= (uint64_t{1} << 32);
  for (int j = 0; j + 8 <= count; j += 8, at += 8 * step) {
    const __m256i base = _mm256_set1_epi32(static_cast<int32_t>(turned(at)));
    const __m256i frac = _mm256_add_epi32(base, fr);
    Places8 p;
    p.k = _mm256_sub_epi32(m, _mm256_cmpgt_epi32(base, frac));
    const __m256i parts = _mm256_xor_si256(_mm256_srli_epi32(frac, 4), _mm256_set1_epi32(0x08000000));
    const __m256 t = _mm256_mul_ps(_mm256_cvtepi32_ps(parts), _mm256_set1_ps(kFraction));
    const __m256 u = _mm256_sub_ps(t, _mm256_set1_ps(0.5f)), v = _mm256_mul_ps(u, u);
#define MP_PAIR(i, before, after)                                                                                     \
  const __m256 e##i = _mm256_add_ps(_mm256_set1_ps(kEight[i].e0), _mm256_mul_ps(_mm256_set1_ps(kEight[i].e1), v));    \
  const __m256 o##i = _mm256_mul_ps(                                                                                  \
      _mm256_add_ps(_mm256_set1_ps(kEight[i].o0), _mm256_mul_ps(_mm256_set1_ps(kEight[i].o1), v)), u);                \
  after = _mm256_add_ps(e##i, o##i);                                                                                  \
  before = _mm256_sub_ps(e##i, o##i);
    __m256 w0 = t, w1 = t, w2 = t, w3 = t, w4 = t, w5 = t, w6 = t, w7 = t;
    if constexpr (Pairs == 4) {
      MP_PAIR(0, w3, w4)
      MP_PAIR(1, w2, w5)
      MP_PAIR(2, w1, w6)
      MP_PAIR(3, w0, w7)
    }
#undef MP_PAIR
    // The frames never fall back, so how far the last one lies says how the others do.
    const int span = shiftSpan(at, step, 7);
    const Reads how = span == 7                ? Reads::Straight
                      : span == 8 && longer    ? Reads::Skip
                      : span < 8               ? Reads::One
                      : span < 16              ? Reads::Two
                                               : Reads::Wide;
    p.h = shiftSpan(at, step, 4);
    p.later = _mm256_castsi256_ps(_mm256_cmpgt_epi32(p.k, lanes));
    p.up = _mm256_sub_epi32(_mm256_permute2x128_si256(p.k, p.k, 0x11), _mm256_set1_epi32(p.h));
    for (int c = 0; c < Channels; ++c) {
      const float* const f = x[c] + (at >> 32);
      __m256 y;
#define MP_TAPS(how)                                                             \
  if constexpr (Pairs == 4) y = tapsOf8<how>(f, p, w0, w1, w2, w3, w4, w5, w6, w7); \
  else y = fourOf8<how>(f, p, t);
      switch (how) {
        case Reads::Straight: MP_TAPS(Reads::Straight) break;
        case Reads::Skip: MP_TAPS(Reads::Skip) break;
        case Reads::One: MP_TAPS(Reads::One) break;
        case Reads::Two: MP_TAPS(Reads::Two) break;
        default: MP_TAPS(Reads::Wide) break;
      }
#undef MP_TAPS
      _mm256_storeu_ps(sum[c] + j, _mm256_add_ps(_mm256_loadu_ps(sum[c] + j), _mm256_mul_ps(y, envv)));
    }
  }
}
#endif  // MP_SIMD_X86

#if defined(MP_SIMD_X86) || defined(MP_SIMD_NEON)
// Four at a time, on SSE2 and on ARM.
#if defined(MP_SIMD_X86)
using F4 = __m128;
using I4 = __m128i;
inline F4 all4(float v) { return _mm_set1_ps(v); }
inline F4 load4(const float* p) { return _mm_loadu_ps(p); }
inline void store4(float* p, F4 v) { _mm_storeu_ps(p, v); }
inline F4 mul4(F4 a, F4 b) { return _mm_mul_ps(a, b); }
inline F4 add4(F4 a, F4 b) { return _mm_add_ps(a, b); }
inline F4 more4(F4 a, F4 b, F4 to) { return _mm_add_ps(to, _mm_mul_ps(a, b)); }
inline F4 less4(F4 a, F4 b, F4 from) { return _mm_sub_ps(from, _mm_mul_ps(a, b)); }
inline I4 ints4(const int32_t* p) { return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p)); }
inline I4 all4(int32_t v) { return _mm_set1_epi32(v); }
inline I4 plus4(I4 a, I4 b) { return _mm_add_epi32(a, b); }
inline I4 minus4(I4 a, I4 b) { return _mm_sub_epi32(a, b); }
inline F4 sub4(F4 a, F4 b) { return _mm_sub_ps(a, b); }
// A turned fraction as a float from 0 to 1.
inline F4 fraction4(I4 v) {
  return _mm_mul_ps(_mm_cvtepi32_ps(_mm_xor_si128(_mm_srli_epi32(v, 4), _mm_set1_epi32(0x08000000))), _mm_set1_ps(kFraction));
}
// Ones where a < b.
inline I4 under4(I4 a, I4 b) { return _mm_cmplt_epi32(a, b); }
inline F4 pick4(I4 mask, F4 yes, F4 no) {
  const __m128 m = _mm_castsi128_ps(mask);
  return _mm_or_ps(_mm_and_ps(m, yes), _mm_andnot_ps(m, no));
}
inline void across4(F4& a, F4& b, F4& c, F4& d) { _MM_TRANSPOSE4_PS(a, b, c, d); }
#else
using F4 = float32x4_t;
using I4 = int32x4_t;
inline F4 all4(float v) { return vdupq_n_f32(v); }
inline F4 load4(const float* p) { return vld1q_f32(p); }
inline void store4(float* p, F4 v) { vst1q_f32(p, v); }
inline F4 mul4(F4 a, F4 b) { return vmulq_f32(a, b); }
inline F4 add4(F4 a, F4 b) { return vaddq_f32(a, b); }
#if defined(__aarch64__)
inline F4 more4(F4 a, F4 b, F4 to) { return vfmaq_f32(to, a, b); }
inline F4 less4(F4 a, F4 b, F4 from) { return vfmsq_f32(from, a, b); }
#else
inline F4 more4(F4 a, F4 b, F4 to) { return vaddq_f32(to, vmulq_f32(a, b)); }
inline F4 less4(F4 a, F4 b, F4 from) { return vsubq_f32(from, vmulq_f32(a, b)); }
#endif
inline I4 ints4(const int32_t* p) { return vld1q_s32(p); }
inline I4 all4(int32_t v) { return vdupq_n_s32(v); }
inline I4 plus4(I4 a, I4 b) { return vaddq_s32(a, b); }
inline I4 minus4(I4 a, I4 b) { return vsubq_s32(a, b); }
inline F4 sub4(F4 a, F4 b) { return vsubq_f32(a, b); }
inline F4 fraction4(I4 v) {
  return vcvtq_n_f32_u32(veorq_u32(vreinterpretq_u32_s32(v), vdupq_n_u32(0x80000000u)), 32);
}
inline I4 under4(I4 a, I4 b) { return vreinterpretq_s32_u32(vcltq_s32(a, b)); }
inline F4 pick4(I4 mask, F4 yes, F4 no) { return vbslq_f32(vreinterpretq_u32_s32(mask), yes, no); }
inline void across4(F4& a, F4& b, F4& c, F4& d) {
  const float32x4x2_t ab = vtrnq_f32(a, b), cd = vtrnq_f32(c, d);
  a = vcombine_f32(vget_low_f32(ab.val[0]), vget_low_f32(cd.val[0]));
  b = vcombine_f32(vget_low_f32(ab.val[1]), vget_low_f32(cd.val[1]));
  c = vcombine_f32(vget_high_f32(ab.val[0]), vget_high_f32(cd.val[0]));
  d = vcombine_f32(vget_high_f32(ab.val[1]), vget_high_f32(cd.val[1]));
}
#endif

// The four frames of a tap: one after another, or with one skipped or one read
// twice on the way.
struct Straight4 {
  const float* f;
  F4 operator()(int t) const { return load4(f + t); }
};
struct Beside4 {
  const float* f;
  int past;  // 1 or -1: from where the later ones read
  I4 later;
  F4 operator()(int t) const { return pick4(later, load4(f + t + past), load4(f + t)); }
};
template <int Pairs, typename Tap>
inline F4 tapsOf4(const Tap& tap, F4 t, F4 w0, F4 w1, F4 w2, F4 w3, F4 w4, F4 w5, F4 w6, F4 w7) {
  if constexpr (Pairs == 4) {
#if defined(__aarch64__)
    const F4 low = more4(tap(3), w3, more4(tap(2), w2, more4(tap(1), w1, mul4(tap(0), w0))));
    const F4 high = more4(tap(7), w7, more4(tap(6), w6, more4(tap(5), w5, mul4(tap(4), w4))));
    return add4(low, high);
#else
    const F4 a = more4(tap(1), w1, mul4(tap(0), w0)), b = more4(tap(3), w3, mul4(tap(2), w2));
    const F4 c = more4(tap(5), w5, mul4(tap(4), w4)), d = more4(tap(7), w7, mul4(tap(6), w6));
    return add4(add4(a, b), add4(c, d));
#endif
  } else {
    const F4 xm1 = tap(2), x0 = tap(3), x1 = tap(4), x2 = tap(5), half = all4(0.5f);
    const F4 c = mul4(sub4(x1, xm1), half), v = sub4(x0, x1), w = add4(c, v);
    const F4 a = add4(add4(w, v), mul4(sub4(x2, x0), half)), b = add4(w, a);
    const F4 r = add4(mul4(sub4(mul4(a, t), b), t), c);
    return add4(mul4(r, t), x0);
  }
}

template <int Channels, int Pairs>
void shifted4(const float* const* x, uint64_t at, uint64_t step, int count, float level, float* const* sum) {
  int32_t whole[4], part[4];
  for (int i = 0; i < 4; ++i) {
    const uint64_t q = step * static_cast<uint64_t>(i);
    whole[i] = static_cast<int32_t>(q >> 32);
    part[i] = static_cast<int32_t>(static_cast<uint32_t>(q));
  }
  const I4 fr = ints4(part);
  const bool longer = step >= (uint64_t{1} << 32);
  constexpr int32_t kLanes[4] = {0, 1, 2, 3};
  const I4 m = ints4(whole), lanes = ints4(kLanes);
  const F4 envv = all4(level);
  F4 ce[4], cf[4], co[4], cp[4];
  for (int i = 0; i < 4; ++i) {
    ce[i] = all4(kEight[i].e0);
    cf[i] = all4(kEight[i].e1);
    co[i] = all4(kEight[i].o0);
    cp[i] = all4(kEight[i].o1);
  }
  for (int j = 0; j + 4 <= count; j += 4, at += 4 * step) {
    const I4 base = all4(static_cast<int32_t>(turned(at)));
    const I4 frac = plus4(base, fr);
    const F4 t = fraction4(frac), u = sub4(t, all4(0.5f)), v = mul4(u, u);
#define MP_PAIR(i, before, after)                                              \
  const F4 e##i = more4(cf[i], v, ce[i]), o##i = more4(cp[i], v, co[i]);       \
  after = more4(o##i, u, e##i);                                                \
  before = less4(o##i, u, e##i);
    F4 w0 = t, w1 = t, w2 = t, w3 = t, w4 = t, w5 = t, w6 = t, w7 = t;
    if constexpr (Pairs == 4) {
      MP_PAIR(0, w3, w4)
      MP_PAIR(1, w2, w5)
      MP_PAIR(2, w1, w6)
      MP_PAIR(3, w0, w7)
    }
#undef MP_PAIR
    const int span = shiftSpan(at, step, 3);
    for (int c = 0; c < Channels; ++c) {
      const float* const f = x[c] + (at >> 32);
      F4 y;
      if (span == 3) {
        y = tapsOf4<Pairs>(Straight4{f}, t, w0, w1, w2, w3, w4, w5, w6, w7);
      } else if (longer ? span == 4 : span == 2) {
        // One further on where the fraction ran over.
        const I4 k = minus4(m, under4(frac, base));
        const I4 later = longer ? under4(lanes, k) : under4(k, lanes);
        y = tapsOf4<Pairs>(Beside4{f, longer ? 1 : -1, later}, t, w0, w1, w2, w3, w4, w5, w6, w7);
      } else {
        const float* const f1 = f + shiftSpan(at, step, 1);
        const float* const f2 = f + shiftSpan(at, step, 2);
        const float* const f3 = f + span;
        F4 t0 = load4(f), t1 = load4(f1), t2 = load4(f2), t3 = load4(f3);
        F4 t4 = load4(f + 4), t5 = load4(f1 + 4), t6 = load4(f2 + 4), t7 = load4(f3 + 4);
        across4(t0, t1, t2, t3);
        across4(t4, t5, t6, t7);
        const F4 all[8] = {t0, t1, t2, t3, t4, t5, t6, t7};
        y = tapsOf4<Pairs>([&all](int i) { return all[i]; }, t, w0, w1, w2, w3, w4, w5, w6, w7);
      }
      store4(sum[c] + j, add4(load4(sum[c] + j), mul4(y, envv)));
    }
  }
}
#endif


// ---------------------------------------------------------------- values as they are stored

// Where value `i` of a sample lies; of a packed twenty-bit one, for an even `i`.
template <typename T>
inline const T* placeOf(const T* data, int64_t i) {
  return data + i;
}
inline const Pcm20* placeOf(const Pcm20* data, int64_t i) { return data + i / 2 * 5; }

#if defined(MP_SIMD_X86)
MP_AVX2 inline __m256 plain8(const float* p) { return _mm256_loadu_ps(p); }
MP_AVX2 inline __m256 plain8(const int16_t* p) {
  return _mm256_cvtepi32_ps(_mm256_cvtepi16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p))));
}
MP_AVX2 inline __m256 plain8(const Pcm24* p) { return widen24x8(p); }
// Eight packed twenty-bit counts are twenty bytes: each one's three bytes go to
// the top of its lane, those that start on a whole byte four bits further up.
MP_AVX2 inline __m256 plain8(const Pcm20* p) {
  const __m256i v = _mm256_set_m128i(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + 10)),
                                     _mm_loadu_si128(reinterpret_cast<const __m128i*>(p)));
  const __m256i pick = _mm256_setr_epi8(-1, 0, 1, 2, -1, 2, 3, 4, -1, 5, 6, 7, -1, 7, 8, 9,
                                        -1, 0, 1, 2, -1, 2, 3, 4, -1, 5, 6, 7, -1, 7, 8, 9);
  const __m256i up = _mm256_setr_epi32(4, 0, 4, 0, 4, 0, 4, 0);
  return _mm256_cvtepi32_ps(_mm256_srai_epi32(_mm256_sllv_epi32(_mm256_shuffle_epi8(v, pick), up), 12));
}
template <typename T>
MP_AVX2 int plainAvx2(const T* data, int64_t first, int count, float level, float* sum) {
  const __m256 l = _mm256_set1_ps(level);
  int i = 0;
  for (; i + 16 <= count; i += 16) {
    const __m256 a = _mm256_mul_ps(plain8(placeOf(data, first + i)), l);
    const __m256 b = _mm256_mul_ps(plain8(placeOf(data, first + i + 8)), l);
    _mm256_storeu_ps(sum + i, _mm256_add_ps(_mm256_loadu_ps(sum + i), a));
    _mm256_storeu_ps(sum + i + 8, _mm256_add_ps(_mm256_loadu_ps(sum + i + 8), b));
  }
  return i;
}
inline __m128 plain4(const float* p) { return _mm_loadu_ps(p); }
inline __m128 plain4(const int16_t* p) {
  const __m128i v = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(p));
  return _mm_cvtepi32_ps(_mm_srai_epi32(_mm_unpacklo_epi16(v, v), 16));
}
inline __m128 plain4(const Pcm24* p) { return _mm_cvtepi32_ps(widen24(p)); }
inline __m128 plain4(const Pcm20* p) {
  return _mm_cvtepi32_ps(_mm_setr_epi32(pcm20At(p, 0), pcm20At(p, 1), pcm20At(p, 2), pcm20At(p, 3)));
}
// Four counts of three bytes, or of two and a half, put in their places by one
// shuffle: every processor since 2006 has it.
MP_SSSE3 inline __m128 shuffled4(const Pcm24* p) {
  const __m128i pick = _mm_setr_epi8(-1, 0, 1, 2, -1, 3, 4, 5, -1, 6, 7, 8, -1, 9, 10, 11);
  const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
  return _mm_cvtepi32_ps(_mm_srai_epi32(_mm_shuffle_epi8(v, pick), 8));
}
MP_SSSE3 inline __m128 shuffled4(const Pcm20* p) {
  const __m128i pick = _mm_setr_epi8(-1, 0, 1, 2, -1, 2, 3, 4, -1, 5, 6, 7, -1, 7, 8, 9);
  const __m128i even = _mm_setr_epi32(-1, 0, -1, 0);
  const __m128i v = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p)), pick);
  const __m128i up = _mm_or_si128(_mm_and_si128(even, _mm_slli_epi32(v, 4)), _mm_andnot_si128(even, v));
  return _mm_cvtepi32_ps(_mm_srai_epi32(up, 12));
}
template <typename T>
MP_SSSE3 int plainSsse3(const T* data, int64_t first, int count, float level, float* sum) {
  const __m128 l = _mm_set1_ps(level);
  int i = 0;
  for (; i + 8 <= count; i += 8) {
    const __m128 a = _mm_mul_ps(shuffled4(placeOf(data, first + i)), l);
    const __m128 b = _mm_mul_ps(shuffled4(placeOf(data, first + i + 4)), l);
    _mm_storeu_ps(sum + i, _mm_add_ps(_mm_loadu_ps(sum + i), a));
    _mm_storeu_ps(sum + i + 4, _mm_add_ps(_mm_loadu_ps(sum + i + 4), b));
  }
  return i;
}
template <typename T>
int plainSse2(const T* data, int64_t first, int count, float level, float* sum) {
  if constexpr (std::is_same_v<T, Pcm24> || std::is_same_v<T, Pcm20>)
    if (ssse3Unity()) return plainSsse3(data, first, count, level, sum);
  const __m128 l = _mm_set1_ps(level);
  int i = 0;
  for (; i + 4 <= count; i += 4)
    _mm_storeu_ps(sum + i, _mm_add_ps(_mm_loadu_ps(sum + i), _mm_mul_ps(plain4(placeOf(data, first + i)), l)));
  return i;
}
#endif
#if defined(MP_SIMD_NEON)
inline float32x4_t plain4(const float* p) { return vld1q_f32(p); }
inline float32x4_t plain4(const int16_t* p) { return vcvtq_f32_s32(vmovl_s16(vld1_s16(p))); }
inline float32x4_t plain4(const Pcm24* p) { return vcvtq_f32_s32(widen24(p)); }
inline float32x4_t plain4(const Pcm20* p) {
  static const uint8_t kPick[16] = {255, 0, 1, 2, 255, 2, 3, 4, 255, 5, 6, 7, 255, 7, 8, 9};
  static const int32_t kUp[4] = {4, 0, 4, 0};
  const uint8x16_t v = vld1q_u8(reinterpret_cast<const uint8_t*>(p));
#if defined(__aarch64__)
  const uint8x16_t w = vqtbl1q_u8(v, vld1q_u8(kPick));
#else
  const uint8x8x2_t t = {{vget_low_u8(v), vget_high_u8(v)}};
  const uint8x16_t w = vcombine_u8(vtbl2_u8(t, vld1_u8(kPick)), vtbl2_u8(t, vld1_u8(kPick + 8)));
#endif
  return vcvtq_f32_s32(vshrq_n_s32(vshlq_s32(vreinterpretq_s32_u8(w), vld1q_s32(kUp)), 12));
}
template <typename T>
int plainNeon(const T* data, int64_t first, int count, float level, float* sum) {
  const float32x4_t l = vdupq_n_f32(level);
  int i = 0;
  for (; i + 8 <= count; i += 8) {
    const float32x4_t a = vmulq_f32(plain4(placeOf(data, first + i)), l);
    const float32x4_t b = vmulq_f32(plain4(placeOf(data, first + i + 4)), l);
    vst1q_f32(sum + i, vaddq_f32(vld1q_f32(sum + i), a));
    vst1q_f32(sum + i + 4, vaddq_f32(vld1q_f32(sum + i + 4), b));
  }
  return i;
}
#endif

template <typename T>
void plain(Isa isa, const T* data, int64_t first, int count, float level, float* sum) {
  // Two twenty-bit counts share a byte: from an even one on.
  if (std::is_same_v<T, Pcm20> && (first & 1) != 0 && count > 0) {
    *sum++ += valueAt(data, first++) * level;
    --count;
  }
  int i = 0;
#if defined(MP_SIMD_X86)
  if (isa == Isa::Avx2) i = plainAvx2(data, first, count, level, sum);
  else if (isa == Isa::Sse2) i = plainSse2(data, first, count, level, sum);
#elif defined(MP_SIMD_NEON)
  if (isa == Isa::Neon) i = plainNeon(data, first, count, level, sum);
#endif
  (void)isa;
  for (; i < count; ++i) sum[i] += valueAt(data, first + i) * level;
}

}  // namespace

Isa detect() {
  const char* forced = std::getenv("MASTERPIECE_SIMD");
  if (forced != nullptr && forced[0] == '0') return Isa::None;
#if defined(MP_SIMD_X86)
#if defined(__APPLE__)
  // The Intel build on an Apple Silicon Mac runs under Rosetta, which does
  // not normally report AVX2 -- but has been seen to fault on it when it
  // does. SSE2 there, whatever the CPU check says: Rosetta translates SSE.
  int translated = 0;
  size_t size = sizeof(translated);
  if (sysctlbyname("sysctl.proc_translated", &translated, &size, nullptr, 0) == 0 &&
      translated == 1)
    return Isa::Sse2;
#endif
  return avx2Present() ? Isa::Avx2 : Isa::Sse2;
#elif defined(MP_SIMD_NEON)
  return Isa::Neon;
#else
  return Isa::None;
#endif
}

#if defined(MP_SIMD_X86)
MP_AVX2 int fillLevelsAvx2(float base, float depth, float phase, float step, int first, int n, float scale, float* to) {
  const __m256 one = _mm256_set1_ps(1.0f), none = _mm256_setzero_ps(), b = _mm256_set1_ps(base), d = _mm256_set1_ps(depth);
  const __m256 p = _mm256_set1_ps(phase), s = _mm256_set1_ps(step), c = _mm256_set1_ps(scale);
  __m256i at = _mm256_add_epi32(_mm256_set1_epi32(first), _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7));
  int k = 0;
  for (; k + 8 <= n; k += 8, at = _mm256_add_epi32(at, _mm256_set1_epi32(8))) {
    const __m256 e = _mm256_add_ps(one, _mm256_mul_ps(d, _mm256_add_ps(p, _mm256_mul_ps(_mm256_cvtepi32_ps(at), s))));
    // The larger of nothing and the level, and the level where they are equal.
    _mm256_storeu_ps(to + k, _mm256_mul_ps(_mm256_mul_ps(b, _mm256_max_ps(none, e)), c));
  }
  _mm256_zeroupper();
  return k;
}
#endif

void fillLevels(Isa isa, float base, float depth, float phase, float step, int first, int n, float scale, float* to) {
  int k = 0;
#if defined(MP_SIMD_X86)
  if (isa == Isa::Avx2) k = fillLevelsAvx2(base, depth, phase, step, first, n, scale, to);
#else
  (void)isa;
#endif
  for (; k < n; ++k) {
    const float e = 1.0f + depth * (phase + static_cast<float>(first + k) * step);
    to[k] = base * (e < 0.0f ? 0.0f : e) * scale;
  }
}

bool avxPresent() {
  const Isa isa = detect();
  if (isa != Isa::Sse2) return isa == Isa::Avx2;
#if defined(MP_SIMD_X86) && !defined(__APPLE__)
#if defined(_MSC_VER) && !defined(__clang__)
  int r[4];
  __cpuid(r, 1);
  if ((r[2] & (1 << 27)) == 0 || (r[2] & (1 << 28)) == 0) return false;
  return (_xgetbv(0) & 6) == 6;  // the system saves the AVX registers
#else
  __builtin_cpu_init();
  return __builtin_cpu_supports("avx");
#endif
#else
  return false;
#endif
}

std::vector<Isa> available() {
  std::vector<Isa> out;
#if defined(MP_SIMD_X86)
  out.push_back(Isa::Sse2);
  if (avx2Present()) out.push_back(Isa::Avx2);
#elif defined(MP_SIMD_NEON)
  out.push_back(Isa::Neon);
#endif
  return out;
}

const char* isaName(Isa isa) {
  switch (isa) {
    case Isa::Avx2: return "AVX2";
    case Isa::Sse2: return "SSE2";
    case Isa::Neon: return "NEON";
    case Isa::None: break;
  }
  return "none";
}

bool runSupports(Isa isa, int bufChannels) {
  if (bufChannels < 1) return false;
  if (isa == Isa::Avx2) return true;
  if (isa == Isa::Sse2) return bufChannels <= 2;
  if (isa == Isa::Neon) return bufChannels <= 2;
  return false;
}

void addPlain(Isa isa, const float* data, int64_t first, int count, float level, float* sum) {
  plain(isa, data, first, count, level, sum);
}
void addPlain(Isa isa, const int16_t* data, int64_t first, int count, float level, float* sum) {
  plain(isa, data, first, count, level, sum);
}
void addPlain(Isa isa, const Pcm24* data, int64_t first, int count, float level, float* sum) {
  plain(isa, data, first, count, level, sum);
}
void addPlain(Isa isa, const Pcm20* data, int64_t first, int count, float level, float* sum) {
  plain(isa, data, first, count, level, sum);
}

#if defined(MP_SIMD_X86)
MP_AVX2 int addTwoAvx2(const float* x, int count, float tilt, float* sum, float* tilted) {
  const __m256 by = _mm256_set1_ps(tilt);
  int i = 0;
  for (; i + 8 <= count; i += 8) {
    const __m256 v = _mm256_loadu_ps(x + i);
    _mm256_storeu_ps(sum + i, _mm256_add_ps(_mm256_loadu_ps(sum + i), v));
    _mm256_storeu_ps(tilted + i, _mm256_add_ps(_mm256_loadu_ps(tilted + i), _mm256_mul_ps(v, by)));
  }
  _mm256_zeroupper();
  return i;
}
#endif

void addTwo(Isa isa, const float* x, int count, float tilt, float* sum, float* tilted) {
  int i = 0;
#if defined(MP_SIMD_X86)
  if (isa == Isa::Avx2) i = addTwoAvx2(x, count, tilt, sum, tilted);
#else
  (void)isa;
#endif
  for (; i < count; ++i) {
    sum[i] += x[i];
    tilted[i] += x[i] * tilt;
  }
}

void holdFloats(Isa isa, const float* data, int channels, int64_t first, int count, float* l, float* r) {
  hold(isa, data, channels, first, count, l, r);
}
void holdFloats(Isa isa, const int16_t* data, int channels, int64_t first, int count, float* l, float* r) {
  hold(isa, data, channels, first, count, l, r);
}
void holdFloats(Isa isa, const Pcm24* data, int channels, int64_t first, int count, float* l, float* r) {
  hold(isa, data, channels, first, count, l, r);
}
void holdFloats(Isa isa, const Pcm20* data, int channels, int64_t first, int count, float* l, float* r) {
  hold(isa, data, channels, first, count, l, r);
}

void addShifted(Isa isa, const float* const* x, int channels, uint64_t at, uint64_t step, int count, float level,
                float* const* sum, Taps taps) {
#if defined(MP_SIMD_X86) || defined(MP_SIMD_NEON)
  if (isa != Isa::None) {
    using Kernel = void (*)(const float* const*, uint64_t, uint64_t, int, float, float* const*);
    const bool mono = channels == 1, eight = taps == Taps::Eight;
    Kernel go = mono ? (eight ? shifted4<1, 4> : shifted4<1, 2>) : (eight ? shifted4<2, 4> : shifted4<2, 2>);
    int lanes = 4;
#if defined(MP_SIMD_X86)
    if (isa == Isa::Avx2) {
      go = mono ? (eight ? shiftedAvx2<1, 4> : shiftedAvx2<1, 2>) : (eight ? shiftedAvx2<2, 4> : shiftedAvx2<2, 2>);
      lanes = 8;
    }
#endif
    const int whole = count / lanes * lanes;
    go(x, at, step, whole, level, sum);
    if (whole < count) {
      // The rest: a group of its own, of which the first frames count. Added to
      // the sums as the others are, so a frame comes out the same to the bit
      // wherever the run was cut.
      float last[2][8] = {};
      float* const into[2] = {last[0], last[1]};
      for (int c = 0; c < channels; ++c) std::copy(sum[c] + whole, sum[c] + count, last[c]);
      go(x, at + static_cast<uint64_t>(whole) * step, step, lanes, level, into);
      for (int c = 0; c < channels; ++c) std::copy(last[c], last[c] + (count - whole), sum[c] + whole);
    }
    return;
  }
#endif
  (void)isa;
  shiftedScalar(x, channels, at, step, count, level, sum, taps);
}

double renderRun(Isa isa, const float* data, int bufChannels, double cursor, double ratio,
                 float env, float* const* out, int numChannels, int start, int frames,
                 int64_t base, Taps taps) {
  return run(isa, data, bufChannels, cursor, ratio, env, out, numChannels, start, frames,
             PerFrame{nullptr, nullptr, 0.0, taps}, base);
}
double renderRun(Isa isa, const int16_t* data, int bufChannels, double cursor, double ratio,
                 float env, float* const* out, int numChannels, int start, int frames,
                 int64_t base, Taps taps) {
  return run(isa, data, bufChannels, cursor, ratio, env, out, numChannels, start, frames,
             PerFrame{nullptr, nullptr, 0.0, taps}, base);
}
double renderRun(Isa isa, const Pcm24* data, int bufChannels, double cursor, double ratio,
                 float env, float* const* out, int numChannels, int start, int frames,
                 int64_t base, Taps taps) {
  return run(isa, data, bufChannels, cursor, ratio, env, out, numChannels, start, frames,
             PerFrame{nullptr, nullptr, 0.0, taps}, base);
}
double renderRun(Isa isa, const Pcm20* data, int bufChannels, double cursor, double ratio,
                 float env, float* const* out, int numChannels, int start, int frames,
                 int64_t base, Taps taps) {
  return runPcm20(isa, data, bufChannels, cursor, ratio, env, out, numChannels, start, frames,
                  PerFrame{nullptr, nullptr, 0.0, taps}, base);
}

double renderRunLevels(Isa isa, const float* data, int bufChannels, double cursor, double ratio,
                       const float* envs, float* const* out, int numChannels, int start,
                       int frames, int64_t base, Taps taps) {
  return run(isa, data, bufChannels, cursor, ratio, 0.0f, out, numChannels, start, frames,
             PerFrame{nullptr, envs, 0.0, taps}, base);
}
double renderRunLevels(Isa isa, const int16_t* data, int bufChannels, double cursor, double ratio,
                       const float* envs, float* const* out, int numChannels, int start,
                       int frames, int64_t base, Taps taps) {
  return run(isa, data, bufChannels, cursor, ratio, 0.0f, out, numChannels, start, frames,
             PerFrame{nullptr, envs, 0.0, taps}, base);
}
double renderRunLevels(Isa isa, const Pcm24* data, int bufChannels, double cursor, double ratio,
                       const float* envs, float* const* out, int numChannels, int start,
                       int frames, int64_t base, Taps taps) {
  return run(isa, data, bufChannels, cursor, ratio, 0.0f, out, numChannels, start, frames,
             PerFrame{nullptr, envs, 0.0, taps}, base);
}
double renderRunLevels(Isa isa, const Pcm20* data, int bufChannels, double cursor, double ratio,
                       const float* envs, float* const* out, int numChannels, int start,
                       int frames, int64_t base, Taps taps) {
  return runPcm20(isa, data, bufChannels, cursor, ratio, 0.0f, out, numChannels, start, frames,
                  PerFrame{nullptr, envs, 0.0, taps}, base);
}

double renderRunSweep(Isa isa, const float* data, int bufChannels, double cursor, double ratio,
                      double grow, const float* envs, float* const* out, int numChannels, int start,
                      int frames, int64_t base, Taps taps) {
  return run(isa, data, bufChannels, cursor, ratio, 0.0f, out, numChannels, start, frames,
             PerFrame{nullptr, envs, grow, taps}, base);
}
double renderRunSweep(Isa isa, const int16_t* data, int bufChannels, double cursor, double ratio,
                      double grow, const float* envs, float* const* out, int numChannels, int start,
                      int frames, int64_t base, Taps taps) {
  return run(isa, data, bufChannels, cursor, ratio, 0.0f, out, numChannels, start, frames,
             PerFrame{nullptr, envs, grow, taps}, base);
}
double renderRunSweep(Isa isa, const Pcm24* data, int bufChannels, double cursor, double ratio,
                      double grow, const float* envs, float* const* out, int numChannels, int start,
                      int frames, int64_t base, Taps taps) {
  return run(isa, data, bufChannels, cursor, ratio, 0.0f, out, numChannels, start, frames,
             PerFrame{nullptr, envs, grow, taps}, base);
}
double renderRunSweep(Isa isa, const Pcm20* data, int bufChannels, double cursor, double ratio,
                      double grow, const float* envs, float* const* out, int numChannels, int start,
                      int frames, int64_t base, Taps taps) {
  return runPcm20(isa, data, bufChannels, cursor, ratio, 0.0f, out, numChannels, start, frames,
             PerFrame{nullptr, envs, grow, taps}, base);
}

double renderRunPerFrame(Isa isa, const float* data, int bufChannels, double cursor,
                         const double* ratios, const float* envs, float* const* out,
                         int numChannels, int start, int frames, int64_t base, Taps taps) {
  return run(isa, data, bufChannels, cursor, 0.0, 0.0f, out, numChannels, start, frames,
             PerFrame{ratios, envs, 0.0, taps}, base);
}
double renderRunPerFrame(Isa isa, const int16_t* data, int bufChannels, double cursor,
                         const double* ratios, const float* envs, float* const* out,
                         int numChannels, int start, int frames, int64_t base, Taps taps) {
  return run(isa, data, bufChannels, cursor, 0.0, 0.0f, out, numChannels, start, frames,
             PerFrame{ratios, envs, 0.0, taps}, base);
}
double renderRunPerFrame(Isa isa, const Pcm24* data, int bufChannels, double cursor,
                         const double* ratios, const float* envs, float* const* out,
                         int numChannels, int start, int frames, int64_t base, Taps taps) {
  return run(isa, data, bufChannels, cursor, 0.0, 0.0f, out, numChannels, start, frames,
             PerFrame{ratios, envs, 0.0, taps}, base);
}
double renderRunPerFrame(Isa isa, const Pcm20* data, int bufChannels, double cursor,
                         const double* ratios, const float* envs, float* const* out,
                         int numChannels, int start, int frames, int64_t base, Taps taps) {
  return runPcm20(isa, data, bufChannels, cursor, 0.0, 0.0f, out, numChannels, start, frames,
                  PerFrame{ratios, envs, 0.0, taps}, base);
}

}  // namespace mp::simd
