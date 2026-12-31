// Whole counts to floats and back, at load. The samples are stored as counts of 24,
// 20 or 16 bits, and each takes the nearest whole count, halves away from
// zero, as roundf does. The library call per sample made the conversion loop
// the longest part of a load; this form is arithmetic only and gives the same
// count for every input.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

#if defined(_M_X64) || defined(__x86_64__)
#include <emmintrin.h>
#elif defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace mp {

// roundf(x) clamped to [lo, hi]; 0 for a NaN or an infinity. The value is cut
// to one past each end first, so the conversion to an integer stays in range:
// a value past an end rounds past it and lands on the end after the clamp
// either way.
//
// The fraction left after the cut, x - trunc(x), is exact in a float, and a
// half or more moves the count one away from zero: roundf's rule.
inline int32_t roundToCounts(float x, int32_t lo, int32_t hi) {
  const bool finite = std::fabs(x) <= std::numeric_limits<float>::max();
  const float y = finite ? std::min(std::max(x, static_cast<float>(lo) - 1.0f),
                                    static_cast<float>(hi) + 1.0f)
                         : 0.0f;
  int32_t i = static_cast<int32_t>(y);
  const float frac = y - static_cast<float>(i);
  i += static_cast<int32_t>(frac >= 0.5f) - static_cast<int32_t>(frac <= -0.5f);
  i = std::min(std::max(i, lo), hi);
  return finite ? i : 0;
}

// A sample at the nearest whole 16-bit count, a half at the even one beside
// it. Half the frames of a stereo file mixed to mono fall on a half, and a rule
// that sends them all away from zero would lift the quietest of them. Above
// 1.5 * 2^23 a float holds whole numbers only: the addition does the rounding.
inline float wholeSixteenBits(float x) {
  constexpr float kWhole = 12582912.0f;
  const float v = std::fabs(x) <= 2.0f ? x * 32768.0f : x > 0.0f ? 32767.0f : x < 0.0f ? -32768.0f : 0.0f;
  return std::min(std::max((v + kWhole) - kWhole, -32768.0f), 32767.0f) * (1.0f / 32768.0f);
}

// The frames of one or two planes at `scale`, each rounded as roundToCounts()
// rounds it and interleaved. Four at a time on x86, where one at a time was an
// eighth of a load.
inline void roundFrames(const float* const* in, int channels, int64_t frames, float scale, int32_t lo, int32_t hi,
                        int32_t* out) {
  int64_t f = 0;
#if defined(_M_X64) || defined(__x86_64__)
  if (channels == 1 || channels == 2) {
    const __m128 sc = _mm_set1_ps(scale), most = _mm_set1_ps(std::numeric_limits<float>::max());
    const __m128 noSign = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
    const __m128 under = _mm_set1_ps(static_cast<float>(lo) - 1.0f), over = _mm_set1_ps(static_cast<float>(hi) + 1.0f);
    const __m128 up = _mm_set1_ps(0.5f), down = _mm_set1_ps(-0.5f);
    const __m128i least = _mm_set1_epi32(lo), top = _mm_set1_epi32(hi);
    const auto counts = [&](const float* s) {
      const __m128 x = _mm_mul_ps(_mm_loadu_ps(s), sc);
      const __m128 finite = _mm_cmple_ps(_mm_and_ps(x, noSign), most);
      const __m128 y = _mm_and_ps(_mm_min_ps(_mm_max_ps(x, under), over), finite);
      __m128i i = _mm_cvttps_epi32(y);
      const __m128 frac = _mm_sub_ps(y, _mm_cvtepi32_ps(i));
      i = _mm_sub_epi32(i, _mm_castps_si128(_mm_cmpge_ps(frac, up)));
      i = _mm_add_epi32(i, _mm_castps_si128(_mm_cmple_ps(frac, down)));
      const __m128i big = _mm_cmpgt_epi32(i, top), small = _mm_cmpgt_epi32(least, i);
      i = _mm_or_si128(_mm_and_si128(big, top), _mm_andnot_si128(big, i));
      return _mm_or_si128(_mm_and_si128(small, least), _mm_andnot_si128(small, i));
    };
    for (; f + 4 <= frames; f += 4) {
      const __m128i l = counts(in[0] + f);
      auto* const to = reinterpret_cast<__m128i*>(out + f * channels);
      if (channels == 1) {
        _mm_storeu_si128(to, l);
        continue;
      }
      const __m128i r = counts(in[1] + f);
      _mm_storeu_si128(to, _mm_unpacklo_epi32(l, r));
      _mm_storeu_si128(to + 1, _mm_unpackhi_epi32(l, r));
    }
  }
#endif
  for (; f < frames; ++f)
    for (int c = 0; c < channels; ++c) out[f * channels + c] = roundToCounts(in[c][f] * scale, lo, hi);
}

// Counts of 24 bits into three bytes each, low byte first.
inline void packCounts24(const int32_t* v, size_t count, unsigned char* out) {
  size_t i = 0;
#if defined(_M_X64) || defined(__x86_64__)
  // Four counts into twelve bytes; the four after them are written too, by
  // the next counts or not at all (the loop stops early).
  const __m128i even = _mm_set_epi32(0, 0x00FFFFFF, 0, 0x00FFFFFF), first = _mm_set_epi32(0, 0, -1, -1);
  for (; i + 6 <= count; i += 4) {
    const __m128i x = _mm_loadu_si128(reinterpret_cast<const __m128i*>(v + i));
    const __m128i two = _mm_or_si128(_mm_and_si128(x, even), _mm_slli_epi64(_mm_and_si128(_mm_srli_epi64(x, 32), even), 24));
    const __m128i four = _mm_or_si128(_mm_and_si128(two, first), _mm_srli_si128(_mm_andnot_si128(first, two), 2));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 3 * i), four);
  }
#endif
  for (; i < count; ++i) {
    const auto x = static_cast<uint32_t>(v[i]);
    out[3 * i] = static_cast<unsigned char>(x);
    out[3 * i + 1] = static_cast<unsigned char>(x >> 8);
    out[3 * i + 2] = static_cast<unsigned char>(x >> 16);
  }
}

// Both: the frames at `scale` as they are held at 24 bits.
inline void storeCounts24(const float* const* in, int channels, int64_t frames, float scale, unsigned char* out) {
  constexpr int kStretch = 512;
  int32_t v[2 * kStretch];
  if (channels > 2) {
    for (int64_t f = 0; f < frames; ++f)
      for (int c = 0; c < channels; ++c) {
        v[0] = roundToCounts(in[c][f] * scale, -8388608, 8388607);
        packCounts24(v, 1, out + 3 * (f * channels + c));
      }
    return;
  }
  for (int64_t f = 0; f < frames; f += kStretch) {
    const int64_t n = std::min<int64_t>(kStretch, frames - f);
    const float* const from[2] = {in[0] + f, in[channels - 1] + f};
    roundFrames(from, channels, n, scale, -8388608, 8388607, v);
    packCounts24(v, static_cast<size_t>(n) * static_cast<size_t>(channels), out + 3 * f * channels);
  }
}

// The way in: counts of 16 or 24 bits as a WAV file has them, low byte first and
// interleaved, as floats of one or two planes. Each is the count over 2^15 or
// 2^23, which a float holds exactly.
inline void floatsOfCounts(const unsigned char* in, int bits, int channels, int frames, float* const* out) {
  constexpr float kUnit = 1.0f / 2147483648.0f;  // of a count moved to the top of 32 bits
  if (bits == 16) {
    for (int c = 0; c < channels; ++c) {
      const unsigned char* const p = in + 2 * c;
      float* const d = out[c];
      for (int f = 0; f < frames; ++f)
        d[f] = static_cast<float>(static_cast<int16_t>(static_cast<uint16_t>(p[2 * channels * f] | p[2 * channels * f + 1] << 8))) *
               (1.0f / 32768.0f);
    }
    return;
  }
  int f = 0;
#if defined(_M_X64) || defined(__x86_64__)
  // Four counts of twelve bytes, each at the top of its 32 bits; sixteen are read.
  const auto four = [top = _mm_set1_epi32(-256)](const unsigned char* p) {
    const __m128i x = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
    const __m128i a = _mm_unpacklo_epi32(_mm_slli_si128(x, 1), _mm_srli_si128(x, 2));
    const __m128i b = _mm_unpacklo_epi32(_mm_srli_si128(x, 5), _mm_srli_si128(x, 8));
    return _mm_and_si128(_mm_unpacklo_epi64(a, b), top);
  };
  const auto put = [unit = _mm_set1_ps(kUnit)](float* d, __m128i v) { _mm_storeu_ps(d, _mm_mul_ps(_mm_cvtepi32_ps(v), unit)); };
  if (channels == 1) {
    for (; f + 6 <= frames; f += 4) put(out[0] + f, four(in + 3 * f));
  } else {
    for (; f + 5 <= frames; f += 4) {
      const __m128 a = _mm_castsi128_ps(four(in + 6 * f)), b = _mm_castsi128_ps(four(in + 6 * f + 12));
      put(out[0] + f, _mm_castps_si128(_mm_shuffle_ps(a, b, _MM_SHUFFLE(2, 0, 2, 0))));
      put(out[1] + f, _mm_castps_si128(_mm_shuffle_ps(a, b, _MM_SHUFFLE(3, 1, 3, 1))));
    }
  }
#elif defined(__aarch64__)
  static constexpr uint8_t kPlaces[16] = {255, 0, 1, 2, 255, 3, 4, 5, 255, 6, 7, 8, 255, 9, 10, 11};
  const auto four = [places = vld1q_u8(kPlaces)](const unsigned char* p) {
    return vreinterpretq_s32_u8(vqtbl1q_u8(vld1q_u8(p), places));
  };
  if (channels == 1) {
    for (; f + 6 <= frames; f += 4) vst1q_f32(out[0] + f, vcvtq_n_f32_s32(four(in + 3 * f), 31));
  } else {
    for (; f + 5 <= frames; f += 4) {
      const int32x4_t a = four(in + 6 * f), b = four(in + 6 * f + 12);
      vst1q_f32(out[0] + f, vcvtq_n_f32_s32(vuzp1q_s32(a, b), 31));
      vst1q_f32(out[1] + f, vcvtq_n_f32_s32(vuzp2q_s32(a, b), 31));
    }
  }
#endif
  for (; f < frames; ++f)
    for (int c = 0; c < channels; ++c) {
      const unsigned char* const p = in + 3 * (f * channels + c);
      out[c][f] = static_cast<float>(static_cast<int32_t>(static_cast<uint32_t>(p[0]) << 8 | static_cast<uint32_t>(p[1]) << 16 |
                                                          static_cast<uint32_t>(p[2]) << 24)) * kUnit;
    }
}

}  // namespace mp
