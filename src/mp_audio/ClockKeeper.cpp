// SPDX-License-Identifier: GPL-3.0-only
#include "ClockKeeper.h"
#include "../mp_sampler/AtomicWait.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <system_error>

#if defined(__linux__) && !defined(__ANDROID__) && (defined(__x86_64__) || defined(__i386__))
#define MP_KEEPS_CLOCK 1
#include <pthread.h>
#include <sched.h>
#include <x86intrin.h>
#else
#define MP_KEEPS_CLOCK 0
#endif

namespace mp {

void ClockRule::giveUp(int64_t nowMs) {
  on_ = false;
  nextAt_ = nowMs + againMs_;
  againMs_ = std::min(2 * againMs_, 16 * kAgainMs);
}

bool ClockRule::look(const Look& l, int64_t nowMs) {
  if (!on_) {
    if (l.permille < kHeavyPermille || l.clock >= kLow || nowMs < nextAt_) return false;
    on_ = true;
    onAt_ = manyAt_ = raisedAt_ = nowMs;
    voicesThen_ = l.voices;
    clockThen_ = l.clock;
    return true;
  }
  // The processor's own limits, of power or heat, hold the clock down: the
  // busy threads would only take from what there is.
  if (l.clock >= kRaised * clockThen_) {
    raisedAt_ = nowMs;
    againMs_ = kAgainMs;
  }
  const bool tried = raisedAt_ > onAt_;
  if (nowMs - raisedAt_ >= (tried ? kRestMs : kTrialMs)) {
    giveUp(nowMs);
    return false;
  }
  if (l.voices >= kFew * voicesThen_) manyAt_ = nowMs;
  if (nowMs - manyAt_ >= kRestMs) on_ = false;
  return on_;
}

bool ClockKeeper::supported() { return MP_KEEPS_CLOCK != 0; }

void ClockKeeper::setOn(bool on) {
  const std::lock_guard<std::mutex> one(switching_);
  if (!supported() || on == leader_.joinable()) return;
  if (on) {
    quit_ = false;
    called_.store(0, std::memory_order_relaxed);
    work_.store(kRest, std::memory_order_relaxed);
    leader_ = std::thread([this] { lead(); });
    listening_.store(true, std::memory_order_release);
    return;
  }
  listening_.store(false, std::memory_order_release);
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    quit_ = true;
  }
  quitCv_.notify_all();
  called_.store(1, std::memory_order_release);
  atomicNotifyAll(called_);
  leader_.join();
  work_.store(kQuit, std::memory_order_release);
  atomicNotifyAll(work_);
  for (auto& t : keepers_) t.join();
  keepers_.clear();
  keeping_.store(false, std::memory_order_relaxed);
}

void ClockKeeper::block(int permille, int voices) {
  if (!listening_.load(std::memory_order_acquire)) return;
  const auto most = [](std::atomic<int>& a, int v) {
    int was = a.load(std::memory_order_relaxed);
    while (v > was && !a.compare_exchange_weak(was, v, std::memory_order_relaxed)) {}
  };
  most(worst_, permille);
  most(voices_, voices);
  if (permille < ClockRule::kHeavyPermille) return;
#if MP_KEEPS_CLOCK
  processor_.store(sched_getcpu(), std::memory_order_relaxed);
#endif
  if (called_.load(std::memory_order_relaxed) != 0) return;
  called_.store(1, std::memory_order_release);
  atomicNotifyOne(called_);
}

#if MP_KEEPS_CLOCK

namespace {

// A turn of a busy thread, about 4 us: the counter runs at 2 to 5 GHz on every
// processor there is.
constexpr uint64_t kTurn = 12000;

// The first number of a file, or -1.
long numberIn(const char* path) {
  std::FILE* const f = std::fopen(path, "r");
  if (f == nullptr) return -1;
  long v = -1;
  if (std::fscanf(f, "%ld", &v) != 1) v = -1;
  std::fclose(f);
  return v;
}

// The processors the program may keep busy: all it may run on, or in a
// container with a share of the computer three quarters of that share, since
// the system stops everything in it once it has used it up.
int processors() {
  cpu_set_t set;
  CPU_ZERO(&set);
  int n = sched_getaffinity(0, sizeof set, &set) == 0 ? CPU_COUNT(&set) : 1;
  if (std::FILE* const f = std::fopen("/sys/fs/cgroup/cpu.max", "r")) {
    long share = 0, of = 0;
    if (std::fscanf(f, "%ld %ld", &share, &of) == 2 && share > 0 && of > 0)
      n = std::min(n, static_cast<int>(3 * share / (4 * of)));
    std::fclose(f);
  }
  return std::max(1, n);
}

}  // namespace

double ClockKeeper::clock() const {
  if (clockForTests) return clockForTests();
  char path[96];
  const int cpu = processor_.load(std::memory_order_relaxed);
  std::snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", cpu);
  const long now = numberIn(path);
  std::snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", cpu);
  const long most = numberIn(path);
  return now > 0 && most > 0 ? static_cast<double>(now) / static_cast<double>(most) : 1.0;
}

void ClockKeeper::keep() {
  // The idle class or nothing: a busy thread of any other would take the
  // processor from other programs.
  const sched_param none{};
  if (pthread_setschedparam(pthread_self(), SCHED_IDLE, &none) != 0) return;
  for (;;) {
    const uint32_t work = work_.load(std::memory_order_acquire);
    if (work == kQuit) return;
    if (work == kRest) {
      atomicWait(work_, kRest, std::memory_order_acquire);
      continue;
    }
    // Busy with as little as the processor has, for its other thread's sake,
    // and aside every few microseconds: the system may hold this one for equal
    // to a thread of another session, and a render thread without real-time
    // rights waits here once it has stepped aside itself.
    while (work_.load(std::memory_order_relaxed) == kKeep) {
      for (const uint64_t from = __rdtsc(); __rdtsc() - from < kTurn;)
        for (int i = 0; i < 16; ++i) _mm_pause();
      sched_yield();
    }
  }
}

void ClockKeeper::startKeepers() {
  if (!keepers_.empty()) return;
  try {
    for (int n = processors(); n > 0; --n) keepers_.emplace_back([this] { keep(); });
  } catch (const std::system_error&) {
    // The system gives no more threads: those there are will do.
  }
}

bool ClockKeeper::quitting() {
  const std::lock_guard<std::mutex> lock(mutex_);
  return quit_;
}

void ClockKeeper::lead() {
  ClockRule rule;
  const auto ms = [] {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
  };
  for (;;) {
    atomicWait(called_, 0u, std::memory_order_acquire);
    if (quitting()) return;
    ClockRule::Look l;
    l.permille = worst_.exchange(0, std::memory_order_relaxed);
    l.voices = voices_.exchange(0, std::memory_order_relaxed);
    l.clock = clock();
    const bool was = rule.on(), now = rule.look(l, ms());
    if (now != was) {
      if (now) startKeepers();
      work_.store(now ? kKeep : kRest, std::memory_order_release);
      atomicNotifyAll(work_);
      keeping_.store(now, std::memory_order_relaxed);
      if (log) {
        char line[128];
        std::snprintf(line, sizeof line, "processor clock at %d%%, blocks up to %d%% of their time, %d voices: %s",
                      static_cast<int>(100.0 * l.clock + 0.5), l.permille / 10, l.voices,
                      now ? "kept up from now" : "left to the system");
        log(line);
      }
    }
    // Nothing kept up and no heavy block since the last look: asleep until one.
    if (!now && l.permille < ClockRule::kHeavyPermille) {
      called_.store(0, std::memory_order_relaxed);
      if (quitting()) return;  // setOn(false) called in between, and its call is gone
      continue;
    }
    std::unique_lock<std::mutex> lock(mutex_);
    if (quitCv_.wait_for(lock, std::chrono::milliseconds(ClockRule::kLookMs), [this] { return quit_; })) return;
  }
}

#else

double ClockKeeper::clock() const { return 1.0; }
void ClockKeeper::keep() {}
void ClockKeeper::startKeepers() {}
void ClockKeeper::lead() {}

#endif

}  // namespace mp
