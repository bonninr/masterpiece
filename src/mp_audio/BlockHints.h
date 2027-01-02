// SPDX-License-Identifier: GPL-3.0-only
// Android's performance hints (Android 13 and later). The program names the
// threads that render a block, says how long a block may take and, after each
// one, how long it took. While blocks take longer than that, the system gives
// these threads a higher clock or faster cores, and it takes them back when the
// blocks are short again. On its own a phone keeps a low clock for threads that
// rest between two blocks.
//
// Nothing elsewhere. JUCE-free.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace mp {

class BlockHints {
public:
  // The system's calls, looked up as the program runs: it also runs on
  // Androids that have none. The tests bring their own.
  struct System {
    void* (*manager)() = nullptr;
    void* (*open)(void* manager, const int32_t* threads, size_t count, int64_t targetNs) = nullptr;
    int (*report)(void* session, int64_t tookNs) = nullptr;
    void (*close)(void* session) = nullptr;
    bool complete() const { return manager != nullptr && open != nullptr && report != nullptr && close != nullptr; }
  };
  static const System& system();
  static bool supported() { return system().complete(); }

  // How much of its time a block may take before the system does more.
  static constexpr int kTargetPermille = 450;

  explicit BlockHints(const System& s = system()) : system_(s) {}
  ~BlockHints() { setOn(false); }
  BlockHints(const BlockHints&) = delete;
  BlockHints& operator=(const BlockHints&) = delete;

  // Not from the audio thread. On, a thread of its own opens the session with
  // the system, and a new one when the threads or the length of a block change.
  void setOn(bool on);
  void setBlockTime(double seconds);

  // The render threads a block waits for: each one names itself; new ones, and
  // the list starts again.
  void forgetThreads();
  void threadHere();

  // Audio thread, after every block: how full of its time it was, in
  // thousandths.
  void block(int permille);

  // Whether the system takes the hints now.
  bool open() const { return open_.load(std::memory_order_relaxed); }

  std::function<void(const std::string&)> log;  // before setOn(true)

private:
  void lead();
  void changed();
  void use(void* session);
  static int32_t threadId();

  const System system_;
  std::mutex switching_;  // one setOn() at a time
  std::thread leader_;    // opens and closes the sessions: the system answers in its own time
  std::mutex listed_;
  std::vector<int32_t> threads_;  // under listed_
  std::mutex using_;              // of session_: the audio thread only ever tries it
  void* session_ = nullptr;
  std::atomic<uint32_t> changes_{0};  // the leader waits for the next one
  std::atomic<bool> listening_{false};
  std::atomic<bool> quit_{false};
  std::atomic<bool> open_{false};
  std::atomic<int32_t> audioThread_{0};
  std::atomic<int64_t> blockNs_{0};
};

}  // namespace mp
