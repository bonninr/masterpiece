// libarchive's checksum, the CRC-32 of ZIP and RAR, compiled in place of its
// own. Without zlib, which this build leaves out, that one takes a byte at a
// time: 1.7 ns each, five sixths of the time a GrandOrgue package took to read.
// This one takes sixteen, through a table for each.

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__aarch64__) && defined(__ARM_FEATURE_CRC32)
#include <arm_acle.h>
#endif

namespace {

using Tables = std::array<std::array<uint32_t, 256>, 16>;

constexpr Tables makeTables() {
  Tables t{};
  for (uint32_t i = 0; i < 256; ++i) {
    uint32_t c = i;
    for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    t[0][i] = c;
  }
  for (size_t s = 1; s < 16; ++s)
    for (size_t i = 0; i < 256; ++i) t[s][i] = (t[s - 1][i] >> 8) ^ t[0][t[s - 1][i] & 0xFF];
  return t;
}
constexpr Tables kTables = makeTables();

}  // namespace

extern "C" unsigned long __archive_crc32(unsigned long crc, const void* data, size_t size) {
  const auto* p = static_cast<const unsigned char*>(data);
  if (p == nullptr) return 0;
  uint32_t c = static_cast<uint32_t>(crc) ^ 0xFFFFFFFFu;
#if defined(__aarch64__) && defined(__ARM_FEATURE_CRC32)
  for (uint64_t w; size >= 8; size -= 8, p += 8) {
    std::memcpy(&w, p, 8);
    c = __crc32d(c, w);
  }
#else
  if constexpr (std::endian::native == std::endian::little)
    for (uint32_t w[4]; size >= 16; size -= 16, p += 16) {
      std::memcpy(w, p, 16);
      w[0] ^= c;
      c = 0;
      for (size_t i = 0; i < 4; ++i)
        c ^= kTables[15 - 4 * i][w[i] & 0xFF] ^ kTables[14 - 4 * i][(w[i] >> 8) & 0xFF] ^
             kTables[13 - 4 * i][(w[i] >> 16) & 0xFF] ^ kTables[12 - 4 * i][w[i] >> 24];
    }
#endif
  for (; size > 0; --size) c = (c >> 8) ^ kTables[0][(c ^ *p++) & 0xFF];
  return c ^ 0xFFFFFFFFu;
}
