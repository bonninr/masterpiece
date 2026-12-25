// SPDX-License-Identifier: GPL-3.0-only
#include "BlockHints.h"
#include "../mp_sampler/AtomicWait.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <type_traits>

#if defined(__ANDROID__)
#include <dlfcn.h>
#include <unistd.h>
#endif

namespace mp {

const BlockHints::System& BlockHints::system() {
  static const System s = [] {
    System t;
#if defined(__ANDROID__)
    if (void* const lib = dlopen("libandroid.so", RTLD_NOW)) {
      const auto find = [lib](auto& call, const char* name) {
        call = reinterpret_cast<std::remove_reference_t<decltype(call)>>(dlsym(lib, name));
      };
      find(t.manager, "APerformanceHint_getManager");
      find(t.open, "APerformanceHint_createSession");
      find(t.report, "APerformanceHint_reportActualWorkDuration");
      find(t.close, "APerformanceHint_closeSession");
    }
#endif
    return t;
  }();
  return s;
}

int32_t BlockHints::threadId() {
#if defined(__ANDROID__)
  return static_cast<int32_t>(gettid());
#else
  static std::atomic<int32_t> last{0};
  thread_local const int32_t id = last.fetch_add(1) + 1;
  return id;
#endif
}

void BlockHints::changed() {
  changes_.fetch_add(1, std::memory_order_acq_rel);
  atomicNotifyOne(changes_);
}

void BlockHints::setOn(bool on) {
  const std::lock_guard<std::mutex> one(switching_);
  if (!system_.complete() || on == leader_.joinable()) return;
  if (on) {
    quit_.store(false, std::memory_order_relaxed);
    leader_ = std::thread([this] { lead(); });
    listening_.store(true, std::memory_order_release);
    return;
  }
  listening_.store(false, std::memory_order_release);
  quit_.store(true, std::memory_order_relaxed);
  changed();
  leader_.join();
}

void BlockHints::setBlockTime(double seconds) {
  const int64_t ns = static_cast<int64_t>(seconds * 1e9);
  if (blockNs_.exchange(ns, std::memory_order_relaxed) != ns) changed();
}

void BlockHints::forgetThreads() {
  if (!system_.complete()) return;
  const std::lock_guard<std::mutex> lock(listed_);
  threads_.clear();
}

void BlockHints::threadHere() {
  if (!system_.complete()) return;
  const int32_t me = threadId();
  {
    const std::lock_guard<std::mutex> lock(listed_);
    if (std::find(threads_.begin(), threads_.end(), me) != threads_.end()) return;
    threads_.push_back(me);
  }
  changed();
}

void BlockHints::block(int permille) {
  if (!listening_.load(std::memory_order_acquire)) return;
  if (const int32_t me = threadId(); audioThread_.load(std::memory_order_relaxed) != me) {
    audioThread_.store(me, std::memory_order_relaxed);
    changed();
  }
  const int64_t took = blockNs_.load(std::memory_order_relaxed) * permille / 1000;
  if (took <= 0) return;
  const std::unique_lock<std::mutex> held(using_, std::try_to_lock);
  if (held.owns_lock() && session_ != nullptr) system_.report(session_, took);
}

void BlockHints::use(void* session) {
  void* old = session;
  {
    const std::lock_guard<std::mutex> lock(using_);
    std::swap(session_, old);
  }
  open_.store(session != nullptr, std::memory_order_relaxed);
  if (old != nullptr) system_.close(old);
}

void BlockHints::lead() {
  void* const manager = system_.manager();
  bool told = false, was = false;
  while (!quit_.load(std::memory_order_relaxed)) {
    // Render threads start one after another: one session for all of them.
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const uint32_t seen = changes_.load(std::memory_order_acquire);
    if (quit_.load(std::memory_order_relaxed)) break;
    std::vector<int32_t> threads;
    {
      const std::lock_guard<std::mutex> lock(listed_);
      threads = threads_;
    }
    const int32_t audio = audioThread_.load(std::memory_order_relaxed);
    const int64_t target = blockNs_.load(std::memory_order_relaxed) * kTargetPermille / 1000;
    if (audio != 0 && target > 0) {
      if (std::find(threads.begin(), threads.end(), audio) == threads.end()) threads.push_back(audio);
      void* const session =
          manager != nullptr ? system_.open(manager, threads.data(), threads.size(), target) : nullptr;
      use(session);
      if (log && (!told || was != (session != nullptr))) {
        char line[128];
        std::snprintf(line, sizeof line,
                      session != nullptr ? "performance hints: %d threads, %.2f ms a block"
                                         : "performance hints: this device takes none (%d threads, %.2f ms a block)",
                      static_cast<int>(threads.size()), static_cast<double>(target) / 1e6);
        log(line);
      }
      told = true;
      was = session != nullptr;
    }
    atomicWait(changes_, seen, std::memory_order_acquire);
  }
  use(nullptr);
}

}  // namespace mp
