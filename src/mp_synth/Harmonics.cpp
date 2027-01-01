#include "PipeVoice.h"

#include "../mp_sampler/SimdRun.h"

#include <cmath>

#if defined(_M_X64) || defined(__x86_64__)
#define MPS_X86 1
#include <immintrin.h>
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#define MPS_AVX2
#else
#define MPS_AVX2 __attribute__((target("avx2,fma")))
#endif
#elif defined(__ARM_NEON) || defined(__ARM_NEON__)
#define MPS_NEON 1
#include <arm_neon.h>
#endif

namespace mp::synth {
namespace {

// ------------------------------------------------ plain code, for comparison
namespace plain {
struct V {
  float v[8];
};
inline V vload(const float* p) {
  V a;
  for (int i = 0; i < 8; ++i) a.v[i] = p[i];
  return a;
}
inline void vstore(float* p, const V& a) {
  for (int i = 0; i < 8; ++i) p[i] = a.v[i];
}
inline V vset(float x) {
  V a;
  for (float& f : a.v) f = x;
  return a;
}
inline V vadd(const V& a, const V& b) {
  V r;
  for (int i = 0; i < 8; ++i) r.v[i] = a.v[i] + b.v[i];
  return r;
}
inline V vmul(const V& a, const V& b) {
  V r;
  for (int i = 0; i < 8; ++i) r.v[i] = a.v[i] * b.v[i];
  return r;
}
inline V vmad(const V& a, const V& b, const V& c) {
  V r;
  for (int i = 0; i < 8; ++i) r.v[i] = a.v[i] * b.v[i] + c.v[i];
  return r;
}
inline V vmsb(const V& a, const V& b, const V& c) {
  V r;
  for (int i = 0; i < 8; ++i) r.v[i] = a.v[i] * b.v[i] - c.v[i];
  return r;
}
#define MPS_FN static
#define MPS_NAME harmonics
#include "Harmonics.inl"
#undef MPS_FN
#undef MPS_NAME
}  // namespace plain

#if defined(MPS_X86)
// ------------------------------------------------------------ AVX2 with FMA
namespace avx2 {
using V = __m256;
#define vload(p) _mm256_loadu_ps(p)
#define vstore(p, a) _mm256_storeu_ps(p, a)
#define vset(x) _mm256_set1_ps(x)
#define vadd(a, b) _mm256_add_ps(a, b)
#define vmul(a, b) _mm256_mul_ps(a, b)
#define vmad(a, b, c) _mm256_fmadd_ps(a, b, c)
#define vmsb(a, b, c) _mm256_fmsub_ps(a, b, c)
#define MPS_FN static MPS_AVX2
#define MPS_NAME harmonics
#include "Harmonics.inl"
#undef MPS_FN
#undef MPS_NAME
#undef vload
#undef vstore
#undef vset
#undef vadd
#undef vmul
#undef vmad
#undef vmsb
}  // namespace avx2

bool fmaPresent() {
#if defined(_MSC_VER) && !defined(__clang__)
  int r[4] = {};
  __cpuid(r, 1);
  return (r[2] & (1 << 12)) != 0;
#else
  return __builtin_cpu_supports("fma") != 0;
#endif
}

// ------------------------------- SSE2, which every x86-64 processor has
namespace sse2 {
struct V {
  __m128 a, b;
};
inline V vload(const float* p) { return {_mm_loadu_ps(p), _mm_loadu_ps(p + 4)}; }
inline void vstore(float* p, const V& x) {
  _mm_storeu_ps(p, x.a);
  _mm_storeu_ps(p + 4, x.b);
}
inline V vset(float x) { return {_mm_set1_ps(x), _mm_set1_ps(x)}; }
inline V vadd(const V& x, const V& y) { return {_mm_add_ps(x.a, y.a), _mm_add_ps(x.b, y.b)}; }
inline V vmul(const V& x, const V& y) { return {_mm_mul_ps(x.a, y.a), _mm_mul_ps(x.b, y.b)}; }
inline V vmad(const V& x, const V& y, const V& z) {
  return {_mm_add_ps(_mm_mul_ps(x.a, y.a), z.a), _mm_add_ps(_mm_mul_ps(x.b, y.b), z.b)};
}
inline V vmsb(const V& x, const V& y, const V& z) {
  return {_mm_sub_ps(_mm_mul_ps(x.a, y.a), z.a), _mm_sub_ps(_mm_mul_ps(x.b, y.b), z.b)};
}
#define MPS_FN static
#define MPS_NAME harmonics
#include "Harmonics.inl"
#undef MPS_FN
#undef MPS_NAME
}  // namespace sse2
#endif

#if defined(MPS_NEON)
namespace neon {
struct V {
  float32x4_t a, b;
};
inline V vload(const float* p) { return {vld1q_f32(p), vld1q_f32(p + 4)}; }
inline void vstore(float* p, const V& x) {
  vst1q_f32(p, x.a);
  vst1q_f32(p + 4, x.b);
}
inline V vset(float x) { return {vdupq_n_f32(x), vdupq_n_f32(x)}; }
inline V vadd(const V& x, const V& y) { return {vaddq_f32(x.a, y.a), vaddq_f32(x.b, y.b)}; }
inline V vmul(const V& x, const V& y) { return {vmulq_f32(x.a, y.a), vmulq_f32(x.b, y.b)}; }
#if defined(__aarch64__) || defined(_M_ARM64)
inline V vmad(const V& x, const V& y, const V& z) { return {vfmaq_f32(z.a, x.a, y.a), vfmaq_f32(z.b, x.b, y.b)}; }
inline V vmsb(const V& x, const V& y, const V& z) {
  return {vnegq_f32(vfmsq_f32(z.a, x.a, y.a)), vnegq_f32(vfmsq_f32(z.b, x.b, y.b))};
}
#else
inline V vmad(const V& x, const V& y, const V& z) { return {vmlaq_f32(z.a, x.a, y.a), vmlaq_f32(z.b, x.b, y.b)}; }
inline V vmsb(const V& x, const V& y, const V& z) {
  return {vsubq_f32(vmulq_f32(x.a, y.a), z.a), vsubq_f32(vmulq_f32(x.b, y.b), z.b)};
}
#endif
#define MPS_FN static
#define MPS_NAME harmonics
#include "Harmonics.inl"
#undef MPS_FN
#undef MPS_NAME
}  // namespace neon
#endif

using Harmonics = void (*)(float*, const float*, const float*, const float*, int, const float*, const float*);

Harmonics widest() {
#if defined(MPS_X86)
  if (simd::detect() == simd::Isa::Avx2 && fmaPresent()) return avx2::harmonics;
  if (simd::detect() == simd::Isa::Sse2 || simd::detect() == simd::Isa::Avx2) return sse2::harmonics;
#elif defined(MPS_NEON)
  if (simd::detect() == simd::Isa::Neon) return neon::harmonics;
#endif
  return plain::harmonics;
}

}  // namespace

void addHarmonics(float* out, const float* from, const float* to, const float* c8, int top, double phase,
                  const float* rotRe, const float* rotIm, int instructions) {
  static const Harmonics best = widest();
  // The fundamental's first sixteen frames, at its phase.
  const double w = 6.283185307179586 * phase;
  const auto c = static_cast<float>(std::cos(w)), s = static_cast<float>(std::sin(w));
  alignas(32) float re[16], im[16];
  for (int j = 0; j < 16; ++j) {
    re[j] = rotRe[j] * c - rotIm[j] * s;
    im[j] = rotRe[j] * s + rotIm[j] * c;
  }
#if defined(MPS_X86)
  if (instructions == 2) {  // for the tests: the narrower of the two
    sse2::harmonics(out, from, to, c8, top, re, im);
    return;
  }
#endif
  (instructions == 0 ? plain::harmonics : best)(out, from, to, c8, top, re, im);
}

}  // namespace mp::synth
