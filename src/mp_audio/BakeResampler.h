#pragma once
// Resampling done once, at load, where nobody is listening: a 64-tap windowed
// sinc, against the four taps a voice can afford while it plays. A sample
// stored at the pitch and the rate it will sound at is then played with no
// interpolation at all.
//
// The positions follow a time map: a knot for every position that has to stay
// a whole frame -- a loop's start and end, the release marker -- each put on a
// whole output frame, the frames between spread evenly. A loop keeps its seam:
// the frame at its start and the frame at its end are the frames the file had
// there. Between two knots the step differs from the one asked for by under
// one frame in the stretch.
//
// JUCE-free.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "../mp_sampler/SimdRun.h"

#if defined(_M_X64) || defined(__x86_64__)
#define MP_BAKE_X86 1
#include <immintrin.h>
#if defined(_MSC_VER) && !defined(__clang__)
#define MP_BAKE_AVX
#else
#define MP_BAKE_AVX __attribute__((target("avx")))
#endif
#elif defined(__aarch64__)
#define MP_BAKE_NEON 1
#include <arm_neon.h>
#endif

namespace mp {

class BakeResampler {
 public:
  static constexpr int kTaps = 64;
  static constexpr int kPhases = 1024;

  struct Knot {
    double in = 0.0;   // a position in the source
    int64_t out = 0;   // the output frame it lands on
  };

  // The knots for `frames` source frames at `step` source frames an output
  // frame, the positions in `keep` each on a whole output frame. Sorted, the
  // first at 0 and the last at the end; `outFrames` is the output's length.
  static std::vector<Knot> knots(int64_t frames, double step, std::vector<int64_t> keep,
                                 int64_t& outFrames) {
    std::sort(keep.begin(), keep.end());
    keep.erase(std::unique(keep.begin(), keep.end()), keep.end());
    std::vector<Knot> k;
    k.push_back({0.0, 0});
    for (int64_t pos : keep) {
      if (pos <= 0 || pos >= frames) continue;
      const int64_t out = std::max<int64_t>(k.back().out + 1, std::llround(static_cast<double>(pos) / step));
      k.push_back({static_cast<double>(pos), out});
    }
    outFrames = std::max<int64_t>(k.back().out + 1,
                                  static_cast<int64_t>(std::floor(static_cast<double>(frames) / step)));
    k.push_back({static_cast<double>(frames), outFrames});
    return k;
  }

  // Where a source position landed: for a marker that is a knot, its frame.
  static int64_t moved(const std::vector<Knot>& knots, int64_t pos) {
    for (const Knot& k : knots)
      if (k.in == static_cast<double>(pos)) return k.out;
    return -1;
  }

  // `step` sets the filter: above 1 the output holds less bandwidth than the
  // source and the filter stops at the output's.
  explicit BakeResampler(double step) {
    const double cutoff = step > 1.0 ? 1.0 / step : 1.0;
    // Both tables on a cache line's start: a row is four lines, and no load of
    // eight weights lies across two.
    rows_.resize(static_cast<size_t>(2 * kPhases + 1) * kTaps + 16);
    float* const table = lineStart(rows_.data());
    float* const delta = table + static_cast<size_t>(kPhases + 1) * kTaps;
    table_ = table;
    delta_ = delta;
    // The window is the same for every sample: worked out once for all of
    // them. Each sample's own part, the sinc at its cutoff, steps along a
    // phase's taps by a fixed angle, so a rotation gives each sine from the
    // last: a set of thirty thousand samples no longer pays sixty-five
    // thousand window sums a sample at load.
    const std::vector<double>& window = windowTable();
    const int half = kTaps / 2;
    const double turn = 3.141592653589793 * cutoff;
    const double cosTurn = std::cos(turn), sinTurn = std::sin(turn);
    for (int ph = 0; ph <= kPhases; ++ph) {
      const double t = static_cast<double>(ph) / kPhases;
      double sum = 0.0;
      const double a0 = (static_cast<double>(-(half - 1)) - t) * turn;
      double sa = std::sin(a0), ca = std::cos(a0);
      for (int k = 0; k < kTaps; ++k) {
        const double d = static_cast<double>(k - (half - 1)) - t;
        const double a = d * turn;
        const double s = std::fabs(a) < 1.0e-12 ? 1.0 : sa / a;
        const double w = cutoff * s * window[static_cast<size_t>(ph) * kTaps + static_cast<size_t>(k)];
        table[static_cast<size_t>(ph) * kTaps + static_cast<size_t>(k)] = static_cast<float>(w);
        sum += w;
        const double next = sa * cosTurn + ca * sinTurn;
        ca = ca * cosTurn - sa * sinTurn;
        sa = next;
      }
      // Unity at zero frequency for every phase: a level that held in the
      // file holds in the output.
      for (int k = 0; k < kTaps; ++k)
        table[static_cast<size_t>(ph) * kTaps + static_cast<size_t>(k)] /= static_cast<float>(sum);
    }
    // The step from each phase's weights to the next phase's, for the
    // interpolation between the two: the difference a tap takes is worked out
    // once, here, with the same subtraction.
    for (size_t i = 0; i < static_cast<size_t>(kPhases) * kTaps; ++i) delta[i] = table[i + kTaps] - table[i];
  }
  BakeResampler(const BakeResampler&) = delete;
  BakeResampler& operator=(const BakeResampler&) = delete;

  // One channel: `in` holds `frames` source frames, `out` takes the output
  // frames of the knots' span. Past either end the source reads as silence.
  void process(const float* in, int64_t frames, const std::vector<Knot>& knots, float* out,
               bool allowVector = true) const {
    process(&in, 1, frames, knots, &out, allowVector);
  }

  // Every channel in one pass, a pointer a channel: the place and the weights
  // of an output frame are the same for all of them.
  void process(const float* const* in, int channels, int64_t frames, const std::vector<Knot>& knots,
               float* const* out, bool allowVector = true) const {
    const Path path = allowVector ? bestPath() : Path::Plain;
    for (int c = 0; c < channels; c += 2) {
      if (channels - c > 1) spans<2>(in + c, frames, knots, out + c, path);
      else spans<1>(in + c, frames, knots, out + c, path);
    }
  }

 private:
  enum class Path { Plain, Sse2, Avx, Neon };
  static Path bestPath() {
#if defined(MP_BAKE_X86)
    static const Path path = simd::detect() == simd::Isa::None ? Path::Plain : simd::avxPresent() ? Path::Avx : Path::Sse2;
    return path;
#elif defined(MP_BAKE_NEON)
    static const Path path = simd::detect() == simd::Isa::None ? Path::Plain : Path::Neon;
    return path;
#else
    return Path::Plain;
#endif
  }

  // Where a stretch of output frames lies: the first source frame under each
  // one's filter, its row of weights and how far it is on to the next row.
  // Worked out ahead of the sums. A sum that waits for its own place fills the
  // processor's queue with multiplications that cannot start, and those of the
  // frames after it find no room there.
  static constexpr int kStretch = 64;
  struct Places {
    int32_t first[kStretch], row[kStretch];
    float mix[kStretch];
  };
  static void place(double start, double step, int64_t from, int count, Places& at) {
    const auto j = static_cast<int32_t>(from);  // the buffers around this count their frames in an int
    for (int i = 0; i < count; ++i) {
      const double pos = start + static_cast<double>(j + i) * step;
      const auto base = static_cast<int32_t>(pos);  // its floor: a position is never negative
      const double frac = (pos - static_cast<double>(base)) * kPhases;
      const auto ph = static_cast<int32_t>(frac);
      at.first[i] = base - (kTaps / 2 - 1);
      at.row[i] = ph * kTaps;
      at.mix[i] = static_cast<float>(frac - static_cast<double>(ph));
    }
  }

  template <int kCh>
  void spans(const float* const* in, int64_t frames, const std::vector<Knot>& knots, float* const* out, Path path) const {
    Places at;
    for (size_t s = 0; s + 1 < knots.size(); ++s) {
      const int64_t n = knots[s + 1].out - knots[s].out;
      if (n <= 0) continue;
      const double step = (knots[s + 1].in - knots[s].in) / static_cast<double>(n);
      for (int64_t j = 0; j < n; j += kStretch) {
        const int count = static_cast<int>(std::min<int64_t>(kStretch, n - j));
        place(knots[s].in, step, j, count, at);
        float* const to[2] = {out[0] + knots[s].out + j, out[kCh - 1] + knots[s].out + j};
        // The frames whose taps all lie inside the source, and those at its ends.
        int from = 0, end = count;
        for (; from < count && at.first[from] < 0; ++from) sumsAtEnd<kCh>(in, frames, at, from, to);
        while (end > from && at.first[end - 1] + static_cast<int64_t>(kTaps) > frames) --end;
        for (int i = end; i < count; ++i) sumsAtEnd<kCh>(in, frames, at, i, to);
#if defined(MP_BAKE_X86)
        if (path == Path::Avx) sumsAvx<kCh>(in, at, from, end, to);
        else if (path == Path::Sse2) sumsSse2<kCh>(in, at, from, end, to);
        else
#elif defined(MP_BAKE_NEON)
        if (path == Path::Neon) sumsNeon<kCh>(in, at, from, end, to);
        else
#endif
          sumsPlain<kCh>(in, at, from, end, to);
      }
    }
  }

  template <int kCh>
  void sumsAtEnd(const float* const* in, int64_t frames, const Places& at, int i, float* const* to) const {
    const float* const w = table_ + at.row[i];
    const float* const d = delta_ + at.row[i];
    for (int c = 0; c < kCh; ++c) {
      float acc = 0.0f;
      for (int k = 0; k < kTaps; ++k) {
        const int64_t f = static_cast<int64_t>(at.first[i]) + k;
        if (f >= 0 && f < frames) acc += in[c][f] * (w[k] + d[k] * at.mix[i]);
      }
      to[c][i] = acc;
    }
  }

  // Eight sums side by side, added at the end: they stay in vector registers,
  // where one running sum is a chain of sixty-four dependent adds. Every path
  // makes the same operations in the same order, with no fused multiply-add on
  // x86, and returns the same bits.
  template <int kCh>
  void sumsPlain(const float* const* in, const Places& at, int i, int end, float* const* to) const {
    for (; i < end; ++i) {
      const float* const w = table_ + at.row[i];
      const float* const d = delta_ + at.row[i];
      const float mix = at.mix[i];
      for (int c = 0; c < kCh; ++c) {
        const float* const x = in[c] + at.first[i];
        float p[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        for (int k = 0; k < kTaps; k += 8)
          for (int l = 0; l < 8; ++l) p[l] += x[k + l] * (w[k + l] + d[k + l] * mix);
        to[c][i] = ((p[0] + p[4]) + (p[1] + p[5])) + ((p[2] + p[6]) + (p[3] + p[7]));
      }
    }
  }

  // The vector paths take two frames side by side: the sums of one wait on each
  // other, and the processor has room for those of the next meanwhile. The last
  // frame of an odd count is its own partner.
#if defined(MP_BAKE_X86)
  // ((p0 + p4) + (p1 + p5)) + ((p2 + p6) + (p3 + p7)) of two frames, from the
  // sums of each one's halves, into their places.
  static inline void store(__m128 a, __m128 b, float* to, bool both) {
    const __m128 lo = _mm_unpacklo_ps(a, b), hi = _mm_unpackhi_ps(a, b);
    const __m128 two = _mm_add_ps(_mm_movelh_ps(lo, hi), _mm_movehl_ps(hi, lo));
    const __m128 sum = _mm_add_ps(two, _mm_movehl_ps(two, two));
    if (both) _mm_storel_pi(reinterpret_cast<__m64*>(to), sum);
    else _mm_store_ss(to, sum);
  }

  template <int kCh>
  void sumsSse2(const float* const* in, const Places& at, int i, int end, float* const* to) const {
    for (; i < end; i += 2) {
      const int j = i + 1 < end ? i + 1 : i;
      const __m128 mA = _mm_set1_ps(at.mix[i]), mB = _mm_set1_ps(at.mix[j]);
      const float *const wA = table_ + at.row[i], *const wB = table_ + at.row[j];
      const float *const dA = delta_ + at.row[i], *const dB = delta_ + at.row[j];
      const float *const xA = in[0] + at.first[i], *const xB = in[0] + at.first[j];
      const float *const yA = in[kCh - 1] + at.first[i], *const yB = in[kCh - 1] + at.first[j];
      __m128 l0 = _mm_setzero_ps(), l1 = l0, l2 = l0, l3 = l0, r0 = l0, r1 = l0, r2 = l0, r3 = l0;
      for (int k = 0; k < kTaps; k += 8) {
        const __m128 a0 = _mm_add_ps(_mm_load_ps(wA + k), _mm_mul_ps(_mm_load_ps(dA + k), mA));
        const __m128 a1 = _mm_add_ps(_mm_load_ps(wA + k + 4), _mm_mul_ps(_mm_load_ps(dA + k + 4), mA));
        l0 = _mm_add_ps(l0, _mm_mul_ps(_mm_loadu_ps(xA + k), a0));
        l1 = _mm_add_ps(l1, _mm_mul_ps(_mm_loadu_ps(xA + k + 4), a1));
        if (kCh > 1) {
          r0 = _mm_add_ps(r0, _mm_mul_ps(_mm_loadu_ps(yA + k), a0));
          r1 = _mm_add_ps(r1, _mm_mul_ps(_mm_loadu_ps(yA + k + 4), a1));
        }
        const __m128 b0 = _mm_add_ps(_mm_load_ps(wB + k), _mm_mul_ps(_mm_load_ps(dB + k), mB));
        const __m128 b1 = _mm_add_ps(_mm_load_ps(wB + k + 4), _mm_mul_ps(_mm_load_ps(dB + k + 4), mB));
        l2 = _mm_add_ps(l2, _mm_mul_ps(_mm_loadu_ps(xB + k), b0));
        l3 = _mm_add_ps(l3, _mm_mul_ps(_mm_loadu_ps(xB + k + 4), b1));
        if (kCh > 1) {
          r2 = _mm_add_ps(r2, _mm_mul_ps(_mm_loadu_ps(yB + k), b0));
          r3 = _mm_add_ps(r3, _mm_mul_ps(_mm_loadu_ps(yB + k + 4), b1));
        }
      }
      store(_mm_add_ps(l0, l1), _mm_add_ps(l2, l3), to[0] + i, j > i);
      if (kCh > 1) store(_mm_add_ps(r0, r1), _mm_add_ps(r2, r3), to[1] + i, j > i);
    }
  }

  // The 256-bit float instructions of AVX, which processors of 2011 and 2012
  // have without AVX2.
  template <int kCh>
  MP_BAKE_AVX void sumsAvx(const float* const* in, const Places& at, int i, int end, float* const* to) const {
    for (; i < end; i += 2) {
      const int j = i + 1 < end ? i + 1 : i;
      const __m256 mA = _mm256_broadcast_ss(at.mix + i), mB = _mm256_broadcast_ss(at.mix + j);
      const float *const wA = table_ + at.row[i], *const wB = table_ + at.row[j];
      const float *const dA = delta_ + at.row[i], *const dB = delta_ + at.row[j];
      const float *const xA = in[0] + at.first[i], *const xB = in[0] + at.first[j];
      const float *const yA = in[kCh - 1] + at.first[i], *const yB = in[kCh - 1] + at.first[j];
      __m256 lA = _mm256_setzero_ps(), lB = lA, rA = lA, rB = lA;
      for (int k = 0; k < kTaps; k += 8) {
        const __m256 a = _mm256_add_ps(_mm256_load_ps(wA + k), _mm256_mul_ps(_mm256_load_ps(dA + k), mA));
        const __m256 b = _mm256_add_ps(_mm256_load_ps(wB + k), _mm256_mul_ps(_mm256_load_ps(dB + k), mB));
        lA = _mm256_add_ps(lA, _mm256_mul_ps(_mm256_loadu_ps(xA + k), a));
        lB = _mm256_add_ps(lB, _mm256_mul_ps(_mm256_loadu_ps(xB + k), b));
        if (kCh > 1) {
          rA = _mm256_add_ps(rA, _mm256_mul_ps(_mm256_loadu_ps(yA + k), a));
          rB = _mm256_add_ps(rB, _mm256_mul_ps(_mm256_loadu_ps(yB + k), b));
        }
      }
      store(_mm_add_ps(_mm256_castps256_ps128(lA), _mm256_extractf128_ps(lA, 1)),
            _mm_add_ps(_mm256_castps256_ps128(lB), _mm256_extractf128_ps(lB, 1)), to[0] + i, j > i);
      if (kCh > 1)
        store(_mm_add_ps(_mm256_castps256_ps128(rA), _mm256_extractf128_ps(rA, 1)),
              _mm_add_ps(_mm256_castps256_ps128(rB), _mm256_extractf128_ps(rB, 1)), to[1] + i, j > i);
    }
    _mm256_zeroupper();
  }
#elif defined(MP_BAKE_NEON)
  // Fused multiply-adds, as compilers make of the plain loop on this processor.
  template <int kCh>
  void sumsNeon(const float* const* in, const Places& at, int i, int end, float* const* to) const {
    const auto endSum = [](float32x4_t lo, float32x4_t hi) {
      const float32x4_t s = vaddq_f32(lo, hi);
      return (vgetq_lane_f32(s, 0) + vgetq_lane_f32(s, 1)) + (vgetq_lane_f32(s, 2) + vgetq_lane_f32(s, 3));
    };
    for (; i < end; i += 2) {
      const int j = i + 1 < end ? i + 1 : i;
      const float mA = at.mix[i], mB = at.mix[j];
      const float *const wA = table_ + at.row[i], *const wB = table_ + at.row[j];
      const float *const dA = delta_ + at.row[i], *const dB = delta_ + at.row[j];
      const float *const xA = in[0] + at.first[i], *const xB = in[0] + at.first[j];
      const float *const yA = in[kCh - 1] + at.first[i], *const yB = in[kCh - 1] + at.first[j];
      float32x4_t l0 = vdupq_n_f32(0.0f), l1 = l0, l2 = l0, l3 = l0, r0 = l0, r1 = l0, r2 = l0, r3 = l0;
      for (int k = 0; k < kTaps; k += 8) {
        const float32x4_t a0 = vfmaq_n_f32(vld1q_f32(wA + k), vld1q_f32(dA + k), mA);
        const float32x4_t a1 = vfmaq_n_f32(vld1q_f32(wA + k + 4), vld1q_f32(dA + k + 4), mA);
        const float32x4_t b0 = vfmaq_n_f32(vld1q_f32(wB + k), vld1q_f32(dB + k), mB);
        const float32x4_t b1 = vfmaq_n_f32(vld1q_f32(wB + k + 4), vld1q_f32(dB + k + 4), mB);
        l0 = vfmaq_f32(l0, vld1q_f32(xA + k), a0);
        l1 = vfmaq_f32(l1, vld1q_f32(xA + k + 4), a1);
        l2 = vfmaq_f32(l2, vld1q_f32(xB + k), b0);
        l3 = vfmaq_f32(l3, vld1q_f32(xB + k + 4), b1);
        if (kCh > 1) {
          r0 = vfmaq_f32(r0, vld1q_f32(yA + k), a0);
          r1 = vfmaq_f32(r1, vld1q_f32(yA + k + 4), a1);
          r2 = vfmaq_f32(r2, vld1q_f32(yB + k), b0);
          r3 = vfmaq_f32(r3, vld1q_f32(yB + k + 4), b1);
        }
      }
      to[0][i] = endSum(l0, l1);
      to[0][j] = endSum(l2, l3);
      if (kCh > 1) {
        to[1][i] = endSum(r0, r1);
        to[1][j] = endSum(r2, r3);
      }
    }
  }
#endif

  // The Kaiser window (beta 9) at every phase and tap, computed once.
  static const std::vector<double>& windowTable() {
    static const std::vector<double> table = [] {
      std::vector<double> w(static_cast<size_t>(kPhases + 1) * kTaps);
      constexpr double kBeta = 9.0;
      const double i0b = bessel(kBeta);
      const int half = kTaps / 2;
      for (int ph = 0; ph <= kPhases; ++ph) {
        const double t = static_cast<double>(ph) / kPhases;
        for (int k = 0; k < kTaps; ++k) {
          const double x = (static_cast<double>(k - (half - 1)) - t) / half;
          w[static_cast<size_t>(ph) * kTaps + static_cast<size_t>(k)] =
              std::fabs(x) >= 1.0 ? 0.0 : bessel(kBeta * std::sqrt(1.0 - x * x)) / i0b;
        }
      }
      return w;
    }();
    return table;
  }
  static double bessel(double x) {
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 40; ++k) {
      term *= (x / (2.0 * k)) * (x / (2.0 * k));
      sum += term;
    }
    return sum;
  }
  static float* lineStart(float* p) {
    return p + ((64 - (reinterpret_cast<uintptr_t>(p) & 63)) & 63) / sizeof(float);
  }
  std::vector<float> rows_;
  const float* table_ = nullptr;  // in rows_
  const float* delta_ = nullptr;
};

}  // namespace mp
