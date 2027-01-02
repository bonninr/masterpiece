// Random organs, random loading settings and damaged files. Every round an
// organ played while it loads has to end up with the samples a whole load
// has, bit for bit, whatever was asked for meanwhile. A thread reads samples
// as the audio does, so a memory checker sees any that goes while it is read.
//
//   MP_FUZZ_SECONDS=600 MP_FUZZ_SEED=7 mp_tests --only functional.fuzz.loading
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"

#include "../src/mp_audio/SampleLibrary.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <set>
#include <thread>

namespace {

using mp::test::Category;
using L = mp::SampleLibrary;

struct Dice {
  std::mt19937 rng;
  explicit Dice(uint32_t seed) : rng(seed) {}
  int in(int low, int high) { return low + static_cast<int>(rng() % static_cast<uint32_t>(high - low + 1)); }
  bool one(int of) { return in(1, of) == 1; }
  double real(double low, double high) { return low + (high - low) * (rng() / 4294967295.0); }
};

double fuzzSeconds() {
  const char* s = std::getenv("MP_FUZZ_SECONDS");
  return s != nullptr ? std::atof(s) : 0.0;
}
uint32_t fuzzSeed() {
  const char* s = std::getenv("MP_FUZZ_SEED");
  return s != nullptr ? static_cast<uint32_t>(std::strtoul(s, nullptr, 10)) : 1u;
}

struct Room {
  juce::File dir;
  explicit Room(uint32_t seed)
      : dir(juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("mp_fuzz_" + juce::String(seed), {}, true)) {
    dir.createDirectory();
  }
  ~Room() { dir.deleteRecursively(); }
};

// One recording: a tone or noise that holds or dies away, with loops and a
// release marker as sets have them, and at times ones no set should have.
void writeSample(const juce::File& f, Dice& d, bool release) {
  const int frames = d.one(12) ? d.in(1, 300) : d.in(1500, 40000);
  const int channels = d.one(3) ? 1 : 2;
  const int bits = d.one(2) ? 24 : 16;
  const double rate = d.one(4) ? 44100.0 : d.one(6) ? 96000.0 : d.one(8) ? 22050.0 : 48000.0;
  juce::StringPairArray meta;
  const int loops = release ? (d.one(6) ? 1 : 0) : d.one(8) ? 0 : d.in(1, 3);
  if (loops > 0) {
    meta.set("NumSampleLoops", juce::String(loops));
    for (int l = 0; l < loops; ++l) {
      int a = d.in(0, frames - 1), b = d.in(0, frames - 1);
      if (a > b && !d.one(20)) std::swap(a, b);
      if (d.one(15)) b = frames + d.in(-1, 50);
      meta.set("Loop" + juce::String(l) + "Start", juce::String(a));
      meta.set("Loop" + juce::String(l) + "End", juce::String(b));
    }
  }
  if (d.one(3)) {
    meta.set("MidiUnityNote", juce::String(d.in(24, 100)));
    if (loops == 0) meta.set("NumSampleLoops", "0");
  }
  if (!release && d.one(3)) {
    meta.set("NumCuePoints", "1");
    meta.set("Cue0Identifier", "1");
    meta.set("Cue0Offset", juce::String(d.in(0, frames + (d.one(10) ? 10 : -1))));
    meta.set("Cue0Order", "0");
    meta.set("Cue0ChunkID", "1635017060");
  }
  f.deleteFile();
  juce::WavAudioFormat wav;
  std::unique_ptr<juce::FileOutputStream> os(f.createOutputStream());
  std::unique_ptr<juce::AudioFormatWriter> w(
      wav.createWriterFor(os.release(), rate, static_cast<unsigned>(channels), bits, meta, 0));
  juce::AudioBuffer<float> tone(channels, frames);
  const double hz = d.real(30.0, 3000.0), level = d.one(10) ? 1.0 : d.real(0.001, 0.6), noise = d.one(4) ? 0.3 : 0.002;
  const double fall = release || d.one(5) ? d.real(0.5, 12.0) / frames : 0.0;
  for (int c = 0; c < channels; ++c)
    for (int i = 0; i < frames; ++i)
      tone.setSample(c, i,
                     static_cast<float>(level * std::exp(-fall * i) *
                                        (std::sin(6.283185307 * hz * i / rate + 0.4 * c) * (1.0 - noise) + d.real(-noise, noise))));
  w->writeFromAudioSampleBuffer(tone, 0, frames);
}

struct Organ {
  mp::OrganModel model;
  std::vector<mp::Id> ids;
  std::vector<juce::File> files;
};

Organ makeOrgan(const Room& room, Dice& d) {
  Organ o;
  const bool go = d.one(3);
  const int ranks = d.in(1, 4), pipes = d.in(3, 9);
  int file = 0;
  const auto sample = [&](mp::Id id, bool release) {
    mp::SampleRef ref;
    ref.sampleId = id;
    if (!o.files.empty() && d.one(12)) {
      ref.fileName = o.files[static_cast<size_t>(d.in(0, static_cast<int>(o.files.size()) - 1))].getFileName().toStdString();
    } else {
      ref.fileName = "f" + std::to_string(++file) + ".wav";
      const auto f = room.dir.getChildFile(ref.fileName);
      writeSample(f, d, release);
      o.files.push_back(f);
    }
    o.model.samples[id] = ref;
    o.ids.push_back(id);
    return ref;
  };
  for (int r = 1; r <= ranks; ++r) {
    mp::Rank rank;
    rank.rankId = r;
    rank.isNoise = d.one(8);
    for (int p = 0; p < pipes; ++p) {
      mp::Pipe pipe;
      pipe.pipeId = r * 1000 + p;
      pipe.midiNote = 48 + p;
      mp::PipeLayer layer;
      mp::AttackSample a;
      a.sample = sample(pipe.pipeId * 10, false);
      layer.attacks.push_back(a);
      for (int n = d.one(4) ? 0 : d.in(1, 2); n > 0; --n) {
        mp::ReleaseSample rel;
        // Its own file's release, or a file of its own.
        rel.sample = d.one(5) ? a.sample : sample(pipe.pipeId * 10 + n, true);
        layer.releases.push_back(rel);
      }
      pipe.layers.push_back(layer);
      rank.pipes.push_back(pipe);
    }
    o.model.ranks[r] = rank;
    if (go) o.model.grandOrgueRanks["f" + std::to_string(r)] = {};
  }
  return o;
}

// The settings of a load, the same for every library of one round.
struct Settings {
  mp::SampleStorage storage;
  bool coded, mono, shorts, stream, bake, shelves, bakeFade, half;
  mp::SplitRiceLevel level;
  std::set<mp::Id> monoRanks;
  double rate, loopFade;
  int releaseMs, headPercent, threads;
  int64_t preload;
  mp::LoopSelection loops;
  std::vector<std::vector<mp::Id>> tiers;

  Settings(Dice& d, const Organ& o) {
    const mp::SampleStorage storages[] = {mp::SampleStorage::Int24, mp::SampleStorage::Int24, mp::SampleStorage::Int16,
                                          mp::SampleStorage::Int20, mp::SampleStorage::Float32};
    storage = storages[d.in(0, 4)];
    coded = d.one(2);
    const mp::SplitRiceLevel levels[] = {mp::SplitRiceLevel::Adaptive, mp::SplitRiceLevel::Light, mp::SplitRiceLevel::Medium};
    level = levels[d.in(0, 2)];
    mono = d.one(6);
    shorts = d.one(3);
    stream = d.one(4);
    bake = d.one(2);
    shelves = bake && d.one(2);
    bakeFade = bake && d.one(2);
    half = d.one(3);
    for (const auto& [id, rank] : o.model.ranks)
      if (d.one(3)) monoRanks.insert(id);
    rate = d.one(6) ? 44100.0 : 0.0;
    loopFade = d.one(3) ? 0.0 : d.real(1.0, 80.0);
    releaseMs = d.one(5) ? d.in(20, 900) : 0;
    headPercent = d.one(2) ? 0 : d.in(1, 90);
    threads = d.in(0, 8);
    preload = d.one(4) ? d.in(256, 20000) : 0;
    loops = static_cast<mp::LoopSelection>(d.in(0, 2));
    tiers.resize(static_cast<size_t>(d.in(1, 5)));
    for (const mp::Id id : o.ids)
      if (!d.one(4)) tiers[static_cast<size_t>(d.in(0, static_cast<int>(tiers.size()) - 1))].push_back(id);
  }
  void apply(L& l, const Room& room, bool early, bool cache, bool keepMost) const {
    l.setStorage(storage);
    l.setCodeSamples(coded);
    l.setCodeLevel(level);
    l.setLoadMono(mono);
    l.setMonoRanks(monoRanks);
    l.setShortReleases(shorts);
    l.setStreamReleases(stream);
    l.setStreamHeadFrames(4096);
    l.setStreamHeadPercent(headPercent);
    l.setLoadSampleRate(rate);
    l.setReleaseMaxMs(releaseMs);
    l.setLoadThreads(threads);
    if (bake) l.setBake(48000.0, [](mp::Id id, double note) { return 1.0 + 0.0003 * static_cast<double>(id % 90) - (note > 0.0 ? 0.01 : 0.0); }, "f");
    l.setBakeKeepsHalfRate(half);
    if (bakeFade) l.setBakeLoopFade([](mp::Id id) { return 5.0 + static_cast<double>(id % 40); });
    if (shelves)
      l.setBakeShelves([](mp::Id id, double) { return std::vector<std::array<double, 3>>{{2.0, 50.0, id % 2 ? 3.0 : -4.0}}; }, "f");
    if (loopFade > 0.0) l.setLoopFade([ms = loopFade](mp::Id) { return ms; });
    l.setCacheDir(room.dir.getChildFile("cache").getFullPathName().toStdString());
    l.setCacheMode(cache ? L::CacheMode::PerOrgan : L::CacheMode::Off);
    l.setCacheIdentity("Fuzz-1", "definition 01|100");
    L::LoadOrder order;
    order.playWhileLoading = early;
    order.keepMostUsed = keepMost;
    order.tiers = tiers;
    l.setLoadOrder(order);
  }
  std::string said() const {
    return "storage " + std::to_string(static_cast<int>(storage)) + (coded ? " coded " + std::to_string(static_cast<int>(level)) : "") +
           (mono ? " mono" : "") + " monoRanks " + std::to_string(monoRanks.size()) + (shorts ? " short" : "") +
           (stream ? " stream " + std::to_string(headPercent) : "") + (bake ? " bake" : "") + (shelves ? " shelves" : "") +
           (bakeFade ? " bakefade" : "") + (half ? " half" : "") + " rate " + std::to_string(static_cast<int>(rate)) + " fade " +
           std::to_string(loopFade) + " relms " + std::to_string(releaseMs) + " threads " + std::to_string(threads) + " preload " +
           std::to_string(preload) + " loops " + std::to_string(static_cast<int>(loops));
  }
};

template <typename T>
bool sameBytes(const T& a, const T& b) {
  return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(*a.data())) == 0);
}

// Empty when the two are one sound; else the first thing that differs.
std::string difference(const mp::SampleBuffer& a, const mp::SampleBuffer& b) {
  const auto two = [](const char* what, auto x, auto y) { return std::string(what) + " " + std::to_string(x) + " / " + std::to_string(y); };
  if (a.numFrames != b.numFrames) return two("frames", a.numFrames, b.numFrames);
  if (a.numChannels != b.numChannels) return two("channels", a.numChannels, b.numChannels);
  if (a.sampleRate != b.sampleRate) return two("rate", a.sampleRate, b.sampleRate);
  if (a.pcmScale != b.pcmScale) return two("scale", a.pcmScale, b.pcmScale);
  if (a.loopStart != b.loopStart) return two("loop start", a.loopStart, b.loopStart);
  if (a.loopEnd != b.loopEnd) return two("loop end", a.loopEnd, b.loopEnd);
  if (a.releaseCue != b.releaseCue) return two("release marker", a.releaseCue, b.releaseCue);
  if (a.loopFadeBaked != b.loopFadeBaked) return two("fade written", a.loopFadeBaked, b.loopFadeBaked);
  if (a.shelfBaked != b.shelfBaked) return "shelves written";
  if (a.bakedRatio != b.bakedRatio) return two("retuned", a.bakedRatio, b.bakedRatio);
  if (a.fileMidiNote != b.fileMidiNote) return two("note", a.fileMidiNote, b.fileMidiNote);
  if (a.streams() != b.streams() || a.totalFrames() != b.totalFrames()) return two("on the disk", a.totalFrames(), b.totalFrames());
  if (a.allLoops.size() != b.allLoops.size()) return two("loops", a.allLoops.size(), b.allLoops.size());
  for (size_t i = 0; i < a.allLoops.size(); ++i)
    if (a.allLoops[i].start != b.allLoops[i].start || a.allLoops[i].end != b.allLoops[i].end) return "one of the loops";
  if ((a.coded == nullptr) != (b.coded == nullptr)) return "coded or not";
  if (a.coded != nullptr && !sameBytes(a.coded->data, b.coded->data)) return "the coded frames";
  if (!sameBytes(a.pcm16, b.pcm16) || !sameBytes(a.pcm24, b.pcm24) || !sameBytes(a.pcm20, b.pcm20) || !sameBytes(a.frames, b.frames))
    return "the frames";
  return {};
}

// Reads samples block after block as the voices do: asks for one, holds it
// for some blocks, reads its frames, and says how many it holds as the block
// ends. The library frees memory by these two counts alone.
class Listener {
public:
  Listener(L& lib, std::vector<mp::Id> ids, uint32_t seed) : lib_(lib), ids_(std::move(ids)), dice_(seed) {
    lib_.setCacheBusy([this] { return sounding_.load() > 0 || reading_.load(); });
    lib_.setBlockCount([this] { return blocks_.load(); });
  }
  void start() {
    thread_ = std::thread([this] { run(); });
  }
  ~Listener() { stop(); }
  void stop() {
    stop_.store(true);
    if (thread_.joinable()) thread_.join();
  }
  void quiet(bool on) { quiet_.store(on); }
  // Held as a voice holds it: what is here once this is on stays here.
  void reading(bool on) { reading_.store(on); }
  uint64_t blocks() const { return blocks_.load(); }

private:
  struct Held {
    const mp::SampleBuffer* buf;
    int blocks;
  };
  static uint32_t touch(const mp::SampleBuffer& b, uint32_t at) {
    uint32_t sum = static_cast<uint32_t>(b.loopEnd + b.numFrames);
    const auto some = [&](const auto& v) {
      if (v.empty()) return;
      const auto* p = reinterpret_cast<const unsigned char*>(v.data());
      const size_t n = v.size() * sizeof(*v.data());
      for (int i = 0; i < 24; ++i) sum += p[(at + static_cast<uint32_t>(i) * 7919u) % n];
      sum += p[n - 1];
    };
    some(b.pcm16);
    some(b.pcm24);
    some(b.pcm20);
    some(b.frames);
    if (b.coded != nullptr) some(b.coded->data);
    for (const auto& l : b.allLoops) sum += static_cast<uint32_t>(l.start);
    return sum;
  }
  void run() {
    const auto provide = lib_.provider();
    std::vector<Held> held;
    while (!stop_.load()) {
      blocks_.fetch_add(1);
      if (!quiet_.load() && held.size() < 12 && dice_.one(3))
        if (const auto* b = provide(ids_[static_cast<size_t>(dice_.in(0, static_cast<int>(ids_.size()) - 1))]))
          held.push_back({b, dice_.in(1, 12)});
      for (size_t i = 0; i < held.size();) {
        sum_ += touch(*held[i].buf, dice_.rng());
        if (--held[i].blocks > 0) ++i;
        else {
          held[i] = held.back();
          held.pop_back();
        }
      }
      sounding_.store(static_cast<int>(held.size()), std::memory_order_relaxed);
      if (dice_.one(4)) std::this_thread::sleep_for(std::chrono::microseconds(dice_.in(20, 400)));
    }
    sounding_.store(0);
  }
  L& lib_;
  std::vector<mp::Id> ids_;
  Dice dice_;
  std::atomic<uint64_t> blocks_{0};
  std::atomic<int> sounding_{0};
  std::atomic<bool> stop_{false}, quiet_{false}, reading_{false};
  std::atomic<uint32_t> sum_{0};
  std::thread thread_;
};

class FuzzLoadingTest final : public mp::test::Test {
public:
  FuzzLoadingTest() : Test("functional.fuzz.loading", Category::Functional) {}

  static int64_t inMemory(const L& l, const std::vector<mp::Id>& ids) {
    int64_t n = 0;
    std::set<const mp::SampleBuffer*> seen;
    for (const mp::Id id : ids)
      if (const auto* b = l.describe(id); b != nullptr && b->here() && seen.insert(b).second) n += b->residentBytes();
    return n;
  }

  void round(uint32_t seed) {
    Dice d(seed);
    Room room(seed);
    const Organ organ = makeOrgan(room, d);
    const Settings set(d, organ);
    const std::string about = "seed " + std::to_string(seed) + " (" + set.said() + "): ";
    const auto root = room.dir.getFullPathName().toStdString();
    const auto cache = [&] {
      const auto found = room.dir.getChildFile("cache").findChildFiles(juce::File::findFiles, false, "*.mpcache");
      return found.size() == 1 ? found[0] : juce::File();
    };
    L whole;
    set.apply(whole, room, false, false, false);
    const int loaded = whole.loadAll(organ.model, root, set.preload, set.loops).loaded;
    const auto same = [&](const L& l, const std::string& what, bool everyOne) {
      const auto provide = l.provider();
      for (const mp::Id id : organ.ids) {
        const auto *a = whole.provider()(id), *b = provide(id);
        if (b == nullptr) {
          MP_CHECK(!everyOne || a == nullptr, about + what + ": sample " + std::to_string(id) + " is in");
          continue;
        }
        MP_CHECK(a != nullptr, about + what + ": sample " + std::to_string(id) + " came from nowhere");
        const std::string other = difference(*a, *b);
        MP_CHECK(other.empty(), about + what + ": sample " + std::to_string(id) + " (" + organ.model.samples.at(id).fileName + ") differs: " + other);
      }
    };

    // The first load, played meanwhile.
    const bool full = d.one(3);
    const int64_t budget = full ? std::max<int64_t>(4096, static_cast<int64_t>(static_cast<double>(whole.residentBytes()) * d.real(0.1, 0.9)))
                                : int64_t{1} << 40;
    const int ending = d.in(0, 9);  // 0 to 2: left before the end
    bool cached = false;
    for (const bool again : {false, true}) {
      const std::string what = again ? "from the cache" : "from the files";
      if (again && !cached) break;
      mp::LoadProgress progress;
      progress.resetBudget(budget);
      L l;
      set.apply(l, room, true, true, full);
      Listener listener(l, organ.ids, seed * 31u + (again ? 1u : 0u));
      if (d.one(2)) l.holdFill(true);
      const auto report = l.loadAll(organ.model, root, set.preload, set.loops, &progress);
      MP_CHECK(report.loaded == loaded, about + what + ": it opens with every sample: " + std::to_string(report.loaded) + " of " + std::to_string(loaded));
      listener.start();
      if (d.one(2)) juce::Thread::sleep(d.in(0, 15));
      l.holdFill(false);
      if (!again && ending == 0) {
        juce::Thread::sleep(d.in(0, 10));
        listener.stop();
        return;  // the library goes with its threads at work
      }
      if (!again && ending == 1) {
        juce::Thread::sleep(d.in(0, 10));
        listener.stop();
        l.clear();
        return;
      }
      if (!again && ending == 2) {
        juce::Thread::sleep(d.in(0, 10));
        l.finishFill(true);
        same(l, what + ", stopped", false);
        listener.stop();
        return;
      }
      l.finishFill(false);
      // The cache is written in the gaps.
      listener.quiet(true);
      l.finishCacheWrite(false);
      listener.quiet(false);
      MP_CHECK(!l.fillFailed(), about + what + ": nothing failed");
      if (l.leftOnDisk().samples == 0) {
        same(l, what, true);
      } else {
        MP_CHECK(full, about + what + ": all came in");
        juce::Thread::sleep(d.in(5, 60));  // the listener asks for its own
        listener.quiet(true);
        // Every one comes when a key asks, in a silence, and is right.
        std::string wrong;
        for (const mp::Id id : organ.ids) {
          const auto* a = whole.provider()(id);
          if (a == nullptr || a->residentBytes() * 4 > budget) continue;
          const mp::SampleBuffer* b = nullptr;
          for (int tries = 0; tries < 20000; ++tries) {
            listener.reading(true);
            if ((b = l.provider()(id)) != nullptr) break;
            listener.reading(false);
            juce::Thread::sleep(1);
          }
          if (b == nullptr) wrong = "sample " + std::to_string(id) + " did not come when asked";
          else if (const auto other = difference(*a, *b); !other.empty()) wrong = "sample " + std::to_string(id) + " differs when asked: " + other;
          else if (const int64_t now = inMemory(l, organ.ids); now > budget)
            wrong = "over the budget: " + std::to_string(now) + " of " + std::to_string(budget);
          listener.reading(false);
          if (!wrong.empty()) break;
        }
        MP_CHECK(wrong.empty(), about + what + ", memory full: " + wrong);
      }
      cached = cache() != juce::File();
    }
    if (!cached) return;

    // An ordinary load reads that cache.
    {
      L l;
      set.apply(l, room, false, true, false);
      const int n = l.loadAll(organ.model, root, set.preload, set.loops).loaded;
      MP_CHECK(n == loaded && l.cacheBytesRead() > 0, about + "an ordinary load reads the cache");
      same(l, "an ordinary load from the cache", true);
    }

    // The cache damaged: bits turned, bytes overwritten, cut short, a piece
    // doubled. A sample is right, or it is not there.
    juce::MemoryBlock good;
    cache().loadFileAsData(good);
    const juce::File path = cache();
    for (int k = 0; k < 6; ++k) {
      juce::MemoryBlock bad(good);
      const auto size = static_cast<int>(bad.getSize());
      // The index at the end holds what the voices go by: hit it often.
      const auto somewhere = [&] { return d.one(2) ? d.in(0, size - 1) : d.in(std::max(0, size - 6000), size - 1); };
      const int kind = d.in(0, 4);
      if (kind == 0) {
        for (int n = d.in(1, 4); n > 0; --n) bad[static_cast<size_t>(somewhere())] ^= static_cast<char>(1 << d.in(0, 7));
      } else if (kind == 1) {
        for (int n = d.in(1, 64), at = somewhere(); n > 0 && at < size; --n, ++at) bad[static_cast<size_t>(at)] = static_cast<char>(d.in(0, 255));
      } else if (kind == 2) {
        bad.setSize(static_cast<size_t>(somewhere()));
      } else if (kind == 3) {
        const int at = somewhere();
        bad.append(static_cast<const char*>(good.getData()) + at, static_cast<size_t>(size - at));
      } else {
        for (int n = 8, at = somewhere(); n > 0 && at < size; --n, ++at) bad[static_cast<size_t>(at)] = static_cast<char>(d.one(2) ? 0xff : 0x7f);
      }
      path.replaceWithData(bad.getData(), bad.getSize());
      const bool early = !d.one(3);
      const std::string what = "damaged cache " + std::to_string(kind) + (early ? ", played" : ", whole");
      L l;
      set.apply(l, room, early, true, false);
      Listener listener(l, organ.ids, seed * 37u + static_cast<uint32_t>(k));
      l.loadAll(organ.model, root, set.preload, set.loops);
      listener.start();
      l.finishFill(false);
      listener.stop();
      l.finishCacheWrite(false);
      same(l, what, !early);
      path.replaceWithData(good.getData(), good.getSize());
    }

    // The files changed under a first load, after their headers were read: a
    // sample may be wrong or silent, and nothing falls over.
    room.dir.getChildFile("cache").deleteRecursively();
    {
      L l;
      set.apply(l, room, true, true, d.one(2));
      Listener listener(l, organ.ids, seed * 41u);
      l.holdFill(true);
      l.loadAll(organ.model, root, set.preload, set.loops);
      for (const auto& f : organ.files) {
        if (!d.one(2)) continue;
        const int kind = d.in(0, 3);
        if (kind == 0) f.deleteFile();
        else if (kind == 1) writeSample(f, d, d.one(2));
        else {
          juce::MemoryBlock b;
          f.loadFileAsData(b);
          if (kind == 2) b.setSize(static_cast<size_t>(d.in(0, static_cast<int>(b.getSize()))));
          else
            for (int n = d.in(1, 40); n > 0 && b.getSize() > 0; --n)
              b[static_cast<size_t>(d.in(0, std::min(200, static_cast<int>(b.getSize()) - 1)))] = static_cast<char>(d.in(0, 255));
          f.replaceWithData(b.getData(), b.getSize());
        }
      }
      listener.start();
      l.holdFill(false);
      l.finishFill(false);
      listener.stop();
      l.finishCacheWrite(false);
    }
  }

  void run() override {
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(fuzzSeconds());
    uint32_t seed = fuzzSeed();
    int rounds = 0;
    do {
      round(seed++);
      ++rounds;
    } while (rounds < 12 || std::chrono::steady_clock::now() < end);
    std::printf("    fuzz: %d rounds from seed %u\n", rounds, fuzzSeed());
  }
};
FuzzLoadingTest g_fuzzLoading;

// A file whose header counts two billion markers or loops: the load reads the
// ones that are there and goes on.
class DamagedMarkerCountTest final : public mp::test::Test {
public:
  DamagedMarkerCountTest() : Test("functional.load.damaged-marker-count", Category::Functional) {}
  void run() override {
    int markers = 0, loops = 0;
    for (uint32_t seed = 1; markers < 3 || loops < 3; ++seed) {
      MP_CHECK(seed < 40, "organs with marked files");
      Dice d(seed);
      Room room(seed);
      const Organ organ = makeOrgan(room, d);
      const Settings set(d, organ);
      const auto root = room.dir.getFullPathName().toStdString();
      L before;
      set.apply(before, room, false, false, false);
      const int loaded = before.loadAll(organ.model, root, set.preload, set.loops).loaded;
      for (const auto& f : organ.files) {
        juce::MemoryBlock b;
        f.loadFileAsData(b);
        // Each chunk of the file: its name, its size, its content.
        const auto* bytes = static_cast<const char*>(b.getData());
        for (size_t i = 12; i + 48 <= b.getSize();) {
          const bool cue = std::memcmp(bytes + i, "cue ", 4) == 0, smpl = std::memcmp(bytes + i, "smpl", 4) == 0;
          if (cue || smpl) {
            const uint32_t many = juce::ByteOrder::swapIfBigEndian(uint32_t{0x7fffffff});
            b.copyFrom(&many, static_cast<int>(i + (cue ? 8 : 36)), 4);
            (cue ? markers : loops) += 1;
          }
          const size_t size = juce::ByteOrder::littleEndianInt(bytes + i + 4);
          i += 8 + size + (size & 1);
        }
        f.replaceWithData(b.getData(), b.getSize());
      }
      L l;
      set.apply(l, room, false, false, false);
      const auto from = std::chrono::steady_clock::now();
      const int now = l.loadAll(organ.model, root, set.preload, set.loops).loaded;
      const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
      MP_CHECK(now == loaded, "every sample loads: " + std::to_string(now) + " of " + std::to_string(loaded));
      MP_CHECK(took < 20.0, "in no more time than before: " + std::to_string(took) + " s");
    }
  }
};
DamagedMarkerCountTest g_damagedMarkerCount;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
