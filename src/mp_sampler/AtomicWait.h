// Masterpiece -- waiting on an atomic, on every system the program targets.
//
// std::atomic::wait and notify sleep on the word itself (futex, WaitOnAddress,
// __ulock). Apple's library has them from macOS 11 only, and the Intel Mac
// build runs from macOS 10.15: there a waiter looks again every 50 us, and a
// notify is the change of the word itself.
#pragma once

#include <atomic>
#include <chrono>
#include <thread>

#if defined(__APPLE__)
#include <Availability.h>
#endif

#if defined(__APPLE__) && defined(__MAC_OS_X_VERSION_MIN_REQUIRED) && __MAC_OS_X_VERSION_MIN_REQUIRED < 110000
#define MP_ATOMIC_WAIT_POLLS 1
#else
#define MP_ATOMIC_WAIT_POLLS 0
#endif

namespace mp {

// Returns once the atomic no longer holds `old`.
template <class A, class T>
inline void atomicWait(const A& a, T old, std::memory_order order = std::memory_order_seq_cst) {
#if MP_ATOMIC_WAIT_POLLS
  while (a.load(order) == old) std::this_thread::sleep_for(std::chrono::microseconds(50));
#else
  a.wait(old, order);
#endif
}

// An atomic_flag: returns once it may no longer be `old`. Where waits poll,
// after a pause: the caller looks at the flag again in its own loop.
inline void flagWait(const std::atomic_flag& f, bool old, std::memory_order order = std::memory_order_seq_cst) {
#if MP_ATOMIC_WAIT_POLLS
  (void)f;
  (void)old;
  (void)order;
  std::this_thread::sleep_for(std::chrono::microseconds(50));
#else
  f.wait(old, order);
#endif
}

template <class A>
inline void atomicNotifyOne(A& a) {
#if !MP_ATOMIC_WAIT_POLLS
  a.notify_one();
#else
  (void)a;
#endif
}

template <class A>
inline void atomicNotifyAll(A& a) {
#if !MP_ATOMIC_WAIT_POLLS
  a.notify_all();
#else
  (void)a;
#endif
}

} // namespace mp
