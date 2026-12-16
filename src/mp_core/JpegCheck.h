// A structural check of a JPEG file before the JPEG decoder sees it.
//
// The bundled decoder reports a fatal error through a callback that returns,
// and then carries on with the broken state. A garbled header in an organ's
// artwork can then divide by zero and end the program. This walks the
// markers the decoder reads and accepts only what it decodes safely:
// baseline, extended or progressive Huffman JPEG, 8-bit, one or three
// components, every table and scan parameter within its range.
#pragma once

#include <cstddef>
#include <cstdint>

namespace mp {

inline bool jpegLooksSafe(const uint8_t* p, size_t size) {
  if (p == nullptr || size < 4 || p[0] != 0xff || p[1] != 0xd8) return false;
  struct Component { int id = -1, h = 0, v = 0, q = 0; };
  Component comps[3];
  int ncomp = 0;
  int sof = -1;  // 0, 1 or 2 once the frame header is read
  bool quant[4] = {false, false, false, false};
  bool sawScan = false;
  size_t i = 2;
  const auto u16 = [p](size_t at) { return (static_cast<size_t>(p[at]) << 8) | p[at + 1]; };
  while (i < size) {
    if (p[i] != 0xff) return false;
    while (i < size && p[i] == 0xff) ++i;  // fill bytes
    if (i >= size) return sawScan;
    const int m = p[i++];
    if (m == 0xd9) return sawScan;            // end of image
    if (m >= 0xd0 && m <= 0xd7) continue;     // restart marker between scans
    if (i + 2 > size) return false;
    const size_t len = u16(i);
    if (len < 2 || i + len > size) return false;
    const uint8_t* s = p + i + 2;
    const size_t n = len - 2;
    if (m >= 0xe0 || m == 0xfe) {
      // APPn and comments: skipped by length.
    } else if (m == 0xdb) {  // quantisation tables
      size_t k = 0;
      while (k < n) {
        const int pq = s[k] >> 4, tq = s[k] & 15;
        if (pq > 1 || tq > 3) return false;
        const size_t need = 1 + 64u * (pq ? 2u : 1u);
        if (k + need > n) return false;
        quant[tq] = true;
        k += need;
      }
    } else if (m == 0xc4) {  // Huffman tables
      size_t k = 0;
      while (k < n) {
        if (k + 17 > n) return false;
        const int tc = s[k] >> 4, th = s[k] & 15;
        if (tc > 1 || th > 3) return false;
        size_t total = 0;
        long code = 0;
        for (int l = 1; l <= 16; ++l) {
          code += s[k + static_cast<size_t>(l)];
          total += s[k + static_cast<size_t>(l)];
          if (code >= (1L << l)) return false;  // the decoder's own code-space test
          code <<= 1;
        }
        if (total > 256 || k + 17 + total > n) return false;
        if (tc == 0)
          for (size_t t = 0; t < total; ++t)
            if (s[k + 17 + t] > 15) return false;
        k += 17 + total;
      }
    } else if (m == 0xdd) {  // restart interval
      if (n != 2) return false;
    } else if (m == 0xc0 || m == 0xc1 || m == 0xc2) {  // frame header
      if (sof >= 0 || n < 6) return false;
      sof = m - 0xc0;
      const size_t height = u16(i + 3), width = u16(i + 5);
      ncomp = s[5];
      if (s[0] != 8 || height == 0 || width == 0 || height > 20000 || width > 20000) return false;
      if ((ncomp != 1 && ncomp != 3) || n != 6 + 3u * static_cast<size_t>(ncomp)) return false;
      for (int c = 0; c < ncomp; ++c) {
        const uint8_t* q = s + 6 + 3 * c;
        comps[c] = {q[0], q[1] >> 4, q[1] & 15, q[2]};
        if (comps[c].h < 1 || comps[c].h > 4 || comps[c].v < 1 || comps[c].v > 4 || comps[c].q > 3) return false;
        for (int d = 0; d < c; ++d)
          if (comps[d].id == comps[c].id) return false;
      }
    } else if (m == 0xda) {  // scan header
      if (sof < 0 || n < 1) return false;
      const int ns = s[0];
      if (ns < 1 || ns > ncomp || n != 4 + 2u * static_cast<size_t>(ns)) return false;
      int blocks = 0;
      bool used[3] = {false, false, false};
      for (int c = 0; c < ns; ++c) {
        int found = -1;
        for (int d = 0; d < ncomp; ++d)
          if (comps[d].id == s[1 + 2 * c]) found = d;
        if (found < 0 || used[found]) return false;
        used[found] = true;
        if ((s[2 + 2 * c] >> 4) > 3 || (s[2 + 2 * c] & 15) > 3) return false;
        if (!quant[comps[found].q]) return false;
        blocks += comps[found].h * comps[found].v;
      }
      if (ns > 1 && blocks > 10) return false;
      const int ss = s[1 + 2 * ns], se = s[2 + 2 * ns], ah = s[3 + 2 * ns] >> 4, al = s[3 + 2 * ns] & 15;
      if (sof < 2) {
        if (ss != 0 || se != 63 || ah != 0 || al != 0) return false;
      } else {
        if (ss > se || se > 63 || ah > 13 || al > 13) return false;
        if ((ss == 0) != (se == 0)) return false;
        if (ss > 0 && ns != 1) return false;
        if (ah != 0 && al != ah - 1) return false;
      }
      sawScan = true;
      // Entropy-coded data runs to the next marker other than a stuffed
      // zero or a restart marker.
      i += len;
      while (i + 1 < size && !(p[i] == 0xff && p[i + 1] != 0 && !(p[i + 1] >= 0xd0 && p[i + 1] <= 0xd7))) ++i;
      if (i + 1 >= size) return true;  // cut short: the decoder pads the rest
      continue;
    } else {
      return false;  // arithmetic coding, lossless, hierarchical or unknown
    }
    i += len;
  }
  return sawScan;
}

} // namespace mp
