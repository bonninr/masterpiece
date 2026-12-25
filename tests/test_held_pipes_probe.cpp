// Every pipe of a real organ held for a minute, listened to for gaps: a long
// held note must neither stop nor fall silent for a moment where its loop
// begins again. Run by hand, on an organ of this machine:
//   MP_PROBE_ODF=<definition> [MP_HELD_SECONDS=60] [MP_HELD_RATE=96000]
//   [MP_HELD_SHARE=3/0: every third tonal rank, from the first]
//   [MP_HELD_COMPRESS=<level>] mp_tests --only probe.real-set.held-pipes
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {

using mp::test::Category;

int envInt(const char* n, int d) {
  const char* v = std::getenv(n);
  return v != nullptr && *v != 0 ? std::atoi(v) : d;
}

class RealSetHeldPipesProbe final : public mp::test::Test {
public:
  RealSetHeldPipesProbe() : Test("probe.real-set.held-pipes", Category::Functional) {}

  void run() override {
    const char* path = std::getenv("MP_PROBE_ODF");
    if (path == nullptr || *path == 0) return;
    juce::MessageManager::getInstance();
    const auto data = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-held-data");
    data.deleteRecursively();
    data.createDirectory();
    mp::setDataFolder(data);
    const double rate = envInt("MP_HELD_RATE", 96000);
    const int seconds = envInt("MP_HELD_SECONDS", 60);
    constexpr int kBlock = 512;
    int every = 1, from = 0;
    if (const char* share = std::getenv("MP_HELD_SHARE")) std::sscanf(share, "%d/%d", &every, &from);
    const juce::File odf(juce::String::fromUTF8(path));
    std::set<mp::Id> excluded;
    {
      mp::MasterpieceProcessor pre;
      pre.setRateAndBufferSizeDetails(rate, kBlock);
      pre.prepareToPlay(rate, kBlock);
      MP_CHECK(pre.loadOrgan(odf, 0, true).ok, "the definition reads");
      std::set<mp::Id> tonal;
      for (const auto& [id, rank] : pre.organModel().ranks) {
        if (rank.isNoise || rank.noiseEffect) excluded.insert(id);
        else tonal.insert(id);
      }
      int n = 0;
      for (const mp::Id id : tonal)
        if (n++ % every != from) excluded.insert(id);
    }
    mp::MasterpieceProcessor proc;
    proc.setRateAndBufferSizeDetails(rate, kBlock);
    proc.prepareToPlay(rate, kBlock);
    proc.licenceAsker = [](const std::string&, const std::string&) { return true; };
    proc.setExcludedRanks(excluded);
    if (const char* level = std::getenv("MP_HELD_COMPRESS")) {
      mp::SplitRiceLevel l = mp::SplitRiceLevel::Medium;
      MP_CHECK(mp::splitRiceLevelFromName(level, l), std::string("a compression level: ") + level);
      proc.setCodeSamples(true);
      proc.setCodeLevel(l);
    }
    const auto loaded = proc.loadOrgan(odf, 0, false);
    proc.finishLoadingSamples();  // the probe plays faster than the clock
    MP_CHECK(loaded.ok && !loaded.incomplete, "the whole organ loads: " + std::to_string(loaded.samples.loaded) + " of " +
                                                  std::to_string(loaded.samples.wanted) + " samples");
    if (!loaded.ok || loaded.incomplete) return;

    struct Job {
      const mp::Rank* rank;
      const mp::Pipe* pipe;
      const mp::PipeLayer* layer;
      size_t attack;
    };
    std::vector<Job> jobs;
    const auto provider = proc.sampleLibrary().provider();
    int unlooped = 0;
    for (const auto& [id, rank] : proc.organModel().ranks) {
      if (excluded.count(id) != 0) continue;
      for (const auto& pipe : rank.pipes)
        for (const auto& layer : pipe.layers) {
          if (layer.percussive) continue;
          for (size_t a = 0; a < layer.attacks.size(); ++a) {
            const auto* buf = provider(layer.attacks[a].sample.sampleId);
            if (buf == nullptr) continue;
            if (buf->loopEnd <= buf->loopStart) {
              ++unlooped;
              continue;
            }
            jobs.push_back({&rank, &pipe, &layer, a});
          }
        }
    }
    std::atomic<size_t> next{0};
    std::atomic<int> gaps{0}, ended{0}, dips{0};
    std::mutex print;
    int printed = 0;
    const auto work = [&] {
      mp::VoiceEngine eng;
      eng.prepare(rate, 1, 2, kBlock);
      eng.setSimdIsa(mp::simd::detect());
      eng.setSampleProvider(provider);
      std::vector<float> l(kBlock), r(kBlock);
      float* out[2] = {l.data(), r.data()};
      const int blocks = static_cast<int>(rate * seconds / kBlock);
      std::vector<float> level(static_cast<size_t>(blocks));  // of each block, about 5 ms at 96 kHz
      for (;;) {
        const size_t j = next.fetch_add(1);
        if (j >= jobs.size()) return;
        const Job& job = jobs[j];
        eng.reset();
        mp::VoiceStart st;
        st.pipe = job.pipe;
        st.layer = job.layer;
        st.attackIndex = static_cast<int>(job.attack);
        st.attackId = job.layer->attacks[job.attack].id;
        st.loopCrossfadeMs = job.layer->loopCrossfadeMs;
        const auto* buf = provider(job.layer->attacks[job.attack].sample.sampleId);
        st.ratio = 1.0;
        if (eng.startVoice(st, j + 1) < 0) continue;
        int stopped = -1;
        for (int b = 0; b < blocks; ++b) {
          std::fill(l.begin(), l.end(), 0.0f);
          std::fill(r.begin(), r.end(), 0.0f);
          eng.render(out, 2, kBlock);
          double e = 0.0;
          for (int i = 0; i < kBlock; ++i) e += static_cast<double>(l[i]) * l[i] + static_cast<double>(r[i]) * r[i];
          level[static_cast<size_t>(b)] = static_cast<float>(e);
          if (stopped < 0 && eng.activeVoiceCount() == 0) {
            stopped = b;
            break;
          }
        }
        if (stopped >= 0) ++ended;
        // Each block against the middle of the half second either side.
        const int half = static_cast<int>(0.25 * rate / kBlock);
        double worst = 0.0;
        int at = -1;
        std::vector<float> near;
        for (int b = static_cast<int>(rate / kBlock); b + half < blocks && stopped < 0; ++b) {
          near.assign(level.begin() + (b - half), level.begin() + (b + half));
          std::nth_element(near.begin(), near.begin() + half, near.end());
          const double db = 10.0 * std::log10((level[static_cast<size_t>(b)] + 1e-12) / (near[static_cast<size_t>(half)] + 1e-12));
          if (db < worst) worst = db, at = b;
        }
        if (worst < -12.0) ++gaps;
        else if (worst < -6.0) ++dips;
        if (stopped >= 0 || worst < -12.0) {
          const std::lock_guard<std::mutex> hold(print);
          if (printed++ < 40)
            std::printf("    %s note %d attack %d: %s %.1f dB at %.2f s; loop %lld-%lld of %lld frames, %d loops, fade %.0f ms\n",
                        job.rank->name.c_str(), job.pipe->midiNote, static_cast<int>(job.attack),
                        stopped >= 0 ? "STOPPED" : "gap", worst, (stopped >= 0 ? stopped : at) * kBlock / rate,
                        static_cast<long long>(buf->loopStart), static_cast<long long>(buf->loopEnd),
                        static_cast<long long>(buf->numFrames), static_cast<int>(buf->allLoops.size()), job.layer->loopCrossfadeMs);
        }
      }
    };
    std::vector<std::thread> threads;
    for (int t = 0; t < std::max(1, envInt("MP_HELD_THREADS", 4)); ++t) threads.emplace_back(work);
    for (auto& t : threads) t.join();
    std::printf("    held: %d pipes for %d s each at %.0f Hz; stopped %d, gaps under -12 dB %d, dips under -6 dB %d; %d with no loop\n",
                static_cast<int>(jobs.size()), seconds, rate, ended.load(), gaps.load(), dips.load(), unlooped);
    MP_CHECK(ended.load() == 0 && gaps.load() == 0, "every held pipe sounds without a break");
  }
};
static RealSetHeldPipesProbe g_realSetHeldPipes;

} // namespace

#endif // MP_TEST_HAS_AUDIO
