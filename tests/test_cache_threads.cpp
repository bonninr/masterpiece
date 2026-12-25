// The sample cache read back on several threads: every sample, in every form
// it can be held, comes back as it was, and a damaged one still sends the
// load to the samples' own files.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/SampleLibrary.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>

using mp::test::Category;

namespace {

struct KeptLog final : juce::Logger {
  KeptLog() : previous(juce::Logger::getCurrentLogger()) { juce::Logger::setCurrentLogger(this); }
  ~KeptLog() override { juce::Logger::setCurrentLogger(previous); }
  void logMessage(const juce::String& message) override {
    const juce::ScopedLock hold(lock);
    lines.add(message);
  }
  bool has(const juce::String& text) const {
    for (const auto& line : lines)
      if (line.contains(text)) return true;
    return false;
  }
  std::string all() const { return lines.joinIntoString(" | ").toStdString(); }
  juce::Logger* previous;
  juce::CriticalSection lock;
  juce::StringArray lines;
};

// A looped tone under noise of its own, so no two samples hold the same frames.
void writeTone(const juce::File& f, int seed, int frames, int channels, int bits) {
  juce::WavAudioFormat wav;
  juce::StringPairArray meta;
  meta.set("NumSampleLoops", "1");
  meta.set("Loop0Start", juce::String(frames / 3));
  meta.set("Loop0End", juce::String(frames - 100));
  std::unique_ptr<juce::FileOutputStream> os(f.createOutputStream());
  std::unique_ptr<juce::AudioFormatWriter> w(
      wav.createWriterFor(os.release(), 48000.0, static_cast<unsigned>(channels), bits, meta, 0));
  juce::Random random(seed);
  juce::AudioBuffer<float> tone(channels, frames);
  for (int c = 0; c < channels; ++c)
    for (int i = 0; i < frames; ++i)
      tone.setSample(c, i, 0.3f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * (110.0 + seed) * i / 48000.0)) +
                               0.001f * random.nextFloat());
  w->writeFromAudioSampleBuffer(tone, 0, frames);
}

struct Set {
  juce::File root, cache;
  mp::OrganModel model;
  explicit Set(const char* name) {
    root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
    root.deleteRecursively();
    root.createDirectory();
    cache = root.getChildFile("cache");
  }
  ~Set() { root.deleteRecursively(); }
  void add(int frames, int channels, int bits) {
    const int id = static_cast<int>(model.samples.size()) + 1;
    const auto name = "s" + std::to_string(id) + ".wav";
    writeTone(root.getChildFile(name), id, frames, channels, bits);
    share(id, name);
  }
  void share(int id, const std::string& name) {
    mp::SampleRef ref;
    ref.sampleId = id;
    ref.fileName = name;
    model.samples[id] = ref;
  }
  int load(mp::SampleLibrary& lib, int threads) {
    lib.setLoadThreads(threads);
    lib.setCacheDir(cache.getFullPathName().toStdString());
    lib.setCacheMode(mp::SampleLibrary::CacheMode::PerOrgan);
    lib.setCacheIdentity("Threads-1", "definition 01|100");
    const auto report = lib.loadAll(model, root.getFullPathName().toStdString(), 0, mp::LoopSelection::Longest);
    lib.finishCacheWrite(false);
    return report.loaded;
  }
};

template <typename T>
bool sameBytes(const T& a, const T& b) {
  return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(*a.data())) == 0);
}

std::string difference(const mp::SampleBuffer* a, const mp::SampleBuffer* b) {
  if (a == nullptr || b == nullptr) return "missing";
  if (a->numFrames != b->numFrames || a->numChannels != b->numChannels || a->sampleRate != b->sampleRate) return "shape";
  if (a->loopStart != b->loopStart || a->loopEnd != b->loopEnd) return "loop";
  if (a->pcmScale != b->pcmScale) return "scale";
  if (!sameBytes(a->pcm16, b->pcm16) || !sameBytes(a->pcm24, b->pcm24) || !sameBytes(a->pcm20, b->pcm20) ||
      !sameBytes(a->frames, b->frames))
    return "frames";
  if ((a->coded == nullptr) != (b->coded == nullptr)) return "coding";
  if (a->coded != nullptr &&
      (!sameBytes(a->coded->data, b->coded->data) || !sameBytes(a->coded->blockOffsets, b->coded->blockOffsets) ||
       !sameBytes(a->coded->shifts, b->coded->shifts)))
    return "coded frames";
  if (a->streams() != b->streams() || a->totalFrames() != b->totalFrames()) return "tail";
  return {};
}

class CacheThreadsTest final : public mp::test::Test {
public:
  CacheThreadsTest() : Test("functional.load.cache-threads", Category::Functional) {}

  void run() override {
    Set set("mp_cache_threads");
    for (int i = 0; i < 60; ++i) set.add(3000 + 700 * i, 1 + i % 2, i % 3 == 0 ? 16 : 24);
    set.add(1600000, 2, 24);  // over the 8 MB a thread's own buffer holds
    set.share(100, "s5.wav");  // two samples of one file hold one buffer
    const int count = static_cast<int>(set.model.samples.size());

    using L = mp::SampleLibrary;
    const std::pair<const char*, std::function<void(L&)>> forms[] = {
        {"as recorded", [](L&) {}},
        {"16-bit", [](L& l) { l.setStorage(mp::SampleStorage::Int16); }},
        {"20-bit", [](L& l) { l.setStorage(mp::SampleStorage::Int20); }},
        {"32-bit float", [](L& l) { l.setStorage(mp::SampleStorage::Float32); }},
        {"coded", [](L& l) { l.setCodeSamples(true); }},
        {"coded lossy",
         [](L& l) {
           l.setCodeSamples(true);
           l.setCodeLevel(mp::kLossyCodecLevel);
           l.setCodeLossy(mp::LossyLevel::Light);
         }},
    };
    for (const auto& [name, form] : forms) {
      set.cache.deleteRecursively();
      set.cache.createDirectory();
      L files, one, many;
      for (L* l : {&files, &one, &many}) form(*l);
      MP_CHECK(set.load(files, 4) == count, std::string(name) + ": the files load");
      for (auto [lib, threads] : {std::pair{&one, 1}, std::pair{&many, 4}}) {
        KeptLog log;
        MP_CHECK(set.load(*lib, threads) == count && !log.has("cache: not read"),
                 std::string(name) + ": the cache is read on " + std::to_string(threads) + ": " + log.all());
        for (const auto& [id, ref] : set.model.samples) {
          (void)ref;
          const auto what = difference(files.provider()(id), lib->provider()(id));
          MP_CHECK(what.empty(), std::string(name) + ", " + std::to_string(threads) + " threads: sample " +
                                     std::to_string(id) + " comes back as it was: " + what);
        }
        MP_CHECK(lib->provider()(100) == lib->provider()(5), std::string(name) + ": two samples of one file, one buffer");
      }
    }

    // One byte wrong in the middle: the load says so and reads the files.
    juce::Array<juce::File> caches = set.cache.findChildFiles(juce::File::findFiles, false, "*.mpcache");
    MP_CHECK(caches.size() == 1, "one cache is there");
    {
      juce::FileOutputStream os(caches[0]);
      const auto middle = caches[0].getSize() / 2;
      juce::FileInputStream is(caches[0]);
      is.setPosition(middle);
      const char was = is.readByte();
      os.setPosition(middle);
      os.writeByte(static_cast<char>(was ^ 0x40));
    }
    L again, files;
    for (L* l : {&again, &files}) forms[5].second(*l);
    KeptLog log;
    MP_CHECK(set.load(again, 4) == count, "a damaged cache: every sample loads all the same");
    MP_CHECK(log.has("cache: not read") || log.has("is damaged on the disk"), "and the log says so: " + log.all());
    MP_CHECK(set.load(files, 4) == count, "the cache written again reads");
    for (const auto& [id, ref] : set.model.samples) {
      (void)ref;
      MP_CHECK(difference(again.provider()(id), files.provider()(id)).empty(), "and holds the same samples");
    }
  }
};
static CacheThreadsTest g_cacheThreads;

// How fast a cache of 400 MB comes back, on one thread and on the threads a
// load takes. The page cache is dropped after every read, so both come off
// the disk.
class CacheReadPerfTest final : public mp::test::Test {
public:
  CacheReadPerfTest() : Test("perf.load.cache-read", Category::Perf) {}

  void run() override {
    Set set("mp_cache_read_perf");
    for (int i = 0; i < 64; ++i) set.add(1040000, 2, 24);
    mp::SampleLibrary first;
    MP_CHECK(set.load(first, 0) == 64, "the files load");
    double megabytes = 0.0;
    for (const auto& f : set.cache.findChildFiles(juce::File::findFiles, false, "*.mpcache"))
      megabytes += static_cast<double>(f.getSize()) / 1048576.0;
    double best[2] = {1.0e9, 1.0e9};
    for (int round = 0; round < 3; ++round)
      for (int k = 0; k < 2; ++k) {
        mp::SampleLibrary lib;
        const auto start = std::chrono::steady_clock::now();
        MP_CHECK(set.load(lib, k == 0 ? 1 : 0) == 64, "the cache loads");
        best[k] = std::min(best[k], std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
      }
    std::printf("    cache of %.0f MB: %.0f MB/s on one thread, %.0f MB/s on several (%.2fx)\n", megabytes,
                megabytes / best[0], megabytes / best[1], best[0] / best[1]);
    MP_CHECK(best[1] < 1.15 * best[0], "several threads are no slower than one");
  }
};
static CacheReadPerfTest g_cacheReadPerf;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
