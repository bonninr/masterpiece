#pragma once

#include <cstddef>

#if defined(_MSC_VER)
#include <intrin.h>
#endif

namespace mp {

// Asks for `bytes` from `p` to be brought into the processor's cache. A hint:
// any address is safe, and nothing waits for it.
inline void prefetchLines(const void* p, size_t bytes) {
  const char* at = static_cast<const char*>(p);
  for (size_t i = 0; i < bytes; i += 64) {
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    _mm_prefetch(at + i, _MM_HINT_T0);
#elif defined(_MSC_VER)
    __prefetch(at + i);
#else
    __builtin_prefetch(at + i);
#endif
  }
}

}  // namespace mp
