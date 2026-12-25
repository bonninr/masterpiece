// The live statistics (#1421): the render threads' busy time and the voices
// by phase, counted only while the statistics window is open; the slowest
// blocks read from a histogram of block times; the load of each core and the
// memory of the program and the computer.
#include "MpTest.h"

#ifdef MP_TEST_HAS_SAMPLER

#include "../src/mp_sampler/VoiceEngine.h"
#ifdef MP_TEST_HAS_AUDIO
#include "../src/mp_audio/LiveStats.h"
#include "../src/mp_audio/SystemStats.h"
#endif

#include <array>
#include <chrono>
#include <cmath>
#include <numeric>
#include <string>
#include <thread>
#include <vector>

using mp::test::Category;

namespace {

struct SmallBank {
  std::vector<mp::Pipe> pipes;
  std::vector<mp::SampleBuffer> buffers;
  explicit SmallBank(int count = 32, int frames = 48000) {
    buffers.reserve(static_cast<size_t>(count));
    pipes.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) {
      mp::SampleBuffer b;
      b.numChannels = 2;
      b.sampleRate = 48000.0;
      b.numFrames = frames;
      b.frames.resize(static_cast<size_t>(frames) * 2);
      for (int f = 0; f < frames; ++f) {
        const auto x = static_cast<float>(std::sin(2.0 * 3.141592653589793 * (110.0 + i * 5.0) * f / 48000.0));
        b.frames[static_cast<size_t>(f) * 2] = x;
        b.frames[static_cast<size_t>(f) * 2 + 1] = x;
      }
      b.loopStart = frames / 2;
      b.loopEnd = frames;
      buffers.push_back(std::move(b));
      mp::Pipe pipe;
      pipe.pipeId = static_cast<mp::Id>(1000 + i);
      pipe.midiNote = 36 + i;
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

class LiveStatsTest final : public mp::test::Test {
public:
  LiveStatsTest() : Test("functional.diagnostics.live-stats", Category::Functional) {}

  void run() override {
    constexpr int kBlock = 256;
    constexpr int kVoices = 200;
    SmallBank bank;
    mp::VoiceEngine eng;
    eng.prepare(48000.0, kVoices, 2, kBlock);
    eng.setSampleProvider(bank.provider());
    eng.setRenderThreads(4, 8);
    for (int i = 0; i < kVoices; ++i) {
      const auto s = static_cast<size_t>(i) % bank.pipes.size();
      mp::VoiceStart st;
      st.pipe = &bank.pipes[s];
      st.layer = &bank.pipes[s].layers[0];
      st.gain = 0.001f;
      eng.startVoice(st, static_cast<uint64_t>(i + 1));
    }
    std::vector<float> l(kBlock), r(kBlock);
    float* out[2] = {l.data(), r.data()};
    auto blocks = [&](int n) {
      for (int k = 0; k < n; ++k) {
        eng.beginBlock(kBlock);
        eng.render(out, 2, kBlock);
      }
    };

    // Off: nothing timed.
    blocks(40);
    auto busy = eng.threadBusyNs();
    MP_CHECK(static_cast<int>(busy.size()) == eng.renderThreads() - 1,
             "one figure for each render worker: " + std::to_string(busy.size()));
    MP_CHECK(std::accumulate(busy.begin(), busy.end(), int64_t{0}) == 0, "no time taken while the statistics are off");

    // On: the workers' time is counted. The audio thread waits for no worker
    // that has taken nothing yet, and on a busy computer they may wake late.
    eng.setTiming(true);
    const auto worked = [&eng] {
      const auto ns = eng.threadBusyNs();
      return std::accumulate(ns.begin(), ns.end(), int64_t{0});
    };
    blocks(80);
    for (int k = 0; k < 400 && worked() == 0; ++k) blocks(10);
    MP_CHECK(worked() > 0, "the workers' busy time while on");

    const auto phases = eng.countPhases();
    MP_CHECK(phases.attack + phases.loop + phases.release == kVoices,
             "every sounding voice counted once by phase: " + std::to_string(phases.attack) + "/" +
                 std::to_string(phases.loop) + "/" + std::to_string(phases.release));

#ifdef MP_TEST_HAS_AUDIO
    // The slowest blocks from the histogram: 5% steps, the last for late ones.
    std::array<int64_t, mp::kLoadBuckets> hist{};
    hist[2] = 98;  // 10-15%
    hist[8] = 1;   // 40-45%
    hist[20] = 1;  // late
    MP_CHECK(mp::loadPercentile(hist, 0.5) == 15.0, "the median block: " + std::to_string(mp::loadPercentile(hist, 0.5)));
    MP_CHECK(mp::loadPercentile(hist, 0.99) == 45.0, "the slowest 1 in 100: " + std::to_string(mp::loadPercentile(hist, 0.99)));
    MP_CHECK(mp::loadPercentile(hist, 1.0) > 100.0, "a late block reads as over 100%");
    std::array<int64_t, mp::kLoadBuckets> none{};
    MP_CHECK(mp::loadPercentile(none, 0.99) == 0.0, "no blocks, no load");
    MP_CHECK(mp::loadBucket(0) == 0 && mp::loadBucket(149) == 2 && mp::loadBucket(999) == 19 &&
                 mp::loadBucket(1000) == 20 && mp::loadBucket(5000) == 20,
             "the buckets of block times in permille");

    // The computer: every core, and memory.
    const auto a = mp::readSystemStats();
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    const auto b = mp::readSystemStats();
#if defined(_WIN32) || defined(__linux__) || defined(__APPLE__)
    MP_CHECK(!b.cores.empty(), "the cores of the computer");
    const auto loads = mp::coreLoads(a, b);
    MP_CHECK(loads.size() == b.cores.size(), "one load for each core");
    for (const float x : loads) MP_CHECK(x >= 0.0f && x <= 1.0f, "a core's load between 0 and 1: " + std::to_string(x));
    MP_CHECK(b.programBytes > 0, "the program's memory");
    MP_CHECK(b.totalBytes > 0 && b.freeBytes <= b.totalBytes, "the computer's memory, free within total");
#endif
#endif
  }
};
static LiveStatsTest g_liveStats;

}  // namespace

#endif  // MP_TEST_HAS_SAMPLER
