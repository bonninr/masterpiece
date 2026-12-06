// Which way of sharing a block's voices among threads keeps the most voices
// inside the block's deadline: fixed shares or dynamic chunks, how long the
// threads look for work before they sleep, a lock or the atomics to sleep
// on, real-time threads or not, on a quiet machine and on a busy one.
//
// Every option on its own row, with the block times that decide late blocks:
// the median, the 99th percentile and the worst, as a share of the block's
// period. Environment, all optional:
//   MP_PAR_VOICES   voice counts, comma-separated (default 1000,3000)
//   MP_PAR_THREADS  thread counts (default: every logical processor)
//   MP_PAR_BUSES    bus counts: 1 renders every voice at once, more as a
//                   console with enclosures does (default 1,8)
//   MP_PAR_BLOCKS   blocks measured a run (default 200)
//   MP_PAR_QUICK    1: the default tuning and dynamic chunks only
//   MP_PAR_FULL     1: every chunk size with every other option
//
// Blocks come once a period, as a sound card's callbacks do, so the threads
// sleep between them and are woken as in the player; each callback does
// 150 us of its own work (MIDI, controls, wind) before the voices.

#if defined(__linux__)
#include <sys/mman.h>
#endif
#include "MpTest.h"

#include "../src/mp_audio/RealtimeThread.h"
#include "../src/mp_sampler/SimdRun.h"
#include "../src/mp_sampler/VoiceEngine.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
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

using Clock = std::chrono::steady_clock;

// Until `t`, sleeping most of the way as an audio driver's thread does, and
// looking for the last 200 us.
void waitUntil(Clock::time_point t) {
  const auto sleepTo = t - std::chrono::microseconds(200);
#ifdef _WIN32
  static thread_local HANDLE timer =
      CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
  const auto left = std::chrono::duration_cast<std::chrono::nanoseconds>(sleepTo - Clock::now()).count();
  if (left > 0 && timer != nullptr) {
    LARGE_INTEGER due;
    due.QuadPart = -static_cast<LONGLONG>(left / 100);
    if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, INFINITE);
  }
#else
  std::this_thread::sleep_until(sleepTo);
#endif
  while (Clock::now() < t) {
  }
}

void busyFor(std::chrono::microseconds d) {
  const auto until = Clock::now() + d;
  while (Clock::now() < until) {
  }
}

std::vector<int> listFromEnv(const char* name, std::vector<int> fallback) {
  const char* v = std::getenv(name);
  if (v == nullptr || *v == 0) return fallback;
  std::vector<int> out;
  for (const char* p = v; *p != 0;) {
    out.push_back(std::atoi(p));
    while (*p != 0 && *p != ',') ++p;
    if (*p == ',') ++p;
  }
  return out;
}

// MP_PAR_MIX=1: voices of unequal cost, as in an organ: the first three
// quarters of the voices mono, the last quarter stereo, heavy voices
// together at the end of the list.
bool mixedCost() {
  static const bool mixed = listFromEnv("MP_PAR_MIX", {0}).front() != 0;
  return mixed;
}

// The 2 MB-aligned middle of [p, p+bytes) in huge pages, before it is first
// touched. Linux only; elsewhere nothing.
inline void adviseHuge(void* p, size_t bytes) {
#if defined(__linux__)
  const auto a = reinterpret_cast<uintptr_t>(p);
  const uintptr_t kHuge = 2u << 20;
  const uintptr_t from = (a + kHuge - 1) & ~(kHuge - 1), to = (a + bytes) & ~(kHuge - 1);
  if (to > from) madvise(reinterpret_cast<void*>(from), to - from, MADV_HUGEPAGE);
#else
  (void)p;
  (void)bytes;
#endif
}

// Many samples, each its own, together far larger than any cache: every tap
// a miss, as in a full organ. With mixedCost(), the first half mono.
struct Bank {
  int sampleCount = 256;
  int frameCount = 120000; // 2.5 s at 48 kHz
  std::vector<mp::Pipe> pipes;
  std::vector<mp::SampleBuffer> buffers;

  // The default far larger than any cache; the functional tests take less.
  // int16: samples held as 16-bit counts, as the program holds most sets.
  // huge: the sample memory in 2 MB pages where the system gives them
  // (Linux transparent huge pages), so thousands of voices need fewer TLB
  // entries.
  explicit Bank(int samples = 256, int frames = 120000, bool int16 = false, bool huge = false)
      : sampleCount(samples), frameCount(frames) {
    buffers.reserve(sampleCount);
    pipes.reserve(sampleCount);
    for (int i = 0; i < sampleCount; ++i) {
      mp::SampleBuffer b;
      b.numChannels = mixedCost() && i < sampleCount / 2 ? 1 : 2;
      b.sampleRate = 48000.0;
      b.numFrames = frameCount;
      const auto ch = static_cast<size_t>(b.numChannels);
      const size_t n = static_cast<size_t>(frameCount) * ch;
      const double hz = 110.0 + i * 3.7;
      if (int16) {
        b.pcm16.reserve(n);
        if (huge) adviseHuge(b.pcm16.data(), n * sizeof(int16_t));
        b.pcm16.resize(n);
        b.pcmScale = 1.0f / 32767.0f;
        for (int f = 0; f < frameCount; ++f) {
          const double x = std::sin(2.0 * 3.141592653589793 * hz * f / 48000.0);
          b.pcm16[static_cast<size_t>(f) * ch] = static_cast<int16_t>(x * 32000.0);
          if (ch == 2) b.pcm16[static_cast<size_t>(f) * 2 + 1] = static_cast<int16_t>(x * 28800.0);
        }
      } else {
        b.frames.reserve(n);
        if (huge) adviseHuge(b.frames.data(), n * sizeof(float));
        b.frames.resize(n);
        for (int f = 0; f < frameCount; ++f) {
          const auto x = static_cast<float>(std::sin(2.0 * 3.141592653589793 * hz * f / 48000.0));
          b.frames[static_cast<size_t>(f) * ch] = x;
          if (ch == 2) b.frames[static_cast<size_t>(f) * 2 + 1] = 0.9f * x;
        }
      }
      b.loopStart = frameCount / 2;
      b.loopEnd = frameCount;
      buffers.push_back(std::move(b));

      mp::Pipe pipe;
      pipe.pipeId = static_cast<mp::Id>(1000 + i);
      pipe.midiNote = 36 + (i % 61);
      mp::PipeLayer layer;
      layer.layerId = 1;
      mp::AttackSample a;
      a.id = 11;
      a.sample.sampleId = static_cast<mp::Id>(i + 1);
      layer.attacks.push_back(a);
      pipe.layers.push_back(std::move(layer));
      pipes.push_back(std::move(pipe));
    }
  }
  mp::SampleProvider provider() {
    return [this](mp::Id id) -> const mp::SampleBuffer* {
      const auto i = static_cast<size_t>(id) - 1;
      return i < buffers.size() ? &buffers[i] : nullptr;
    };
  }
};

struct Option {
  std::string name;
  mp::VoiceEngine::ParallelTuning tuning;
  bool realtime = false;
  // Each worker on a processor of its own (Settings: bind the render
  // threads), where the system otherwise places them.
  bool bound = false;
};

struct Times {
  double p50 = 0, p99 = 0, worst = 0; // share of the block's period
  int late = 0;                       // blocks over the period
};

// Threads that keep every core they get busy, at normal priority: the rest
// of a working computer, or a core the system gives the player less of.
class Busy {
public:
  explicit Busy(int n) {
    for (int i = 0; i < n; ++i)
      threads_.emplace_back([this] {
        volatile double x = 1.0;
        while (!stop_.load(std::memory_order_relaxed)) x = x * 1.0000001 + 1e-9;
      });
  }
  ~Busy() {
    stop_.store(true);
    for (auto& t : threads_) t.join();
  }

private:
  std::atomic<bool> stop_{false};
  std::vector<std::thread> threads_;
};

// The faster engine (AVX2, NEON), on unless MP_PAR_SIMD=0: players have had
// it on by default since 0.7.11.
bool simdOn() {
  static const bool on = listFromEnv("MP_PAR_SIMD", {1}).front() != 0;
  return on;
}

// The voices' base playback ratio, in thousandths (MP_PAR_RATIO): 1000 a
// sample at the output's rate, 919 a 44.1 kHz set played at 48 kHz.
double playbackRatio() {
  static const double r = listFromEnv("MP_PAR_RATIO", {1000}).front() / 1000.0;
  return r;
}

// The block, in frames: 256 unless MP_PAR_FRAMES says otherwise.
int blockFrames() {
  static const int frames = listFromEnv("MP_PAR_FRAMES", {256}).front();
  return frames;
}

Times measure(Bank& bank, const Option& opt, int threads, int voices, int buses, int blocks) {
  const int kBlock = blockFrames();
  constexpr double kRate = 48000.0;
  const double period = kBlock / kRate;

  mp::VoiceEngine eng;
  eng.setSimd(simdOn());  // the faster engine, as players have it
  eng.prepare(kRate, voices, 2, kBlock);
  eng.setSampleProvider(bank.provider());
  eng.setBusCount(buses);
  eng.setParallelTuning(opt.tuning);
  if (opt.realtime || opt.bound)
    eng.setWorkerHook([period, rt = opt.realtime, bound = opt.bound] {
      if (rt) mp::realtime::makeRealtime(period);
      if (const int worker = mp::VoiceEngine::currentRenderThread(); bound && worker > 0)
        mp::realtime::bindToSlot(worker);
    });
  if (threads > 1) eng.setRenderThreads(threads, 32);
  if (opt.realtime) mp::realtime::makeRealtime(period);

  for (int i = 0; i < voices; ++i) {
    const int half = bank.sampleCount / 2;
    const auto s = static_cast<size_t>(!mixedCost() ? i % bank.sampleCount
                                       : i < voices * 3 / 4 ? i % half
                                                            : half + i % half);
    mp::VoiceStart st;
    st.pipe = &bank.pipes[s];
    st.layer = &bank.pipes[s].layers[0];
    st.ratio = playbackRatio() + 0.0007 * (i % 89);
    st.gain = 0.001f;
    st.busIndex = i % buses;
    eng.startVoice(st, static_cast<uint64_t>(i + 1));
  }

  std::vector<float> planes(static_cast<size_t>(buses) * 2 * kBlock, 0.0f);
  std::vector<float*> chans(static_cast<size_t>(buses) * 2);
  for (size_t c = 0; c < chans.size(); ++c) chans[c] = planes.data() + c * kBlock;
  std::vector<float* const*> busOut(static_cast<size_t>(buses));
  for (int b = 0; b < buses; ++b) busOut[static_cast<size_t>(b)] = chans.data() + b * 2;

  std::vector<double> took;
  took.reserve(static_cast<size_t>(blocks));
  auto next = Clock::now();
  const auto step = std::chrono::nanoseconds(static_cast<int64_t>(period * 1e9));
  for (int k = -30; k < blocks; ++k) {
    next += step;
    waitUntil(next);
    std::fill(planes.begin(), planes.end(), 0.0f);
    const auto t0 = Clock::now();
    eng.alertWorkers();
    busyFor(std::chrono::microseconds(150));
    eng.beginBlock(kBlock);
    if (buses == 1)
      eng.render(chans.data(), 2, kBlock);
    else
      eng.renderBuses(busOut.data(), buses, 2, kBlock, -1);
    const double s = std::chrono::duration<double>(Clock::now() - t0).count();
    if (k >= 0) took.push_back(s / period);
  }
  if (opt.realtime) mp::realtime::makeNormal();

  Times t;
  for (const double x : took)
    if (x > 1.0) ++t.late;
  std::sort(took.begin(), took.end());
  t.p50 = took[took.size() / 2];
  t.p99 = took[std::min(took.size() - 1, took.size() * 99 / 100)];
  t.worst = took.back();
  return t;
}

class ParallelOptionsPerfTest final : public mp::test::Test {
public:
  ParallelOptionsPerfTest() : Test("perf.voice.parallel-options", Category::Perf) {}

  void run() override {
    const int hw = static_cast<int>(std::max(2u, std::thread::hardware_concurrency()));
    const auto voiceCounts = listFromEnv("MP_PAR_VOICES", {1000, 3000});
    const auto threadCounts = listFromEnv("MP_PAR_THREADS", {hw});
    const auto busCounts = listFromEnv("MP_PAR_BUSES", {1, 8});
    const int blocks = listFromEnv("MP_PAR_BLOCKS", {200}).front();
    const bool quick = std::getenv("MP_PAR_QUICK") != nullptr;

    const bool full = std::getenv("MP_PAR_FULL") != nullptr;
    struct Wake {
      const char* name;
      bool early;
      int prewake;
    };
    const std::vector<Wake> wakes = {
        {"woken at hand-out", false, 0}, {"alerted early", true, 0}, {"up 500 us ahead", false, 500},
        {"alerted + up ahead", true, 500}};
    // The sweep (MP_PAR_SWEEP): every combination of the lists below, which
    // MP_PAR_CHUNKS (0 = fixed shares) and MP_PAR_SPINS (worker,barrier
    // pairs: "0,0,40,150") can set.
    const bool sweep = std::getenv("MP_PAR_SWEEP") != nullptr;
    const auto chunks = listFromEnv("MP_PAR_CHUNKS", sweep ? std::vector<int>{0, 4, 8, 16, 32, 64}
                                                           : std::vector<int>{0, 4, 16, 64});
    const auto spinList = listFromEnv("MP_PAR_SPINS", sweep ? std::vector<int>{0, 0, 10, 50, 40, 150, 100, 300,
                                                                               200, 500, 500, 1000}
                                                            : std::vector<int>{0, 0, 40, 150, 200, 500});
    std::vector<std::pair<int, int>> spins;
    for (size_t i = 0; i + 1 < spinList.size(); i += 2) spins.emplace_back(spinList[i], spinList[i + 1]);
    // The engine's own defaults, so "(today)" follows them.
    const mp::VoiceEngine::ParallelTuning def;
    const int defChunk = def.dynamic ? def.chunk : 0;
    std::vector<Option> options;
    for (const int chunk : chunks)
      for (const auto& spin : spins)
        for (const bool atomicWait : {false, true})
          for (const auto& wake : wakes)
            for (const bool rt : {false, true})
              for (const bool bound : {false, true}) {
              const bool today = chunk == defChunk && spin.first == def.workerSpinUs &&
                                 spin.second == def.barrierSpinUs && atomicWait == def.atomicWait &&
                                 wake.early == def.earlyWake && wake.prewake == def.prewakeUs && !rt && !bound;
              const bool plain = spin.first == 40 && !atomicWait && !wake.early && wake.prewake == 0 && !rt && !bound;
              if (bound && !sweep && !full) continue;
              if (bound && !mp::realtime::bindingSupported()) continue;
              // Chunks of 4 and 64 against the default of everything else,
              // unless asked for in full.
              if (!full && !sweep && (chunk == 4 || chunk == 64) && !plain) continue;
              if (quick && !(today || (chunk == 16 && plain))) continue;
              Option o;
              o.tuning.dynamic = chunk > 0;
              if (chunk > 0) o.tuning.chunk = chunk;
              o.tuning.workerSpinUs = spin.first;
              o.tuning.barrierSpinUs = spin.second;
              o.tuning.atomicWait = atomicWait;
              o.tuning.earlyWake = wake.early;
              o.tuning.prewakeUs = wake.prewake;
              o.realtime = rt;
              o.bound = bound;
              o.name = std::string(chunk > 0 ? "chunks of " + std::to_string(chunk) : "fixed shares") + ", spin " +
                       std::to_string(spin.first) + "/" + std::to_string(spin.second) + ", " +
                       (atomicWait ? "atomic" : "lock") + ", " + wake.name + (rt ? ", real-time" : "") +
                       (bound ? ", bound" : "") +
                       (today ? " (today)" : "");
              options.push_back(o);
            }

    Bank bank;
    std::printf("        %d logical processors; block %d at 48 kHz (%.0f us), paced; times as %% of the block\n", hw,
                blockFrames(), blockFrames() / 48000.0 * 1e6);
    // MP_PAR_LOAD: 0 a quiet machine, 1 half its threads busy beside.
    for (const int loaded : listFromEnv("MP_PAR_LOAD", {0, 1})) {
      const int busy = loaded ? hw / 2 : 0;
      std::unique_ptr<Busy> load;
      if (busy > 0) load = std::make_unique<Busy>(busy);
      for (const int buses : busCounts)
        for (const int voices : voiceCounts) {
          std::printf("        -- %d voices, %d bus%s, %s --\n", voices, buses, buses == 1 ? "" : "es",
                      busy > 0 ? (std::to_string(busy) + " busy threads beside").c_str() : "quiet machine");
          const Times one = measure(bank, options.front(), 1, voices, buses, blocks / 3);
          std::printf("        %-87s p50 %6.1f  p99 %6.1f  worst %6.1f  late %d\n", "one thread", one.p50 * 100,
                      one.p99 * 100, one.worst * 100, one.late);
          for (const int threads : threadCounts)
            for (const auto& o : options) {
              const Times t = measure(bank, o, threads, voices, buses, blocks);
              std::printf("        %2d threads, %-75s p50 %6.1f  p99 %6.1f  worst %6.1f  late %d\n", threads,
                          o.name.c_str(), t.p50 * 100, t.p99 * 100, t.worst * 100, t.late);
              std::fflush(stdout);
            }
        }
    }
    MP_CHECK(!options.empty(), "options were measured");
  }
};

static ParallelOptionsPerfTest g_parallelOptions;

// The most voices each way of sharing keeps inside the block: found by
// halving, a count fitting when no block of the run is late and the 99th
// percentile leaves a fifth of the block spare (MP_POLY_P99, in percent).
// Block size from MP_PAR_FRAMES, threads from MP_PAR_THREADS (all of them by
// default), load from MP_PAR_LOAD, buses from MP_PAR_BUSES.
class MaxPolyphonyPerfTest final : public mp::test::Test {
public:
  MaxPolyphonyPerfTest() : Test("perf.voice.max-polyphony", Category::Perf) {}
  void run() override {
    const int hw = static_cast<int>(std::max(2u, std::thread::hardware_concurrency()));
    const auto threadCounts = listFromEnv("MP_PAR_THREADS", {hw});
    const int buses = listFromEnv("MP_PAR_BUSES", {1}).front();
    const int blocks = listFromEnv("MP_PAR_BLOCKS", {200}).front();
    const double p99Limit = listFromEnv("MP_POLY_P99", {80}).front() / 100.0;

    const mp::VoiceEngine::ParallelTuning def;
    std::vector<Option> options;
    const auto add = [&](const std::string& name, int chunk, int workerSpin, int barrierSpin, bool atomicWait,
                         bool early, int prewake, bool rt) {
      Option o;
      o.tuning.dynamic = chunk > 0;
      if (chunk > 0) o.tuning.chunk = chunk;
      o.tuning.workerSpinUs = workerSpin;
      o.tuning.barrierSpinUs = barrierSpin;
      o.tuning.atomicWait = atomicWait;
      o.tuning.earlyWake = early;
      o.tuning.prewakeUs = prewake;
      o.realtime = rt;
      o.name = name;
      options.push_back(o);
    };
    add("today", def.dynamic ? def.chunk : 0, def.workerSpinUs, def.barrierSpinUs, def.atomicWait, def.earlyWake,
        def.prewakeUs, false);
    add("today, real-time", def.dynamic ? def.chunk : 0, def.workerSpinUs, def.barrierSpinUs, def.atomicWait,
        def.earlyWake, def.prewakeUs, true);
    for (const int chunk : {0, 4, 8, 16, 32})
      for (const auto& spin : std::vector<std::pair<int, int>>{{0, 0}, {40, 150}, {200, 500}, {500, 1000}})
        for (const bool atomicWait : {false, true})
          for (const bool rt : {false, true})
            add(std::string(chunk > 0 ? "chunks of " + std::to_string(chunk) : "fixed shares") + ", spin " +
                    std::to_string(spin.first) + "/" + std::to_string(spin.second) + ", " +
                    (atomicWait ? "atomic" : "lock") + (rt ? ", real-time" : ""),
                chunk, spin.first, spin.second, atomicWait, false, 0, rt);
    // The heaviest voices handed out first, at today's spins.
    for (const int chunk : {16, 32, 64})
      for (const bool rt : {false, true}) {
        add("chunks of " + std::to_string(chunk) + ", heavy first" + (rt ? ", real-time" : ""), chunk,
            def.workerSpinUs, def.barrierSpinUs, def.atomicWait, false, 0, rt);
        options.back().tuning.heavyFirst = true;
      }
    // No fixed chunk or thread gate: planned from the measured costs.
    for (const bool rt : {false, true}) {
      add(std::string("guided") + (rt ? ", real-time" : ""), def.chunk, def.workerSpinUs, def.barrierSpinUs,
          def.atomicWait, false, 0, rt);
      options.back().tuning.guided = true;
    }
    if (const char* only = std::getenv("MP_POLY_ONLY_TODAY"); only != nullptr) options.resize(2);
    // MP_POLY_MATCH: only the options whose name holds it, and today's.
    if (const char* match = std::getenv("MP_POLY_MATCH"); match != nullptr && *match != 0)
      options.erase(std::remove_if(options.begin() + 1, options.end(),
                                   [match](const Option& o) { return o.name.find(match) == std::string::npos; }),
                    options.end());
    // Each again with every worker bound to a processor of its own.
    if (mp::realtime::bindingSupported()) {
      const size_t n = options.size();
      for (size_t i = 0; i < n; ++i) {
        Option o = options[i];
        o.bound = true;
        o.name += ", bound";
        options.push_back(o);
      }
    }

    const int loaded = listFromEnv("MP_PAR_LOAD", {0}).front();
    std::unique_ptr<Busy> load;
    if (loaded) load = std::make_unique<Busy>(hw / 2);

    Bank bank;
    std::printf("        %d logical processors; block %d at 48 kHz (%.0f us); %s; fits: no late block, p99 under "
                "%.0f%%\n",
                hw, blockFrames(), blockFrames() / 48000.0 * 1e6,
                loaded ? "half the threads busy beside" : "quiet machine", p99Limit * 100);
    const auto fits = [&](const Option& o, int threads, int voices, Times& t) {
      t = measure(bank, o, threads, voices, buses, blocks);
      return t.late == 0 && t.p99 <= p99Limit;
    };
    const auto search = [&](const Option& o, int threads) {
      int lo = 0, hi = 64; // lo fits (0 always does), hi is the next to try
      Times t;
      while (hi <= 32768 && fits(o, threads, hi, t)) {
        lo = hi;
        hi *= 2;
      }
      while (hi - lo > std::max(16, lo / 50)) { // to 2%
        const int mid = (lo + hi) / 2;
        if (fits(o, threads, mid, t))
          lo = mid;
        else
          hi = mid;
      }
      return lo;
    };
    std::printf("        %-60s max voices %6d\n", "one thread, today", search(options.front(), 1));
    for (const int threads : threadCounts)
      for (const auto& o : options) {
        std::printf("        %2d threads, %-48s max voices %6d\n", threads, o.name.c_str(), search(o, threads));
        std::fflush(stdout);
      }
    MP_CHECK(!options.empty(), "options were measured");
  }
};

static MaxPolyphonyPerfTest g_maxPolyphony;

// The memory side (perf.voice.memory): the most voices in time with each
// sample format (MP_MEM_FORMATS: 0 float, 1 int16), prefetch distance and
// lines (MP_MEM_PREFETCH: distance,lines pairs, 0,0 off), huge pages
// (MP_MEM_HUGE: 0,1; Linux) and quick sleep (MP_MEM_QUICK: 0,1). Real-time
// render threads on, every logical processor.
class MemoryOptionsPerfTest final : public mp::test::Test {
public:
  MemoryOptionsPerfTest() : Test("perf.voice.memory", Category::Perf) {}
  void run() override {
    const int hw = static_cast<int>(std::max(2u, std::thread::hardware_concurrency()));
    const int threads = listFromEnv("MP_PAR_THREADS", {hw}).front();
    const int blocks = listFromEnv("MP_PAR_BLOCKS", {150}).front();
    const double p99Limit = listFromEnv("MP_POLY_P99", {80}).front() / 100.0;
    const auto formats = listFromEnv("MP_MEM_FORMATS", {0, 1});
    const auto pf = listFromEnv("MP_MEM_PREFETCH", {0, 0, 1, 2, 2, 2, 4, 2, 8, 2, 4, 4, 16, 2});
    const auto huges = listFromEnv("MP_MEM_HUGE", {0});
    const auto quicks = listFromEnv("MP_MEM_QUICK", {0, 1});
    std::printf("        %d threads; block %d at 48 kHz\n", threads, blockFrames());
    for (const int huge : huges)
      for (const int format : formats) {
        Bank bank(listFromEnv("MP_MEM_SAMPLES", {256}).front(), listFromEnv("MP_MEM_FRAMES", {120000}).front(),
                  format != 0, huge != 0);
        for (const int quick : quicks)
          for (size_t k = 0; k + 1 < pf.size(); k += 2) {
            Option o;
            o.realtime = true;
            if (quick) {
              o.tuning.workerSpinUs = 0;
              o.tuning.barrierSpinUs = 0;
              o.tuning.atomicWait = true;
            }
            o.tuning.prefetch = pf[k];
            o.tuning.prefetchLines = pf[k + 1];
            const auto fits = [&](int voices) {
              const Times t = measure(bank, o, threads, voices, 1, blocks);
              return t.late == 0 && t.p99 <= p99Limit;
            };
            int lo = 0, hi = 64;
            while (hi <= 32768 && fits(hi)) {
              lo = hi;
              hi *= 2;
            }
            while (hi - lo > std::max(16, lo / 50)) {
              const int mid = (lo + hi) / 2;
              (fits(mid) ? lo : hi) = mid;
            }
            std::printf("        %s%s, %s, prefetch %2d/%d  max voices %6d\n", format ? "int16" : "float",
                        huge ? ", huge pages" : "", quick ? "quick sleep" : "today's waits", pf[k], pf[k + 1], lo);
            std::fflush(stdout);
          }
      }
    MP_CHECK(true, "measured");
  }
};

static MemoryOptionsPerfTest g_memoryOptions;

// Where a voice's time goes (perf.voice.cost): nanoseconds a voice-frame for
// the whole engine on one thread, against the interpolation kernel alone on
// the same samples, positions and ratios.
class VoiceCostPerfTest final : public mp::test::Test {
public:
  VoiceCostPerfTest() : Test("perf.voice.cost", Category::Perf) {}
  void run() override {
    const int voices = listFromEnv("MP_COST_VOICES", {600}).front();
    const int blocks = 300;
    const int kBlock = blockFrames();
    for (const int format : listFromEnv("MP_MEM_FORMATS", {0, 1})) {
      Bank bank(256, 120000, format != 0, false);
      std::vector<float> l(static_cast<size_t>(kBlock)), r(static_cast<size_t>(kBlock));
      float* chans[2] = {l.data(), r.data()};
      // The engine.
      mp::VoiceEngine eng;
      eng.setSimd(simdOn());  // the faster engine, as players have it
      eng.prepare(48000.0, voices, 2, kBlock);
      eng.setSampleProvider(bank.provider());
      for (int i = 0; i < voices; ++i) {
        const auto s = static_cast<size_t>(i % bank.sampleCount);
        mp::VoiceStart st;
        st.pipe = &bank.pipes[s];
        st.layer = &bank.pipes[s].layers[0];
        st.ratio = playbackRatio() + 0.0007 * (i % 89);
        st.gain = 0.001f;
        eng.startVoice(st, static_cast<uint64_t>(i + 1));
      }
      for (int k = 0; k < 20; ++k) {
        eng.beginBlock(kBlock);
        eng.render(chans, 2, kBlock);
      }
      auto t0 = Clock::now();
      for (int k = 0; k < blocks; ++k) {
        std::fill(l.begin(), l.end(), 0.0f);
        std::fill(r.begin(), r.end(), 0.0f);
        eng.beginBlock(kBlock);
        eng.render(chans, 2, kBlock);
      }
      const double engNs = std::chrono::duration<double, std::nano>(Clock::now() - t0).count() /
                           (static_cast<double>(blocks) * voices * kBlock);
      // The kernel alone.
      const auto isa = mp::simd::detect();
      std::vector<double> cursor(static_cast<size_t>(voices), 0.0);
      t0 = Clock::now();
      for (int k = 0; k < blocks; ++k)
        for (int i = 0; i < voices; ++i) {
          const auto& b = bank.buffers[static_cast<size_t>(i % bank.sampleCount)];
          const double ratio = playbackRatio() + 0.0007 * (i % 89);
          double& c = cursor[static_cast<size_t>(i)];
          if (c + ratio * kBlock + 8 >= static_cast<double>(b.numFrames)) c = 1.0;
          c = format ? mp::simd::renderRun(isa, b.pcm16.data(), b.numChannels, c, ratio, 0.001f, chans, 2, 0, kBlock)
                     : mp::simd::renderRun(isa, b.frames.data(), b.numChannels, c, ratio, 0.001f, chans, 2, 0, kBlock);
        }
      const double kerNs = std::chrono::duration<double, std::nano>(Clock::now() - t0).count() /
                           (static_cast<double>(blocks) * voices * kBlock);
      std::printf("        %s, %d voices, block %d: engine %.2f ns a voice-frame, kernel %.2f ns (%s)\n",
                  format ? "int16" : "float", voices, kBlock, engNs, kerNs, mp::simd::isaName(isa));
      std::fflush(stdout);
    }
    MP_CHECK(true, "measured");
  }
};

static VoiceCostPerfTest g_voiceCost;

// A surround organ: several output pairs, each with effects of its own on
// the audio thread (enclosures, EQ, filters, a room). Rendered a job per
// pair, as the player does, against one job for every pair.
class PairsOneJobPerfTest final : public mp::test::Test {
public:
  PairsOneJobPerfTest() : Test("perf.voice.pairs-one-job", Category::Perf) {}

  static Times run(Bank& bank, const mp::VoiceEngine::ParallelTuning& tuning, int threads, int voices, int pairs,
                   int buses, bool oneJob, int effectsUs, int blocks) {
    constexpr int kBlock = 256;
    constexpr double kRate = 48000.0;
    const double period = kBlock / kRate;
    mp::VoiceEngine eng;
    eng.setSimd(simdOn());  // the faster engine, as players have it
    eng.prepare(kRate, voices, 2, kBlock);
    eng.setSampleProvider(bank.provider());
    eng.setBusCount(oneJob ? pairs * buses : buses);
    eng.setParallelTuning(tuning);
    if (threads > 1) eng.setRenderThreads(threads, 32);
    for (int i = 0; i < voices; ++i) {
      const auto s = static_cast<size_t>(i % bank.sampleCount);
      mp::VoiceStart st;
      st.pipe = &bank.pipes[s];
      st.layer = &bank.pipes[s].layers[0];
      st.ratio = 1.0 + 0.0007 * (i % 89);
      st.gain = 0.001f;
      st.mixBus = i % pairs;
      st.busIndex = (i / pairs) % buses;
      eng.startVoice(st, static_cast<uint64_t>(i + 1));
    }
    const int slots = pairs * buses;
    std::vector<float> planes(static_cast<size_t>(slots) * 2 * kBlock, 0.0f);
    std::vector<float*> chans(static_cast<size_t>(slots) * 2);
    for (size_t c = 0; c < chans.size(); ++c) chans[c] = planes.data() + c * kBlock;
    std::vector<float* const*> busOut(static_cast<size_t>(slots));
    for (int b = 0; b < slots; ++b) busOut[static_cast<size_t>(b)] = chans.data() + b * 2;

    std::vector<double> took;
    auto next = Clock::now();
    const auto step = std::chrono::nanoseconds(static_cast<int64_t>(period * 1e9));
    for (int k = -30; k < blocks; ++k) {
      next += step;
      waitUntil(next);
      std::fill(planes.begin(), planes.end(), 0.0f);
      const auto t0 = Clock::now();
      eng.alertWorkers();
      busyFor(std::chrono::microseconds(150));
      eng.beginBlock(kBlock);
      if (oneJob) {
        eng.renderBuses(busOut.data(), slots, 2, kBlock, -1, pairs);
        for (int p = 0; p < pairs; ++p) busyFor(std::chrono::microseconds(effectsUs));
      } else {
        for (int p = 0; p < pairs; ++p) {
          eng.renderBuses(busOut.data() + p * buses, buses, 2, kBlock, p);
          busyFor(std::chrono::microseconds(effectsUs));
        }
      }
      const double sec = std::chrono::duration<double>(Clock::now() - t0).count();
      if (k >= 0) took.push_back(sec / period);
    }
    Times t;
    for (const double x : took)
      if (x > 1.0) ++t.late;
    std::sort(took.begin(), took.end());
    t.p50 = took[took.size() / 2];
    t.p99 = took[std::min(took.size() - 1, took.size() * 99 / 100)];
    t.worst = took.back();
    return t;
  }

  void run() override {
    const int hw = static_cast<int>(std::max(2u, std::thread::hardware_concurrency()));
    const auto voiceCounts = listFromEnv("MP_PAR_VOICES", {1000, 3000});
    const int blocks = listFromEnv("MP_PAR_BLOCKS", {200}).front();
    Bank bank;
    mp::VoiceEngine::ParallelTuning today;
    mp::VoiceEngine::ParallelTuning chunks;
    chunks.dynamic = true;
    chunks.earlyWake = true;
    std::printf("        %d threads; 4 pairs of 2 buses, 100 us of effects a pair; %% of the block\n", hw);
    for (const int voices : voiceCounts)
      for (const bool oneJob : {false, true})
        for (const bool dyn : {false, true}) {
          const Times t = run(bank, dyn ? chunks : today, hw, voices, 4, 2, oneJob, 100, blocks);
          std::printf("        %5d voices, %-12s %-28s p50 %6.1f  p99 %6.1f  worst %6.1f  late %d\n", voices,
                      oneJob ? "one job" : "job per pair", dyn ? "chunks of 16, alerted early" : "fixed shares (today)",
                      t.p50 * 100, t.p99 * 100, t.worst * 100, t.late);
          std::fflush(stdout);
        }
    MP_CHECK(true, "measured");
  }
};

static PairsOneJobPerfTest g_pairsOneJob;

// Every pair at once renders what a call per pair renders.
class PairsOneJobAgreeTest final : public mp::test::Test {
public:
  PairsOneJobAgreeTest() : Test("functional.voice.pairs-one-job-agree", Category::Functional) {}
  static std::vector<float> render(Bank& bank, bool oneJob, int threads, bool dynamic) {
    constexpr int kBlock = 128, kVoices = 600, kPairs = 3, kBuses = 2, kBlocks = 10;
    mp::VoiceEngine eng;
    eng.prepare(48000.0, kVoices, 2, kBlock);
    eng.setSampleProvider(bank.provider());
    eng.setBusCount(oneJob ? kPairs * kBuses : kBuses);
    mp::VoiceEngine::ParallelTuning t;
    t.dynamic = dynamic;
    eng.setParallelTuning(t);
    if (threads > 1) eng.setRenderThreads(threads, 8);
    for (int i = 0; i < kVoices; ++i) {
      const auto s = static_cast<size_t>(i % bank.sampleCount);
      mp::VoiceStart st;
      st.pipe = &bank.pipes[s];
      st.layer = &bank.pipes[s].layers[0];
      st.ratio = 1.0 + 0.0007 * (i % 89);
      st.gain = 0.001f;
      st.mixBus = i % kPairs;
      st.busIndex = (i / kPairs) % kBuses;
      eng.startVoice(st, static_cast<uint64_t>(i + 1));
    }
    const int slots = kPairs * kBuses;
    std::vector<float> planes(static_cast<size_t>(slots) * 2 * kBlock), all;
    std::vector<float*> chans(static_cast<size_t>(slots) * 2);
    for (size_t c = 0; c < chans.size(); ++c) chans[c] = planes.data() + c * kBlock;
    std::vector<float* const*> busOut(static_cast<size_t>(slots));
    for (int b = 0; b < slots; ++b) busOut[static_cast<size_t>(b)] = chans.data() + b * 2;
    for (int k = 0; k < kBlocks; ++k) {
      std::fill(planes.begin(), planes.end(), 0.0f);
      eng.beginBlock(kBlock);
      if (oneJob)
        eng.renderBuses(busOut.data(), slots, 2, kBlock, -1, kPairs);
      else
        for (int p = 0; p < kPairs; ++p) eng.renderBuses(busOut.data() + p * kBuses, kBuses, 2, kBlock, p);
      all.insert(all.end(), planes.begin(), planes.end());
    }
    return all;
  }
  void run() override {
    Bank bank(64, 24000);
    const auto ref = render(bank, false, 1, false);
    double peak = 0.0;
    for (const float x : ref) peak = std::max(peak, static_cast<double>(std::fabs(x)));
    MP_CHECK(peak > 0.01, "the pairs sound");
    for (const int threads : {1, 4})
      for (const bool dynamic : {false, true}) {
        const auto one = render(bank, true, threads, dynamic);
        double diff = 0.0;
        for (size_t i = 0; i < ref.size(); ++i) diff = std::max(diff, static_cast<double>(std::fabs(ref[i] - one[i])));
        MP_CHECK(diff < 1e-4 * peak, "one job, " + std::to_string(threads) + " threads" +
                                         (dynamic ? ", chunks" : "") + ": as a call per pair, off by " +
                                         std::to_string(diff));
      }
  }
};

static PairsOneJobAgreeTest g_pairsOneJobAgree;

// Every option renders what one thread renders: the same voices, summed in
// another order, so equal to rounding.
class ParallelOptionsAgreeTest final : public mp::test::Test {
public:
  ParallelOptionsAgreeTest() : Test("functional.voice.parallel-options-agree", Category::Functional) {}

  static std::vector<float> render(Bank& bank, const mp::VoiceEngine::ParallelTuning& tuning, int threads,
                                   int buses) {
    constexpr int kBlock = 128, kVoices = 600, kBlocks = 12;
    mp::VoiceEngine eng;
    eng.prepare(48000.0, kVoices, 2, kBlock);
    eng.setSampleProvider(bank.provider());
    eng.setBusCount(buses);
    eng.setParallelTuning(tuning);
    if (threads > 1) eng.setRenderThreads(threads, 8);
    for (int i = 0; i < kVoices; ++i) {
      const auto s = static_cast<size_t>(i % bank.sampleCount);
      mp::VoiceStart st;
      st.pipe = &bank.pipes[s];
      st.layer = &bank.pipes[s].layers[0];
      st.ratio = 1.0 + 0.0007 * (i % 89);
      st.gain = 0.001f;
      st.busIndex = i % buses;
      eng.startVoice(st, static_cast<uint64_t>(i + 1));
    }
    std::vector<float> all;
    std::vector<float> planes(static_cast<size_t>(buses) * 2 * kBlock);
    std::vector<float*> chans(static_cast<size_t>(buses) * 2);
    for (size_t c = 0; c < chans.size(); ++c) chans[c] = planes.data() + c * kBlock;
    std::vector<float* const*> busOut(static_cast<size_t>(buses));
    for (int b = 0; b < buses; ++b) busOut[static_cast<size_t>(b)] = chans.data() + b * 2;
    for (int k = 0; k < kBlocks; ++k) {
      std::fill(planes.begin(), planes.end(), 0.0f);
      eng.alertWorkers();
      eng.beginBlock(kBlock);
      if (buses == 1)
        eng.render(chans.data(), 2, kBlock);
      else
        eng.renderBuses(busOut.data(), buses, 2, kBlock, -1);
      all.insert(all.end(), planes.begin(), planes.end());
    }
    return all;
  }

  void run() override {
    // Chunks of 16 by default: on the box they kept several outputs at the
    // one-output time, where fixed shares took twice as long.
    MP_CHECK(mp::VoiceEngine::ParallelTuning{}.dynamic && mp::VoiceEngine::ParallelTuning{}.chunk == 16,
             "the render threads take chunks of 16 voices by default");
    Bank bank(64, 24000);
    for (const int buses : {1, 5}) {
      const auto one = render(bank, {}, 1, buses);
      double peak = 0.0;
      for (const float x : one) peak = std::max(peak, static_cast<double>(std::fabs(x)));
      MP_CHECK(peak > 0.01, "the voices sound, " + std::to_string(buses) + " buses");
      for (const bool dynamic : {false, true})
        for (const bool atomicWait : {false, true})
          for (const int spin : {0, 40})
            for (const int wake : {0, 1, 2})
              for (const int heavy : {0, 1, 2}) {
            if (heavy && !dynamic) continue;
            mp::VoiceEngine::ParallelTuning t;
            t.heavyFirst = heavy == 1;
            t.guided = heavy == 2;
            t.earlyWake = wake == 1;
            t.prewakeUs = wake == 2 ? 300 : 0;
            t.dynamic = dynamic;
            t.chunk = 7;
            t.atomicWait = atomicWait;
            t.workerSpinUs = spin;
            t.barrierSpinUs = spin;
            t.prefetch = wake == 1 ? 4 : 0;  // prefetch changes no sample
            const auto many = render(bank, t, 4, buses);
            double diff = 0.0;
            for (size_t i = 0; i < one.size(); ++i)
              diff = std::max(diff, static_cast<double>(std::fabs(one[i] - many[i])));
            MP_CHECK(diff < 1e-4 * peak, std::string(dynamic ? "dynamic" : "fixed") +
                                             (atomicWait ? ", atomic" : ", lock") + ", spin " +
                                             std::to_string(spin) + ", wake " + std::to_string(wake) + (heavy == 1 ? ", heavy first" : heavy == 2 ? ", guided" : "") +
                                             ", " + std::to_string(buses) +
                                             " buses: as one thread renders, off by " + std::to_string(diff));
          }
    }
  }
};

static ParallelOptionsAgreeTest g_parallelOptionsAgree;

// Voices counted as Hauptwerk counts its polyphony: every sample sounding. A
// note crossfading from its attack into its release plays two, and counts
// two until the crossfade ends.
class VoiceCountCrossfadeTest final : public mp::test::Test {
public:
  VoiceCountCrossfadeTest() : Test("functional.voice.count-crossfade-twice", Category::Functional) {}
  void run() override {
    Bank bank(2, 24000);
    mp::SampleBuffer release = bank.buffers[1];
    release.loopStart = release.loopEnd = 0;
    mp::Pipe pipe = bank.pipes[0];
    mp::ReleaseSample r;
    r.id = 21;
    r.sample.sampleId = 9999;
    r.releaseCrossfadeMs = 50.0; // 2400 frames: nine blocks of 256
    pipe.layers[0].releases.push_back(r);
    const auto own = bank.provider();
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 16, 2, 256);
    eng.setSampleProvider([&](mp::Id id) -> const mp::SampleBuffer* { return id == 9999 ? &release : own(id); });
    mp::VoiceStart st;
    st.pipe = &pipe;
    st.layer = &pipe.layers[0];
    eng.startVoice(st, 1);
    std::vector<float> l(256), rr(256);
    float* out[2] = {l.data(), rr.data()};
    for (int i = 0; i < 4; ++i) eng.render(out, 2, 256);
    MP_CHECK(eng.stats().activeVoices == 1, "a held note is one voice, got " + std::to_string(eng.stats().activeVoices));
    eng.noteOff(1, {});
    eng.render(out, 2, 256);
    eng.render(out, 2, 256);
    MP_CHECK(eng.stats().activeVoices == 2,
             "crossfading into its release, two, got " + std::to_string(eng.stats().activeVoices));
    for (int i = 0; i < 12; ++i) eng.render(out, 2, 256);
    MP_CHECK(eng.stats().activeVoices == 1,
             "the release alone after the crossfade, one, got " + std::to_string(eng.stats().activeVoices));
  }
};

static VoiceCountCrossfadeTest g_voiceCountCrossfade;

} // namespace
