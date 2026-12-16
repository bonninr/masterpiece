#pragma once
// First touch of memory ahead of playing. A buffer from reserve(), calloc or a
// fresh mapping takes its pages from the system on the first write, and a first
// write on the audio thread is a page fault inside a block.

#include <cstddef>
#include <cstdint>

namespace mp {

// Reads and writes back one byte of every 4096-byte page of [p, p + bytes), so
// the pages are in memory and the content stays as it was.
inline void touchPages(void* p, size_t bytes) {
  if (p == nullptr || bytes == 0) return;
  constexpr uintptr_t kPage = 4096;
  volatile unsigned char* b = static_cast<volatile unsigned char*>(p);
  const uintptr_t start = reinterpret_cast<uintptr_t>(p);
  size_t i = 0;
  while (i < bytes) {
    b[i] = b[i];
    i += static_cast<size_t>(kPage - ((start + i) & (kPage - 1)));
  }
  b[bytes - 1] = b[bytes - 1];
}

// The whole capacity of a vector, reserved memory included.
template <class Vec>
inline void touchReserved(Vec& v) {
  touchPages(v.data(), v.capacity() * sizeof(typename Vec::value_type));
}

}  // namespace mp
