// SPDX-License-Identifier: GPL-3.0-only
#include "ReleaseAlign.h"

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define MP_ALIGN_SSE2 1
#elif defined(__ARM_NEON) || defined(__ARM_NEON__) || defined(_M_ARM64)
#include <arm_neon.h>
#define MP_ALIGN_NEON 1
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

}  // namespace

void bins(const float* a, const float* r, int n, double step, Bins& attack, Bins& release) {
  // The fundamental's phasor at four reads in a row, and what turns it by four.
  float c0[4], s0[4];
  for (int i = 0; i < 4; ++i) {
    c0[i] = static_cast<float>(std::cos(step * i));
    s0[i] = static_cast<float>(std::sin(step * i));
  }
  const F4 cs = all(static_cast<float>(std::cos(4.0 * step))), sn = all(static_cast<float>(std::sin(4.0 * step)));
  const F4 zero = all(0.0f);
  F4 c1 = load(c0), s1 = load(s0);
  F4 aRe[kHarmonics] = {zero, zero, zero}, aIm[kHarmonics] = {zero, zero, zero};
  F4 rRe[kHarmonics] = {zero, zero, zero}, rIm[kHarmonics] = {zero, zero, zero};
  F4 aE = zero, rE = zero;
  for (int k = 0; k < n; k += 4) {
    const F4 x = loadUpTo(a, k, n), y = loadUpTo(r, k, n);
    aE = add(aE, mul(x, x));
    rE = add(rE, mul(y, y));
    F4 c = c1, s = s1;  // harmonic h's phasor, as a power of the fundamental's
    for (int h = 0; h < kHarmonics; ++h) {
      aRe[h] = add(aRe[h], mul(x, c));
      aIm[h] = sub(aIm[h], mul(x, s));
      rRe[h] = add(rRe[h], mul(y, c));
      rIm[h] = sub(rIm[h], mul(y, s));
      const F4 next = sub(mul(c, c1), mul(s, s1));
      s = add(mul(c, s1), mul(s, c1));
      c = next;
    }
    const F4 next = sub(mul(c1, cs), mul(s1, sn));
    s1 = add(mul(c1, sn), mul(s1, cs));
    c1 = next;
  }
  for (int h = 0; h < kHarmonics; ++h) {
    attack.re[h] = total(aRe[h]);
    attack.im[h] = total(aIm[h]);
    release.re[h] = total(rRe[h]);
    release.im[h] = total(rIm[h]);
  }
  attack.energy = total(aE);
  release.energy = total(rE);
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
