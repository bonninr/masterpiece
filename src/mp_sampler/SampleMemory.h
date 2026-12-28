#pragma once
// The memory a sample's frames are kept in. On Windows the heap keeps the
// room of freed samples for itself: 82 MB of a 167 MB organ were still counted
// as the program's after it closed, and compacting the heap gave none back.
// A sample of 64 KB or more therefore takes its pages from the system and
// returns every one of them when it goes. Elsewhere the C library's allocator
// serves: 1 to 2 MB of the same organ stayed on Linux.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <vector>

namespace mp {

#if defined(_WIN32)

// Whole pages from the system; null when it has none.
void* takeSamplePages(size_t bytes) noexcept;
void giveSamplePages(void* p) noexcept;

template <class T>
struct SampleMemory {
  using value_type = T;
  // The size decides, so a block goes back the way it came.
  static constexpr size_t kPagesFrom = 64 * 1024;

  SampleMemory() = default;
  template <class U>
  SampleMemory(const SampleMemory<U>&) noexcept {}

  T* allocate(size_t n) {
    if (n > static_cast<size_t>(-1) / sizeof(T)) throw std::bad_array_new_length();
    if (n * sizeof(T) < kPagesFrom) return std::allocator<T>().allocate(n);
    if (void* p = takeSamplePages(n * sizeof(T))) return static_cast<T*>(p);
    throw std::bad_alloc();
  }
  void deallocate(T* p, size_t n) noexcept {
    if (n * sizeof(T) < kPagesFrom) std::allocator<T>().deallocate(p, n);
    else giveSamplePages(p);
  }
  template <class U>
  bool operator==(const SampleMemory<U>&) const noexcept { return true; }
};

#else

template <class T>
using SampleMemory = std::allocator<T>;

#endif

// The bytes of a compressed sample.
using SampleBytes = std::vector<uint8_t, SampleMemory<uint8_t>>;

}  // namespace mp
