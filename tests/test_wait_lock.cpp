// The block cache's lock: threads that wait on it sleep, and give their cores
// back to the thread that holds it. A lock that only spun livelocked the
// player when the real-time threads waiting on it filled every core.

#include "MpTest.h"

#include "../src/mp_sampler/WaitLock.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

using mp::test::Category;

namespace {

// CPU time of the whole process, in seconds.
double processCpuSeconds() {
#ifdef _WIN32
  FILETIME created, exited, kernel, user;
  GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
  const auto ticks = [](const FILETIME& f) {
    return (static_cast<unsigned long long>(f.dwHighDateTime) << 32) | f.dwLowDateTime;
  };
  return static_cast<double>(ticks(kernel) + ticks(user)) * 1e-7;
#else
  return static_cast<double>(std::clock()) / CLOCKS_PER_SEC;
#endif
}

class WaitLockTest final : public mp::test::Test {
public:
  WaitLockTest() : Test("functional.voice.wait-lock-sleeps", Category::Functional) {}
  void run() override {
    const int cores = static_cast<int>(std::max(2u, std::thread::hardware_concurrency()));

    // Held for 300 ms with twice as many waiters as cores.
    {
      mp::WaitLock lock;
      lock.lock();
      std::atomic<int> got{0};
      std::vector<std::thread> waiters;
      for (int i = 0; i < 2 * cores; ++i)
        waiters.emplace_back([&] {
          mp::WaitLock::Scoped hold(lock);
          got.fetch_add(1);
        });
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      const double cpu0 = processCpuSeconds();
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
      const double used = processCpuSeconds() - cpu0;
      MP_CHECK(got.load() == 0, "nobody takes a held lock");
      lock.unlock();
      for (auto& t : waiters) t.join();
      MP_CHECK(got.load() == 2 * cores, "every waiter takes it once it is let go");
      // Spinning, the waiters burn every core for the whole 300 ms. Where
      // waits poll (the Intel Mac build, from macOS 10.15), each waiter wakes
      // every 50 us: a few percent of a core each, far below spinning.
      const double budget = MP_ATOMIC_WAIT_POLLS ? 0.15 * cores * 0.3 : 0.1;
      MP_CHECK(used < budget, std::to_string(2 * cores) + " waiters on a held lock use " +
                               std::to_string(static_cast<int>(used * 1000)) + " ms of CPU in 300 ms");
    }

    // Exclusive under contention: every increment counted.
    {
      mp::WaitLock lock;
      long counter = 0;
      std::vector<std::thread> threads;
      const int threadsN = 2 * cores;
      constexpr int kEach = 20000;
      for (int i = 0; i < threadsN; ++i)
        threads.emplace_back([&] {
          for (int k = 0; k < kEach; ++k) {
            mp::WaitLock::Scoped hold(lock);
            ++counter;
          }
        });
      for (auto& t : threads) t.join();
      MP_CHECK(counter == static_cast<long>(threadsN) * kEach,
               "every increment under the lock counted: " + std::to_string(counter));
    }
  }
};

static WaitLockTest g_waitLock;

} // namespace
