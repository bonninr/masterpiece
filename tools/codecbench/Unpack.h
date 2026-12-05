// Masterpiece codec benchmark (#1469): unpacking values of N bits.
//
// A group of 8 values of N bits takes N bytes; value j starts at bit j * N of
// its group. A 32-bit load at byte (j * N) >> 3, a shift right by (j * N) & 7,
// a mask, a sign extension and a shift left by s decode it. With AVX2 that is
// one gather, one variable shift and three uniform ones for the group; a
// table-driven scalar loop otherwise. N is 0 to 25.
#pragma once

#include <cstdint>
#include <cstring>

#if defined(__x86_64__)
#include <immintrin.h>
#endif

namespace cb::unpack {

struct Tables {
  int32_t idx[26][8];
  int32_t sh[26][8];
  Tables() {
    for (int n = 0; n <= 25; ++n)
      for (int j = 0; j < 8; ++j) {
        idx[n][j] = (j * n) >> 3;
        sh[n][j] = (j * n) & 7;
      }
  }
};
inline const Tables kTables;

inline bool haveAvx2() {
#if defined(__x86_64__)
  static const bool yes = __builtin_cpu_supports("avx2");
  return yes;
#else
  return false;
#endif
}

// `groups` groups of 8 values of n bits at p, each shifted left by s, written
// to out[0], out[stride], ... Reads up to 3 bytes past the last group.
inline void groupsScalar(const uint8_t* p, int n, int s, int groups, int32_t* out, int stride) {
  if (n == 0) {
    for (int j = 0; j < groups * 8; ++j) out[j * stride] = 0;
    return;
  }
  const uint32_t mask = n >= 32 ? 0xFFFFFFFFu : (1u << n) - 1;
  for (int g = 0; g < groups; ++g, p += n)
    for (int j = 0; j < 8; ++j) {
      uint32_t w;
      std::memcpy(&w, p + kTables.idx[n][j], 4);
      const uint32_t v = (w >> kTables.sh[n][j]) & mask;
      out[(g * 8 + j) * stride] = static_cast<int32_t>(v << (32 - n)) >> (32 - n) << s;
    }
}

#if defined(__x86_64__)
__attribute__((target("avx2"))) inline void groupsAvx2(const uint8_t* p, int n, int s, int groups, int32_t* out,
                                                      int stride) {
  if (n == 0) {
    for (int j = 0; j < groups * 8; ++j) out[j * stride] = 0;
    return;
  }
  const __m256i idx = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(kTables.idx[n]));
  const __m256i sh = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(kTables.sh[n]));
  const __m256i mask = _mm256_set1_epi32(static_cast<int>((1u << n) - 1));
  const __m128i up = _mm_cvtsi32_si128(32 - n), left = _mm_cvtsi32_si128(s);
  alignas(32) int32_t tmp[8];
  for (int g = 0; g < groups; ++g, p += n) {
    __m256i v = _mm256_i32gather_epi32(reinterpret_cast<const int*>(p), idx, 1);
    v = _mm256_and_si256(_mm256_srlv_epi32(v, sh), mask);
    v = _mm256_sra_epi32(_mm256_sll_epi32(v, up), up);
    v = _mm256_sll_epi32(v, left);
    if (stride == 1) {
      _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + g * 8), v);
    } else {
      _mm256_store_si256(reinterpret_cast<__m256i*>(tmp), v);
      for (int j = 0; j < 8; ++j) out[(g * 8 + j) * stride] = tmp[j];
    }
  }
}
#endif

inline void groups(const uint8_t* p, int n, int s, int groups, int32_t* out, int stride, bool avx2) {
#if defined(__x86_64__)
  if (avx2) {
    groupsAvx2(p, n, s, groups, out, stride);
    return;
  }
#endif
  (void)avx2;
  groupsScalar(p, n, s, groups, out, stride);
}

}  // namespace cb::unpack
