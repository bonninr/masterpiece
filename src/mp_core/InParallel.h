#pragma once
// Work shared out among threads that end with it.
#include "LoadPriority.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <exception>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

namespace mp {

// How many threads a load opens files with: more than there are processors,
// since most of them wait for the disk or for a virus scanner.
inline int loadingThreads() {
  return std::clamp(static_cast<int>(std::thread::hardware_concurrency()) * 2, 4, 32);
}

// Calls `each` with every number below `count`, on this thread and on up to
// `threads` - 1 others, and returns when all are through. What a call throws
// ends the rest and comes out here.
template <class Each>
void inParallel(size_t count, int threads, const Each& each) {
  std::atomic<size_t> next{0};
  std::exception_ptr threw;
  std::mutex mutex;
  const auto work = [&] {
    try {
      for (size_t i; (i = next.fetch_add(1)) < count;) each(i);
    } catch (...) {
      next.store(count);
      const std::lock_guard<std::mutex> lock(mutex);
      if (threw == nullptr) threw = std::current_exception();
    }
  };
  std::vector<std::thread> pool;
  try {
    for (size_t t = 1; t < std::min(count, static_cast<size_t>(std::max(threads, 1))); ++t)
      pool.emplace_back([&work] {
        runBehindTheDesktop();
        work();
      });
  } catch (const std::system_error&) {
    // The system has no more threads to give: those there are do it.
  }
  work();
  for (auto& t : pool) t.join();
  if (threw != nullptr) std::rethrow_exception(threw);
}

}  // namespace mp
