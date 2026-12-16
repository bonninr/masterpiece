// Masterpiece -- a lock for the audio threads that never spins for long.
//
// It looks a few times, then sleeps on the lock word itself (futex on Linux,
// WaitOnAddress on Windows, __ulock on macOS) until the holder lets go. A
// lock that only spun livelocked the player: the render threads, the
// streamer and the audio thread are real-time at one priority, and with as
// many spinning as there are cores, the holder, taken off its core for a
// moment, never got one back (four cores, held 38 minutes).
#pragma once

#include <atomic>

#include "AtomicWait.h"

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#include <immintrin.h>
#elif defined(_MSC_VER) && defined(_M_ARM64)
#include <intrin.h>
#endif

namespace mp {

class WaitLock {
public:
  void lock() {
    for (int tries = 0; flag_.test_and_set(std::memory_order_acquire); ++tries) {
      if (tries < kSpins) {
        pause();
        continue;
      }
      // Counted, then the flag read again inside wait(): with the fence in
      // unlock() too, either this sleeper sees the flag cleared or the holder
      // sees it counted.
      waiting_.fetch_add(1, std::memory_order_seq_cst);
      std::atomic_thread_fence(std::memory_order_seq_cst);
      flagWait(flag_, true, std::memory_order_relaxed);
      waiting_.fetch_sub(1, std::memory_order_relaxed);
    }
  }
  void unlock() {
    flag_.clear(std::memory_order_release);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (waiting_.load(std::memory_order_relaxed) != 0) atomicNotifyOne(flag_);
  }

  class Scoped {
  public:
    explicit Scoped(WaitLock& l) : l_(l) { l_.lock(); }
    ~Scoped() { l_.unlock(); }
    Scoped(const Scoped&) = delete;
    Scoped& operator=(const Scoped&) = delete;

  private:
    WaitLock& l_;
  };

private:
  // About a microsecond of looking: what the cache's lookups hold it for.
  static constexpr int kSpins = 64;
  static void pause() {
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
    _mm_pause();
#elif defined(__aarch64__) || defined(_M_ARM64)
#if defined(_MSC_VER) && !defined(__clang__)
    __yield();
#else
    __asm__ __volatile__("yield");
#endif
#endif
  }

  std::atomic_flag flag_ = ATOMIC_FLAG_INIT;
  std::atomic<int> waiting_{0};
};

} // namespace mp
