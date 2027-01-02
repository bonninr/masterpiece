// The sample cache of an organ whose releases are read from the disk as they
// sound: opened again after the organ was moved to another folder, its tails
// come from the files where they lie now.
#include "MpTest.h"

#include "../src/mp_audio/SampleLibrary.h"
#include "../src/mp_core/LoadProgress.h"

#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include <new>
#include <string>
#include <vector>

using mp::test::Category;

namespace {

using Library = mp::SampleLibrary;

constexpr int kPipes = 6;
constexpr int kReleaseFrames = 24000;

void writeTone(const juce::File& file, double hz, int frames, bool loop) {
  juce::WavAudioFormat wav;
  juce::StringPairArray meta;
  if (loop) {
    meta.set("NumSampleLoops", "1");
    meta.set("Loop0Start", juce::String(frames / 3));
    meta.set("Loop0End", juce::String(frames - 100));
  }
  std::unique_ptr<juce::FileOutputStream> os(file.createOutputStream());
  std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
  juce::AudioBuffer<float> tone(1, frames);
  for (int i = 0; i < frames; ++i)
    tone.setSample(0, i, 0.3f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * hz * i / 48000.0)));
  w->writeFromAudioSampleBuffer(tone, 0, frames);
}

// Pipes with an attack and a release each: samples 100 and up, 200 and up.
mp::OrganModel writePipes(const juce::File& folder) {
  folder.createDirectory();
  mp::OrganModel model;
  mp::Rank rank;
  rank.rankId = 1;
  for (int i = 0; i < kPipes; ++i) {
    mp::SampleRef attack, release;
    attack.sampleId = 100 + i;
    attack.fileName = "a" + std::to_string(i) + ".wav";
    release.sampleId = 200 + i;
    release.fileName = "r" + std::to_string(i) + ".wav";
    writeTone(folder.getChildFile(juce::String(attack.fileName)), 100.0 + 20.0 * i, 4800, true);
    writeTone(folder.getChildFile(juce::String(release.fileName)), 100.0 + 20.0 * i, kReleaseFrames, false);
    model.samples[attack.sampleId] = attack;
    model.samples[release.sampleId] = release;
    mp::AttackSample as;
    as.sample = attack;
    mp::ReleaseSample rs;
    rs.sample = release;
    mp::PipeLayer layer;
    layer.attacks.push_back(as);
    layer.releases.push_back(rs);
    mp::Pipe pipe;
    pipe.pipeId = 1000 + i;
    pipe.midiNote = 36 + i;
    pipe.layers.push_back(layer);
    rank.pipes.push_back(pipe);
  }
  model.ranks[1] = rank;
  return model;
}

struct Folder {
  juce::File dir;
  explicit Folder(const char* name) : dir(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name)) {
    dir.deleteRecursively();
    dir.createDirectory();
  }
  ~Folder() { dir.deleteRecursively(); }
};

class TailsOfMovedOrganTest final : public mp::test::Test {
public:
  TailsOfMovedOrganTest() : Test("functional.load.tails-of-moved-organ", Category::Functional) {}

  void run() override {
    for (const bool early : {false, true}) {
      const std::string how = early ? " (played while it loads)" : "";
      Folder room("mp_moved_tails");
      const auto first = room.dir.getChildFile("first"), second = room.dir.getChildFile("second");
      const auto model = writePipes(first);
      const auto load = [&](Library& lib, const juce::File& organ) {
        lib.setCacheDir(room.dir.getChildFile("cache").getFullPathName().toStdString());
        lib.setCacheMode(Library::CacheMode::PerOrgan);
        lib.setCacheIdentity("moved", "stamp");
        lib.setStreamReleases(true);
        lib.setStreamHeadFrames(4096);
        Library::LoadOrder order;
        order.playWhileLoading = early;
        order.tiers = {{100, 200}};
        lib.setLoadOrder(order);
        const auto report = lib.loadAll(model, organ.getFullPathName().toStdString());
        lib.finishCacheWrite(false);
        for (int waits = 0; lib.filling().samples > 0 && waits < 5000; ++waits) juce::Thread::sleep(2);
        return report.loaded;
      };
      // Every release's frames past its head, from the disk.
      const auto tails = [&](Library& lib, const juce::File& organ) {
        const auto provider = lib.provider();
        std::vector<float> frames(256);
        int read = 0;
        for (int i = 0; i < kPipes; ++i) {
          const mp::SampleBuffer* b = provider(200 + i);
          if (b == nullptr || !b->streams()) continue;
          const int64_t at = kReleaseFrames / 2;
          if (b->tail->read(at, 256, frames.data(), 1) != 256) continue;
          const float want = 0.3f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * (100.0 + 20.0 * i) *
                                                                static_cast<double>(at + 60) / 48000.0));
          if (std::fabs(frames[60] - want) < 1.0e-3f && juce::String(b->tailPath).contains(organ.getFileName())) ++read;
        }
        return read;
      };
      {
        Library lib;
        MP_CHECK(load(lib, first) == 2 * kPipes && lib.cacheBytesRead() == 0, "the organ loads from its files" + how);
        MP_CHECK(tails(lib, first) == kPipes, "and its tails stream" + how);
      }
      {
        Library lib;
        MP_CHECK(load(lib, first) == 2 * kPipes && lib.cacheBytesRead() > 0, "the next time from its cache" + how);
        MP_CHECK(tails(lib, first) == kPipes, "its tails as before" + how);
      }
      MP_CHECK(first.moveFileTo(second) && !first.exists(), "the organ is moved");
      {
        Library lib;
        MP_CHECK(load(lib, second) == 2 * kPipes && lib.cacheBytesRead() > 0, "its cache serves it there" + how);
        MP_CHECK(tails(lib, second) == kPipes, "and the tails come from the files where they are now" + how);
      }
    }
  }
};
TailsOfMovedOrganTest g_tailsOfMovedOrgan;

// The system refuses memory as the files of an organ to be played while it
// loads are looked at: the load says so, and no cache takes the part that was
// read for the whole organ.
class HeadersWithoutMemoryTest final : public mp::test::Test {
public:
  HeadersWithoutMemoryTest() : Test("functional.load.headers-without-memory", Category::Functional) {}

  void run() override {
    for (const bool watched : {false, true}) {
      Folder room("mp_headers_memory");
      const auto model = writePipes(room.dir.getChildFile("organ"));
      const auto cache = room.dir.getChildFile("cache");
      Library lib;
      lib.setCacheDir(cache.getFullPathName().toStdString());
      lib.setCacheMode(Library::CacheMode::PerOrgan);
      lib.setCacheIdentity("refused", "stamp");
      Library::LoadOrder order;
      order.playWhileLoading = true;
      order.tiers = {{100, 200}};
      lib.setLoadOrder(order);
      std::atomic<int> asked{0};
      lib.setBake(
          48000.0,
          [&asked](mp::Id, double) -> double {
            if (asked.fetch_add(1) == 3) throw std::bad_alloc();
            return 1.0;
          },
          "pitch");
      mp::LoadProgress progress;
      const auto report = lib.loadAll(model, room.dir.getChildFile("organ").getFullPathName().toStdString(), 0,
                                      mp::LoopSelection::Longest, watched ? &progress : nullptr);
      lib.finishCacheWrite(false);
      MP_CHECK(asked.load() > 3, "memory was refused");
      if (watched) MP_CHECK(progress.memoryLow.load(), "the load stops and says that memory ran low");
      else MP_CHECK(report.failed > 0, "a load nobody watches counts the sample it did not read");
      MP_CHECK(cache.getNumberOfChildFiles(juce::File::findFiles, "*.mpcache") == 0, "and writes no cache");
    }
  }
};
HeadersWithoutMemoryTest g_headersWithoutMemory;

}  // namespace
