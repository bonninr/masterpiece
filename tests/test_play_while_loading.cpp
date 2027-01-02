// An organ played while its samples come in from the cache: which ones come
// first, a key whose pipe is still on its way, a damaged cache, and the
// record of the pipes played that orders the next load.
#include "MpTest.h"

#include "../src/mp_control/LoadingOrder.h"
#include "../src/mp_core/LoadPriority.h"

#include <algorithm>
#include <sstream>
#include <thread>

using mp::test::Category;

namespace {

// Three manuals and a pedal of one rank each, a rank no stop draws, and a
// noise: rank 1 the pedal, 2 the Positif, 3 the Great, 4 the Récit.
mp::OrganModel threeManuals() {
  mp::OrganModel m;
  const auto division = [&m](mp::Id id, const char* name, int manual) {
    mp::Division d;
    d.divisionId = id;
    d.name = name;
    d.manualNumber = manual;
    m.divisions[id] = d;
  };
  division(1, "Pedal", 0);
  division(2, "Positif", 1);
  division(3, "Great", 2);
  division(4, "Swell", 3);
  for (mp::Id r = 1; r <= 6; ++r) {
    mp::Rank rank;
    rank.rankId = r;
    rank.isNoise = r == 6;
    const int low = 36, high = r == 1 ? 67 : 96;
    for (int note = low; note <= high; ++note) {
      mp::Pipe pipe;
      pipe.pipeId = r * 1000 + note;
      pipe.midiNote = note;
      mp::PipeLayer layer;
      mp::AttackSample a;
      a.sample.sampleId = pipe.pipeId * 10;
      layer.attacks.push_back(a);
      mp::ReleaseSample rel;
      rel.sample.sampleId = pipe.pipeId * 10 + 1;
      layer.releases.push_back(rel);
      pipe.layers.push_back(layer);
      rank.pipes.push_back(pipe);
    }
    m.ranks[r] = rank;
    if (r <= 4) {
      mp::Stop s;
      s.stopId = r;
      s.divisionId = r;
      mp::StopRankEntry e;
      e.rankId = r;
      s.ranks.push_back(e);
      m.stops[r] = s;
    }
  }
  return m;
}

int tierOf(const std::vector<std::vector<mp::Id>>& tiers, mp::Id sample) {
  for (size_t t = 0; t < tiers.size(); ++t)
    if (std::find(tiers[t].begin(), tiers[t].end(), sample) != tiers[t].end()) return static_cast<int>(t);
  return -1;
}
size_t samplesIn(const std::vector<std::vector<mp::Id>>& tiers) {
  size_t n = 0;
  for (const auto& t : tiers) n += t.size();
  return n;
}

class LoadingOrderTest final : public mp::test::Test {
public:
  LoadingOrderTest() : Test("functional.load.order", Category::Functional) {}

  void run() override {
    const auto m = threeManuals();
    size_t all = 0;
    for (const auto& [id, rank] : m.ranks) all += rank.pipes.size() * 2;
    mp::PlayedPipes played;
    const auto sample = [](int rank, int note) { return (rank * 1000 + note) * 10; };

    // Main manual: the Great and the pedal, from the middle outwards.
    auto t = mp::loadingTiers(m, mp::LoadFirst::MainManual, played);
    MP_CHECK(samplesIn(t) == all, "every sample is in one tier");
    MP_CHECK(tierOf(t, sample(3, 60)) == 0 && tierOf(t, sample(1, 50)) == 0, "the Great's middle octaves and the pedal's come first");
    MP_CHECK(tierOf(t, sample(3, 60) + 1) == 0, "a pipe's release comes with its attack");
    MP_CHECK(tierOf(t, sample(3, 96)) > 0 && tierOf(t, sample(3, 96)) < tierOf(t, sample(2, 60)), "then the rest of the Great");
    MP_CHECK(tierOf(t, sample(2, 96)) < tierOf(t, sample(4, 60)), "the lowest manual before the third");
    MP_CHECK(tierOf(t, sample(4, 96)) < tierOf(t, sample(5, 60)), "a rank no stop draws after the manuals");
    MP_CHECK(tierOf(t, sample(5, 96)) < tierOf(t, sample(6, 60)), "the noises last");
    MP_CHECK(mp::loadingTiers(m, mp::LoadFirst::LastSession, played) == t, "with nothing played yet, Last session is the same");

    // Whole ranks: one a tier.
    t = mp::loadingTiers(m, mp::LoadFirst::WholeRanks, played);
    MP_CHECK(t.size() == m.ranks.size() && samplesIn(t) == all, "a rank a tier");
    MP_CHECK(tierOf(t, sample(1, 36)) == tierOf(t, sample(1, 67)), "whole");

    // The last session: two pipes of the Swell; the one before, one of the
    // Great.
    played.endSession({{3060, 9}});
    played.endSession({{4040, 1}, {4041, 2}});
    t = mp::loadingTiers(m, mp::LoadFirst::LastSession, played);
    MP_CHECK(samplesIn(t) == all, "every sample is in one tier with a record too");
    MP_CHECK(t[0].size() == 4 && tierOf(t, sample(4, 40)) == 0 && tierOf(t, sample(4, 41)) == 0, "last session's pipes first");
    MP_CHECK(tierOf(t, sample(3, 60)) == 1, "then the ones played before");
    MP_CHECK(tierOf(t, sample(4, 90)) == 2, "then the rest of their ranks");
    MP_CHECK(tierOf(t, sample(1, 50)) == 3, "then as the main manual's order has it");
    t = mp::loadingTiers(m, mp::LoadFirst::MostPlayed, played);
    MP_CHECK(tierOf(t, sample(3, 60)) == 0 && tierOf(t, sample(4, 41)) >= tierOf(t, sample(3, 60)), "the most played first");

    // The record: a session with nothing played changes nothing, the count
    // fades, a pipe long unplayed is forgotten; written and read back.
    const auto before = played.pipes().at(3060).total;
    played.endSession({});
    MP_CHECK(played.pipes().at(3060).total == before && played.pipes().at(4041).last == 2, "a silent session leaves the record");
    std::ostringstream os;
    played.write(os);
    mp::PlayedPipes back;
    std::istringstream is(os.str());
    MP_CHECK(back.read(is) && back.pipes().size() == 3 && back.pipes().at(4041).last == 2 &&
                 std::abs(back.pipes().at(3060).total - before) < 0.06f,
             "the record comes back as it was written");
    for (int i = 0; i < 20; ++i) played.endSession({{4040, 1}});
    MP_CHECK(played.pipes().count(3060) == 0 && played.pipes().count(4040) == 1, "a pipe long unplayed is forgotten");
    std::istringstream other("something else");
    MP_CHECK(!back.read(other) && back.pipes().size() == 3, "a file that is no record changes nothing");
  }
};
static LoadingOrderTest g_loadingOrder;

// The threads of a load leave the mouse and the console their turn (#1881).
class LoadPriorityTest final : public mp::test::Test {
public:
  LoadPriorityTest() : Test("functional.load.priority", Category::Functional) {}
  void run() override {
    int before = 0, loading = 0, again = 0, after = 0;
    // From a thread that has played nothing. The one the tests run on may be a
    // sound thread by now, and Windows moves the priority of those by itself.
    std::thread([&] {
      before = mp::stepsBehind();
      std::thread([&] {
        mp::runBehindTheDesktop();
        loading = mp::stepsBehind();
        mp::runBehindTheDesktop();
        again = mp::stepsBehind();
      }).join();
      after = mp::stepsBehind();
    }).join();
#if defined(_WIN32) || defined(__linux__)
    MP_CHECK(loading > before || before >= 5, "a loading thread stands behind the others");
#endif
    MP_CHECK(again == loading, "asked twice, it stays there");
    MP_CHECK(after == before, "and the thread that made it stays where it was");
  }
};
static LoadPriorityTest g_loadPriority;

}  // namespace

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/SampleLibrary.h"
#include "../src/mp_ui/Settings.h"
#include "../src/mp_ui/Ui.h"

#include <cmath>
#include <cstdlib>
#include <cstring>

namespace {

void writeLoop(const juce::File& f, double hz, int frames, int bits) {
  juce::WavAudioFormat wav;
  juce::StringPairArray meta;
  meta.set("NumSampleLoops", "1");
  meta.set("Loop0Start", juce::String(frames / 3));
  meta.set("Loop0End", juce::String(frames - 100));
  std::unique_ptr<juce::FileOutputStream> os(f.createOutputStream());
  std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os.release(), 48000.0, 1, bits, meta, 0));
  juce::AudioBuffer<float> tone(1, frames);
  for (int i = 0; i < frames; ++i)
    tone.setSample(0, i, 0.3f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * hz * i / 48000.0)));
  w->writeFromAudioSampleBuffer(tone, 0, frames);
}

template <typename T>
bool sameBytes(const T& a, const T& b) {
  return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(*a.data())) == 0);
}

struct Room {
  juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_play_while_loading");
  Room() {
    dir.deleteRecursively();
    dir.createDirectory();
  }
  ~Room() { dir.deleteRecursively(); }
};

class PlayWhileLoadingTest final : public mp::test::Test {
public:
  PlayWhileLoadingTest() : Test("functional.load.play-while-loading", Category::Functional) {}

  static constexpr int kFiles = 40;
  using L = mp::SampleLibrary;

  static int load(L& lib, const Room& room, const mp::OrganModel& model, bool early) {
    lib.setCacheDir(room.dir.getChildFile("cache").getFullPathName().toStdString());
    lib.setCacheMode(L::CacheMode::PerOrgan);
    lib.setCacheIdentity("Early-1", "definition 01|100");
    L::LoadOrder order;
    order.playWhileLoading = early;
    order.tiers = {{31, 32}, {5}};
    lib.setLoadOrder(order);
    lib.holdFill(true);  // the first tier comes in, the rest waits for the test
    const int n = lib.loadAll(model, room.dir.getFullPathName().toStdString(), 0, mp::LoopSelection::Longest).loaded;
    // A load that opened early writes its cache as the samples held back come.
    if (lib.filling().samples == 0) lib.finishCacheWrite(false);
    return n;
  }

  void run() override {
    Room room;
    mp::OrganModel model;
    for (int i = 1; i <= kFiles; ++i) {
      const auto name = "s" + std::to_string(i) + ".wav";
      writeLoop(room.dir.getChildFile(name), 100.0 + 7.0 * i, 6000 + 500 * i, i % 3 == 0 ? 16 : 24);
      mp::SampleRef ref;
      ref.sampleId = i;
      ref.fileName = name;
      model.samples[i] = ref;
    }
    mp::SampleRef shared;
    shared.sampleId = 100;
    shared.fileName = "s7.wav";
    model.samples[100] = shared;

    const std::pair<const char*, std::function<void(L&)>> forms[] = {
        {"as recorded", [](L&) {}},
        {"16-bit", [](L& l) { l.setStorage(mp::SampleStorage::Int16); }},
        {"20-bit", [](L& l) { l.setStorage(mp::SampleStorage::Int20); }},
        {"32-bit float", [](L& l) { l.setStorage(mp::SampleStorage::Float32); }},
        {"coded", [](L& l) { l.setCodeSamples(true); }},
    };
    for (const auto& [name, form] : forms) {
      const std::string n(name);
      room.dir.getChildFile("cache").deleteRecursively();
      L whole, early;
      form(whole);
      form(early);
      MP_CHECK(load(whole, room, model, false) == kFiles + 1, n + ": the files load");
      MP_CHECK(load(early, room, model, true) == kFiles + 1, n + ": the cache opens");

      // The first tier is there; the rest is known, and not there yet.
      MP_CHECK(early.filling().samples == kFiles - 2 && early.filling().samplesTotal == kFiles,
               n + ": two samples are in: " + std::to_string(early.filling().samples) + " to come");
      MP_CHECK(early.provider()(31) != nullptr && early.provider()(32) != nullptr, n + ": those of the first tier");
      MP_CHECK(early.provider()(5) == nullptr && early.provider()(100) == nullptr, n + ": a later one has no sound yet");
      for (int i = 1; i <= kFiles; ++i) {
        const auto *a = whole.describe(i), *b = early.describe(i);
        MP_CHECK(a != nullptr && b != nullptr && a->numFrames == b->numFrames && a->numChannels == b->numChannels &&
                     a->loopStart == b->loopStart && a->loopEnd == b->loopEnd && a->sampleRate == b->sampleRate &&
                     a->fileMidiNote == b->fileMidiNote && a->pcmScale == b->pcmScale,
                 n + ": sample " + std::to_string(i) + " is described before it is in");
      }
      MP_CHECK(std::abs(static_cast<double>(early.residentBytes()) / static_cast<double>(whole.residentBytes()) - 1.0) < 0.02,
               n + ": the memory it will take is known");
      MP_CHECK(early.codedCount() == whole.codedCount(), n + ": and what is compressed");

      early.holdFill(false);
      early.finishFill(false);
      MP_CHECK(early.filling().samples == 0 && !early.fillFailed(), n + ": the rest comes in");
      for (int i = 1; i <= kFiles; ++i) {
        const auto *a = whole.provider()(i), *b = early.provider()(i);
        MP_CHECK(b != nullptr, n + ": sample " + std::to_string(i) + " is in");
        if (b == nullptr) return;
        const bool coded = (a->coded != nullptr) == (b->coded != nullptr) &&
                           (a->coded == nullptr || sameBytes(a->coded->data, b->coded->data));
        MP_CHECK(sameBytes(a->pcm16, b->pcm16) && sameBytes(a->pcm24, b->pcm24) && sameBytes(a->pcm20, b->pcm20) &&
                     sameBytes(a->frames, b->frames) && coded,
                 n + ": sample " + std::to_string(i) + " is as the file has it");
      }
      MP_CHECK(early.provider()(100) == early.provider()(7), n + ": two samples of one file, one buffer");
    }

    // Stopped half way: what is in stays, and nothing hangs.
    {
      L early;
      room.dir.getChildFile("cache").deleteRecursively();
      load(early, room, model, false);
      load(early, room, model, true);
      early.finishFill(true);
      MP_CHECK(early.provider()(31) != nullptr && early.filling().samples == 0, "stopped, with the first samples in");
      early.clear();
      MP_CHECK(early.provider()(31) == nullptr, "and let go");
    }
    // A late sample damaged on the disk: its pipe is silent, the program
    // says so, and the next load reads the files.
    {
      auto caches = room.dir.getChildFile("cache").findChildFiles(juce::File::findFiles, false, "*.mpcache");
      MP_CHECK(caches.size() == 1, "one cache is there");
      if (caches.size() != 1) return;
      juce::MemoryBlock bytes;
      caches[0].loadFileAsData(bytes);
      auto* data = static_cast<char*>(bytes.getData());
      data[bytes.getSize() * 3 / 4] = static_cast<char>(data[bytes.getSize() * 3 / 4] ^ 0x40);
      caches[0].replaceWithData(bytes.getData(), bytes.getSize());
      L early;
      MP_CHECK(load(early, room, model, true) == kFiles + 1, "a cache damaged further on opens");
      early.holdFill(false);
      early.finishFill(false);
      int silent = 0;
      for (int i = 1; i <= kFiles; ++i) silent += early.provider()(i) == nullptr ? 1 : 0;
      MP_CHECK(early.fillFailed() && silent == 1, "one sample is missing, and said: " + std::to_string(silent));
      MP_CHECK(!caches[0].existsAsFile(), "the cache is removed");
      L again;
      MP_CHECK(load(again, room, model, true) == kFiles + 1 && again.cacheBytesRead() == 0, "the next load reads the files");
      again.holdFill(false);
      again.finishFill(false);
      again.finishCacheWrite(false);
      MP_CHECK(again.filling().samples == 0 && !again.fillFailed() && again.provider()(1) != nullptr, "all of them");
      MP_CHECK(caches[0].existsAsFile(), "and writes the cache again");
    }
  }
};
static PlayWhileLoadingTest g_playWhileLoading;

// The first load of an organ, with no cache yet: it opens after the files'
// headers and its first samples, and the cache is written as the rest come.
class PlayOnFirstLoadTest final : public mp::test::Test {
public:
  PlayOnFirstLoadTest() : Test("functional.load.play-on-first-load", Category::Functional) {}
  using L = mp::SampleLibrary;
  static constexpr int kFiles = 40;

  static bool sameSound(const mp::SampleBuffer* a, const mp::SampleBuffer* b) {
    return a != nullptr && b != nullptr && a->numFrames == b->numFrames && a->numChannels == b->numChannels &&
           a->pcmScale == b->pcmScale && a->sampleRate == b->sampleRate && a->bakedRatio == b->bakedRatio &&
           a->loopFadeBaked == b->loopFadeBaked && a->shelfBaked == b->shelfBaked && sameBytes(a->pcm16, b->pcm16) &&
           sameBytes(a->pcm24, b->pcm24) && sameBytes(a->pcm20, b->pcm20) && sameBytes(a->frames, b->frames) &&
           (a->coded == nullptr) == (b->coded == nullptr) && (a->coded == nullptr || sameBytes(a->coded->data, b->coded->data));
  }

  void run() override {
    Room room;
    mp::OrganModel model;
    for (int i = 1; i <= kFiles; ++i) {
      const auto name = "s" + std::to_string(i) + ".wav";
      writeLoop(room.dir.getChildFile(name), 100.0 + 7.0 * i, 6000 + 500 * i, i % 3 == 0 ? 16 : 24);
      mp::SampleRef ref;
      ref.sampleId = i;
      ref.fileName = name;
      model.samples[i] = ref;
    }
    mp::SampleRef shared;
    shared.sampleId = 100;
    shared.fileName = "s7.wav";
    model.samples[100] = shared;
    mp::SampleRef missing;
    missing.sampleId = 101;
    missing.fileName = "none.wav";

    const std::pair<const char*, std::function<void(L&)>> forms[] = {
        {"as recorded", [](L&) {}},
        {"16-bit", [](L& l) { l.setStorage(mp::SampleStorage::Int16); }},
        {"mono at 44.1 kHz", [](L& l) { l.setLoadMono(true); l.setLoadSampleRate(44100.0); }},
        {"32-bit float", [](L& l) { l.setStorage(mp::SampleStorage::Float32); }},
        {"coded", [](L& l) { l.setCodeSamples(true); }},
        {"retuned", [](L& l) { l.setBake(48000.0, [](mp::Id id, double) { return 1.0 + 0.0005 * static_cast<double>(id); }, "t"); }},
    };
    for (const auto& [name, form] : forms) {
      const std::string n(name);
      room.dir.getChildFile("cache").deleteRecursively();
      const auto open = [&](L& l, bool early, bool cache) {
        l.setCacheDir(room.dir.getChildFile("cache").getFullPathName().toStdString());
        l.setCacheMode(cache ? L::CacheMode::PerOrgan : L::CacheMode::Off);
        l.setCacheIdentity("Early-2", "definition 01|100");
        L::LoadOrder order;
        order.playWhileLoading = early;
        order.tiers = {{31, 32}, {5}};
        l.setLoadOrder(order);
        form(l);
        l.holdFill(early);
        return l.loadAll(model, room.dir.getFullPathName().toStdString(), 0, mp::LoopSelection::Longest).loaded;
      };
      L whole, early;
      MP_CHECK(open(whole, false, false) == kFiles + 1, n + ": the files load");
      MP_CHECK(open(early, true, true) == kFiles + 1, n + ": the first load opens early");
      MP_CHECK(early.filling().samples == kFiles - 2, n + ": two samples are in: " + std::to_string(early.filling().samples) + " to come");
      MP_CHECK(early.provider()(31) != nullptr && early.provider()(5) == nullptr, n + ": those of the first tier");
      for (int i = 1; i <= kFiles; ++i) {
        const auto *a = whole.describe(i), *b = early.describe(i);
        MP_CHECK(a != nullptr && b != nullptr && a->numFrames == b->numFrames && a->numChannels == b->numChannels &&
                     a->loopStart == b->loopStart && a->loopEnd == b->loopEnd && a->releaseCue == b->releaseCue &&
                     a->sampleRate == b->sampleRate && a->fileMidiNote == b->fileMidiNote && a->bakedRatio == b->bakedRatio,
                 n + ": sample " + std::to_string(i) + " is described by its header");
      }
      early.holdFill(false);
      early.finishFill(false);
      early.finishCacheWrite(false);
      MP_CHECK(early.filling().samples == 0 && !early.fillFailed(), n + ": the rest comes in");
      for (int i = 1; i <= kFiles; ++i)
        MP_CHECK(sameSound(whole.provider()(i), early.provider()(i)), n + ": sample " + std::to_string(i) + " is as a whole load has it");
      MP_CHECK(early.provider()(100) == early.provider()(7), n + ": two samples of one file, one buffer");
      // The cache written meanwhile is a whole one.
      L again;
      MP_CHECK(open(again, false, true) == kFiles + 1 && again.cacheBytesRead() > 0, n + ": the next load reads the cache");
      for (int i = 1; i <= kFiles; ++i)
        MP_CHECK(sameSound(whole.provider()(i), again.provider()(i)), n + ": and sample " + std::to_string(i) + " is the same");
    }

    // Left half way, for another organ: no cache stays, and nothing hangs.
    room.dir.getChildFile("cache").deleteRecursively();
    {
      L l;
      l.setCacheDir(room.dir.getChildFile("cache").getFullPathName().toStdString());
      l.setCacheMode(L::CacheMode::PerOrgan);
      L::LoadOrder order;
      order.playWhileLoading = true;
      order.tiers = {{31}};
      l.setLoadOrder(order);
      l.holdFill(true);
      model.samples[101] = missing;
      const auto report = l.loadAll(model, room.dir.getFullPathName().toStdString(), 0, mp::LoopSelection::Longest);
      MP_CHECK(report.loaded == kFiles + 1 && report.missing == 1, "a missing file is counted before the organ opens");
    }
    MP_CHECK(room.dir.getChildFile("cache").findChildFiles(juce::File::findFiles, false, "*.mpcache*").isEmpty(), "an organ left half way leaves no cache");
  }
};
static PlayOnFirstLoadTest g_playOnFirstLoad;

// The memory full before all are in: the most wanted stay, the others are read
// as keys ask for them, within the budget and only let go in silence. From the
// sample files and from a cache larger than the memory.
class MemoryFullTest final : public mp::test::Test {
public:
  MemoryFullTest() : Test("functional.load.memory-full", Category::Functional) {}
  using L = mp::SampleLibrary;
  static constexpr int kFiles = 40;

  static void setUp(L& l, const Room& room, bool early, bool cache) {
    l.setCacheDir(room.dir.getChildFile("cache").getFullPathName().toStdString());
    l.setCacheMode(cache ? L::CacheMode::PerOrgan : L::CacheMode::Off);
    l.setCacheIdentity("Full-1", "definition 01|100");
    L::LoadOrder order;
    order.playWhileLoading = early;
    order.tiers = {{31, 32}, {5}};
    order.keepMostUsed = true;
    l.setLoadOrder(order);
  }
  // The bytes of the samples in memory now.
  static int64_t inMemory(const L& l) {
    int64_t n = 0;
    for (int i = 1; i <= kFiles; ++i)
      if (const auto* b = l.describe(i); b != nullptr && b->here()) n += b->residentBytes();
    return n;
  }
  static const mp::SampleBuffer* ask(const L& l, int id) {
    const auto provide = l.provider();
    for (int i = 0; i < 2000; ++i) {
      if (const auto* b = provide(id)) return b;
      juce::Thread::sleep(2);
    }
    return nullptr;
  }

  void run() override {
    Room room;
    mp::OrganModel model;
    for (int i = 1; i <= kFiles; ++i) {
      const auto name = "s" + std::to_string(i) + ".wav";
      writeLoop(room.dir.getChildFile(name), 100.0 + 7.0 * i, 6000 + 500 * i, i % 3 == 0 ? 16 : 24);
      mp::SampleRef ref;
      ref.sampleId = i;
      ref.fileName = name;
      model.samples[i] = ref;
    }
    const auto root = room.dir.getFullPathName().toStdString();
    const auto cacheFile = [&] {
      const auto found = room.dir.getChildFile("cache").findChildFiles(juce::File::findFiles, false, "*.mpcache");
      return found.size() == 1 ? found[0] : juce::File();
    };

    const std::pair<const char*, std::function<void(L&)>> forms[] = {
        {"as recorded", [](L&) {}},
        {"coded", [](L& l) { l.setCodeSamples(true); }},
    };
    for (const auto& [name, form] : forms) {
      const std::string n(name);
      room.dir.getChildFile("cache").deleteRecursively();
      L whole;
      setUp(whole, room, false, true);
      form(whole);
      MP_CHECK(whole.loadAll(model, root, 0, mp::LoopSelection::Longest).loaded == kFiles, n + ": the files load");
      whole.finishCacheWrite(false);
      const auto wholeSize = cacheFile().getSize();
      const int64_t all = whole.residentBytes(), budget = all / 2;
      MP_CHECK(wholeSize > 0, n + ": and leave a cache");
      room.dir.getChildFile("cache").deleteRecursively();

      for (const bool fromCache : {false, true}) {
        const std::string what = n + (fromCache ? ", from a cache" : ", from the files");
        std::atomic<bool> busy{false};
        mp::LoadProgress progress;
        progress.resetBudget(budget);
        L l;
        setUp(l, room, true, true);
        form(l);
        l.setCacheBusy([&busy] { return busy.load(); });
        const auto report = l.loadAll(model, root, 0, mp::LoopSelection::Longest, &progress);
        MP_CHECK(report.loaded == kFiles && !progress.overBudget.load(), what + ": the organ opens whole");
        MP_CHECK((l.cacheBytesRead() > 0) == fromCache, what + ": read from there");
        l.finishFill(false);
        l.finishCacheWrite(false);
        const auto left = l.leftOnDisk();
        MP_CHECK(left.samples > 0 && left.samples < kFiles && left.bytes > 0 && left.bytes < left.bytesTotal,
                 what + ": some stay on the disk: " + std::to_string(left.samples));
        MP_CHECK(l.filling().samples == 0 && l.mayStillCome() && !l.fillFailed() && !l.fillOutOfMemory(),
                 what + ": nothing more comes unasked");
        // Against a new thread: this one may keep the priority of a sound thread.
        int ordinary = 0;
        std::thread([&] { ordinary = mp::stepsBehind(); }).join();
        MP_CHECK(l.keysServedBehindForTests() == ordinary,
                 what + ": what a key asks for does not wait behind the load: " + std::to_string(l.keysServedBehindForTests()) +
                     " and " + std::to_string(ordinary));
        MP_CHECK(l.describe(31)->here() && l.describe(32)->here() && l.describe(5)->here(), what + ": the most wanted stay");
        MP_CHECK(inMemory(l) <= budget, what + ": within the budget");
        MP_CHECK(cacheFile().getSize() == wholeSize, what + ": the cache holds the whole organ");

        // Every sample, asked for one after another: each comes in as a whole
        // load has it, and others make way.
        for (int round = 0; round < 2; ++round)
          for (int i = 1; i <= kFiles; ++i) {
            const auto* got = ask(l, i);
            MP_CHECK(got != nullptr, what + ": sample " + std::to_string(i) + " comes when asked");
            MP_CHECK(PlayOnFirstLoadTest::sameSound(whole.provider()(i), got), what + ": and sounds as it should: " + std::to_string(i));
            MP_CHECK(inMemory(l) <= budget, what + ": still within the budget: " + std::to_string(inMemory(l)));
          }

        // While something sounds, nothing is let go.
        busy.store(true);
        juce::Thread::sleep(100);
        std::vector<int> held;
        for (int i = 1; i <= kFiles; ++i)
          if (l.describe(i)->here()) held.push_back(i);
        for (int k = 0; k < 100; ++k) {
          for (int i = 1; i <= kFiles; ++i) (void)l.provider()(i);
          juce::Thread::sleep(2);
        }
        for (const int i : held) MP_CHECK(l.describe(i)->here(), what + ": sample " + std::to_string(i) + " is kept while something sounds");
        MP_CHECK(inMemory(l) <= budget, what + ": and the budget holds");
        busy.store(false);
        for (int i = 1; i <= kFiles; ++i) MP_CHECK(ask(l, i) != nullptr, what + ": in silence they come again");
        MP_CHECK(cacheFile().getSize() == wholeSize, what + ": the cache is as it was");

        if (!fromCache) {
          // The cache written beside it reads back as the whole organ.
          L again;
          setUp(again, room, false, true);
          form(again);
          MP_CHECK(again.loadAll(model, root, 0, mp::LoopSelection::Longest).loaded == kFiles && again.cacheBytesRead() > 0,
                   what + ": the next load reads the cache");
          for (int i = 1; i <= kFiles; ++i)
            MP_CHECK(PlayOnFirstLoadTest::sameSound(whole.provider()(i), again.provider()(i)),
                     what + ": and sample " + std::to_string(i) + " is whole in it");
        }
      }
    }

    // Stop loading: it stops at the limit as a whole load does, with no cache.
    room.dir.getChildFile("cache").deleteRecursively();
    {
      mp::LoadProgress progress;
      progress.resetBudget(400000);
      L l;
      setUp(l, room, true, true);
      L::LoadOrder order;
      order.playWhileLoading = true;
      l.setLoadOrder(order);
      const auto report = l.loadAll(model, root, 0, mp::LoopSelection::Longest, &progress);
      l.finishCacheWrite(false);
      MP_CHECK(report.loaded > 0 && report.loaded < kFiles && progress.overBudget.load(),
               "stop loading: part of it, and said: " + std::to_string(report.loaded));
      MP_CHECK(cacheFile() == juce::File(), "stop loading: no cache of a part");
    }
    // Cancelled while the first samples come in: what is in stays and sounds.
    {
      mp::LoadProgress progress;
      progress.resetBudget(int64_t{1} << 30);
      std::atomic<int> asked{0};
      progress.freeMemory = [&] {
        if (++asked == 3) progress.cancelled.store(true);
        return int64_t{1} << 40;
      };
      L l;
      setUp(l, room, true, true);
      L::LoadOrder order;
      order.playWhileLoading = true;
      order.keepMostUsed = true;
      order.tiers.resize(1);
      for (int i = 1; i <= kFiles; ++i) order.tiers[0].push_back(i);
      l.setLoadOrder(order);
      const auto report = l.loadAll(model, root, 0, mp::LoopSelection::Longest, &progress);
      l.finishCacheWrite(false);
      int sounding = 0;
      for (int i = 1; i <= kFiles; ++i) sounding += l.provider()(i) != nullptr ? 1 : 0;
      MP_CHECK(report.loaded > 0 && report.loaded < kFiles && sounding == report.loaded,
               "cancelled: what was read is kept: " + std::to_string(report.loaded) + ", " + std::to_string(sounding));
      MP_CHECK(cacheFile() == juce::File(), "cancelled: no cache of a part");
    }

    // Closed at any point: nothing hangs.
    room.dir.getChildFile("cache").deleteRecursively();
    for (int k = 0; k < 24; ++k) {
      std::atomic<bool> busy{k % 3 == 0};
      mp::LoadProgress progress;
      progress.resetBudget(400000);
      L l;
      setUp(l, room, true, k % 2 == 0);
      l.setCacheBusy([&busy] { return busy.load(); });
      l.loadAll(model, root, 0, mp::LoopSelection::Longest, &progress);
      juce::Thread::sleep(k);
      for (int i = 1; i <= kFiles; i += 3) (void)l.provider()(i);
      juce::Thread::sleep(k / 2);
      if (k % 4 == 1) l.clear();
    }
  }
};
static MemoryFullTest g_memoryFull;

// Eight pipes of one stop, a file each; with `releaseFrames` a release each.
juce::File writeEight(const juce::File& root, int frames = 48000, int releaseFrames = 0) {
  const auto defs = root.getChildFile("OrganDefinitions");
  const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
  defs.createDirectory();
  pkg.createDirectory();
  juce::String samples, pipes, layers, attacks, releases;
  for (int i = 0; i < 8; ++i) {
    const juce::String file = "p" + juce::String(i) + ".wav";
    writeLoop(pkg.getChildFile(file), 220.0 + 20.0 * i, frames, 24);
    samples << "<Sample><SampleID>" << 101 + i << "</SampleID><InstallationPackageID>1</InstallationPackageID><SampleFilename>" << file
            << "</SampleFilename></Sample>";
    pipes << "<Pipe_SoundEngine01><PipeID>" << 301 + i << "</PipeID><RankID>201</RankID><NormalMIDINoteNumber>" << 36 + i
          << "</NormalMIDINoteNumber></Pipe_SoundEngine01>";
    layers << "<Pipe_SoundEngine01_Layer><LayerID>" << 401 + i << "</LayerID><PipeID>" << 301 + i << "</PipeID></Pipe_SoundEngine01_Layer>";
    attacks << "<Pipe_SoundEngine01_AttackSample><UniqueID>" << 501 + i << "</UniqueID><LayerID>" << 401 + i << "</LayerID><SampleID>"
            << 101 + i << "</SampleID></Pipe_SoundEngine01_AttackSample>";
    if (releaseFrames <= 0) continue;
    writeLoop(pkg.getChildFile("r" + file), 225.0 + 20.0 * i, releaseFrames, 24);
    samples << "<Sample><SampleID>" << 121 + i << "</SampleID><InstallationPackageID>1</InstallationPackageID><SampleFilename>r" << file
            << "</SampleFilename></Sample>";
    releases << "<Pipe_SoundEngine01_ReleaseSample><UniqueID>" << 601 + i << "</UniqueID><LayerID>" << 401 + i << "</LayerID><SampleID>"
             << 121 + i << "</SampleID></Pipe_SoundEngine01_ReleaseSample>";
  }
  const auto odf = defs.getChildFile("eight.Organ_Hauptwerk_xml");
  odf.replaceWithText(
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
      "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Eight</Identification_Name>"
      "<Identification_UniqueOrganID>1844</Identification_UniqueOrganID></_General></ObjectList>"
      "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
      "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
      "<ObjectList ObjectType=\"Sample\">" + samples + "</ObjectList>"
      "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>A</Name></Rank></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01\">" + pipes + "</ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">" + layers + "</ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">" + attacks + "</ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01_ReleaseSample\">" + releases + "</ObjectList>"
      "<ObjectList ObjectType=\"Keyboard\"><Keyboard><KeyboardID>701</KeyboardID><Name>I</Name>"
      "<DefaultInputOutputKeyboardAsgnCode>1</DefaultInputOutputKeyboardAsgnCode>"
      "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard></ObjectList>"
      "<ObjectList ObjectType=\"Division\"><Division><DivisionID>801</DivisionID><Name>G</Name></Division></ObjectList>"
      "<ObjectList ObjectType=\"KeyAction\"><KeyAction><SourceKeyboardID>701</SourceKeyboardID>"
      "<DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>801</DestDivisionID>"
      "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode>"
      "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction></ObjectList>"
      "<ObjectList ObjectType=\"Stop\"><Stop><StopID>901</StopID><Name>A</Name><DivisionID>801</DivisionID>"
      "<ControllingSwitchID>1101</ControllingSwitchID></Stop></ObjectList>"
      "<ObjectList ObjectType=\"StopRank\"><StopRank><StopID>901</StopID><RankID>201</RankID>"
      "<MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
      "<NumberOfMappedDivisionInputNodes>8</NumberOfMappedDivisionInputNodes></StopRank></ObjectList>"
      "<ObjectList ObjectType=\"Switch\"><Switch><SwitchID>1101</SwitchID><Name>A</Name><Latching>Y</Latching></Switch></ObjectList>"
      "</Hauptwerk>");
  return odf;
}

// A player who never pauses, with more pipes asked for than the memory holds:
// the load still comes to its end. It waited for a moment without a wish, and
// a bounce or a cache write waited with it.
class MemoryFullPlayedTest final : public mp::test::Test {
public:
  MemoryFullPlayedTest() : Test("functional.load.memory-full-played", Category::Functional) {}
  void run() override {
    using L = mp::SampleLibrary;
    Room room;
    mp::OrganModel model;
    constexpr int kFiles = MemoryFullTest::kFiles;
    for (int i = 1; i <= kFiles; ++i) {
      const auto name = "s" + std::to_string(i) + ".wav";
      writeLoop(room.dir.getChildFile(name), 100.0 + 7.0 * i, 6000 + 500 * i, 24);
      mp::SampleRef ref;
      ref.sampleId = i;
      ref.fileName = name;
      model.samples[i] = ref;
    }
    const auto root = room.dir.getFullPathName().toStdString();
    L whole;
    MemoryFullTest::setUp(whole, room, false, false);
    MP_CHECK(whole.loadAll(model, root, 0, mp::LoopSelection::Longest).loaded == kFiles, "the files load");
    for (int round = 0; round < 5; ++round) {
      mp::LoadProgress progress;
      progress.resetBudget(whole.residentBytes() / 2);
      L l;
      MemoryFullTest::setUp(l, room, true, false);
      l.loadAll(model, root, 0, mp::LoopSelection::Longest, &progress);
      std::atomic<bool> playing{true}, done{false};
      std::thread player([&] {
        while (playing.load()) {
          for (int i = 1; i <= kFiles; ++i) (void)l.provider()(i);
          std::this_thread::yield();
        }
      });
      std::thread finish([&] {
        l.finishFill(false);
        done.store(true);
      });
      for (int waited = 0; waited < 2000 && !done.load(); ++waited) juce::Thread::sleep(10);
      const bool ended = done.load();
      if (!ended) l.finishFill(true);  // lets the waiting thread go
      finish.join();
      playing.store(false);
      player.join();
      MP_CHECK(ended, "the load ends while the keys go on asking, round " + std::to_string(round));
      MP_CHECK(l.leftOnDisk().samples > 0, "with the memory full");
    }
  }
};
static MemoryFullPlayedTest g_memoryFullPlayed;

// The memory was full, and the keys brought in every sample that had stayed
// out: whoever waits for the load is let go. It waited for the thread that
// serves the keys, which goes on for as long as the organ is open.
class MemoryFullAllInTest final : public mp::test::Test {
public:
  MemoryFullAllInTest() : Test("functional.load.memory-full-all-in", Category::Functional) {}
  void run() override {
    using L = mp::SampleLibrary;
    Room room;
    mp::OrganModel model;
    constexpr int kFiles = MemoryFullTest::kFiles;
    for (int i = 1; i <= kFiles; ++i) {
      const auto name = "s" + std::to_string(i) + ".wav";
      writeLoop(room.dir.getChildFile(name), 100.0 + 7.0 * i, 6000 + 500 * i, 24);
      mp::SampleRef ref;
      ref.sampleId = i;
      ref.fileName = name;
      model.samples[i] = ref;
    }
    const auto root = room.dir.getFullPathName().toStdString();
    L whole;
    MemoryFullTest::setUp(whole, room, false, false);
    MP_CHECK(whole.loadAll(model, root, 0, mp::LoopSelection::Longest).loaded == kFiles, "the files load");
    // Room for all of them, a quarter of it kept for the keys: a few stay out.
    mp::LoadProgress progress;
    progress.resetBudget(whole.residentBytes() * 6 / 5);
    L l;
    MemoryFullTest::setUp(l, room, true, false);
    l.loadAll(model, root, 0, mp::LoopSelection::Longest, &progress);
    for (int waited = 0; waited < 2000 && l.leftOnDisk().samples == 0; ++waited) juce::Thread::sleep(5);
    MP_CHECK(l.leftOnDisk().samples > 0, "the memory is full");
    for (int i = 1; i <= kFiles; ++i)
      MP_CHECK(MemoryFullTest::ask(l, i) != nullptr, "a key brings in sample " + std::to_string(i));
    MP_CHECK(l.leftOnDisk().samples == 0, "all of them are in");
    std::atomic<bool> done{false};
    std::thread finish([&] {
      l.finishFill(false);
      done.store(true);
    });
    for (int waited = 0; waited < 1000 && !done.load(); ++waited) juce::Thread::sleep(10);
    const bool ended = done.load();
    if (!ended) l.finishFill(true);  // lets the waiting thread go
    finish.join();
    MP_CHECK(ended, "nothing is waited for");
  }
};
static MemoryFullAllInTest g_memoryFullAllIn;

class KeyBeforeItsPipeTest final : public mp::test::Test {
public:
  KeyBeforeItsPipeTest() : Test("functional.load.key-before-its-pipe", Category::Functional) {}

  // One block with these messages, and its loudest sample.
  static float block(mp::MasterpieceProcessor& p, std::initializer_list<juce::MidiMessage> messages = {}) {
    juce::AudioBuffer<float> buf(2, 256);
    buf.clear();
    juce::MidiBuffer m;
    for (const auto& one : messages) m.addEvent(one, 0);
    p.processBlock(buf, m);
    return buf.getMagnitude(0, 256);
  }

  void run() override {
    Room room;
    const auto odf = writeEight(room.dir);
    const auto start = [&](mp::MasterpieceProcessor& p) {
      p.setCacheDirectory(room.dir.getChildFile("cache"));
      p.setCacheMode(mp::SampleLibrary::CacheMode::PerOrgan);
      p.prepareToPlay(48000.0, 256);
      const bool ok = p.loadOrgan(odf, 0, false).ok;
      p.setStopEngaged(901, true);
      return ok;
    };
    {
      // The first load reads the files; keys 38 and 39 are played.
      mp::MasterpieceProcessor p;
      p.setPlayWhileLoading(true);
      MP_CHECK(start(p) && p.samplesFilling().samples == 0, "the first load reads every file");
      block(p, {juce::MidiMessage::noteOn(1, 38, 0.8f), juce::MidiMessage::noteOn(1, 39, 0.8f)});
      block(p, {juce::MidiMessage::noteOff(1, 38), juce::MidiMessage::noteOff(1, 39)});
      block(p, {juce::MidiMessage::noteOn(1, 39, 0.8f)});
      block(p, {juce::MidiMessage::noteOff(1, 39)});
      p.savePlayedPipes(true);
    }
    {
      mp::MasterpieceProcessor p;
      p.setPlayWhileLoading(true);
      p.holdSampleFill(true);
      MP_CHECK(start(p), "the second load opens the cache");
      MP_CHECK(p.playedPipesKnown() == 2, "the pipes played are remembered: " + std::to_string(p.playedPipesKnown()));
      MP_CHECK(p.samplesFilling().samples == 6, "and in memory first, the other six to come: " +
                                                    std::to_string(p.samplesFilling().samples));
      // A pipe that is in sounds at once.
      block(p, {juce::MidiMessage::noteOn(1, 38, 0.8f)});
      MP_CHECK(block(p) > 0.01f, "a pipe of the last session sounds");
      block(p, {juce::MidiMessage::noteOff(1, 38)});
      for (int i = 0; i < 400; ++i) block(p);
      MP_CHECK(block(p) < 0.0001f, "silence");
      // Two on their way: silent, one let go before it comes.
      block(p, {juce::MidiMessage::noteOn(1, 36, 0.8f), juce::MidiMessage::noteOn(1, 42, 0.8f)});
      for (int i = 0; i < 20; ++i) block(p);
      MP_CHECK(block(p) < 0.0001f, "a pipe on its way is silent");
      block(p, {juce::MidiMessage::noteOff(1, 42)});
      p.holdSampleFill(false);
      p.finishLoadingSamples();
      float loudest = 0.0f;
      for (int i = 0; i < 40; ++i) loudest = std::max(loudest, block(p));
      MP_CHECK(loudest > 0.01f, "the held key sounds once its pipe is in");
      MP_CHECK(p.voiceEngine().activeVoiceCount() == 1, "the key let go does not: " +
                                                            std::to_string(p.voiceEngine().activeVoiceCount()) + " voices");
      block(p, {juce::MidiMessage::noteOff(1, 36)});
      for (int i = 0; i < 400; ++i) block(p);
      MP_CHECK(block(p) < 0.0001f, "and it stops with its key");
      p.forgetPlayedPipes();
    }
    {
      // Off: everything in memory before the organ opens.
      mp::MasterpieceProcessor p;
      p.setPlayWhileLoading(false);
      MP_CHECK(start(p) && p.samplesFilling().samples == 0 && p.playedPipesKnown() == 0,
               "off, the organ opens with every pipe, and the record is gone");
      p.setPlayWhileLoading(true);
    }
  }
};
static KeyBeforeItsPipeTest g_keyBeforeItsPipe;

// While the rest of the samples come in, the console is the player's: no
// window is over it (#1862), the status bar shows the progress with a button
// to cancel it, the mixer keeps its strips (#1859), and a blower left running does not count as playing (#1861).
class ConsoleWhileLoadingTest final : public mp::test::Test {
public:
  ConsoleWhileLoadingTest() : Test("functional.load.console-while-loading", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    Room room;
    const auto odf = writeEight(room.dir);
    const auto start = [&](mp::MasterpieceProcessor& p) {
      p.setCacheDirectory(room.dir.getChildFile("cache"));
      p.setCacheMode(mp::SampleLibrary::CacheMode::PerOrgan);
      p.setPlayWhileLoading(true);
      p.prepareToPlay(48000.0, 256);
      return p.loadOrgan(odf, 0, false);
    };
    const auto block = [](mp::MasterpieceProcessor& p, const juce::MidiMessage& m) {
      juce::AudioBuffer<float> buf(2, 256);
      buf.clear();
      juce::MidiBuffer midi;
      midi.addEvent(m, 0);
      p.processBlock(buf, midi);
    };
    {
      // Two keys played, so the next load has pipes to bring in first.
      mp::MasterpieceProcessor p;
      MP_CHECK(start(p).ok, "the first load");
      p.setStopEngaged(901, true);
      MP_CHECK(!p.beingPlayed(), "no key was touched: not being played");
      block(p, juce::MidiMessage::noteOn(1, 38, 0.8f));
      MP_CHECK(p.beingPlayed(), "a key down: being played");
      block(p, juce::MidiMessage::noteOff(1, 38));
      MP_CHECK(p.beingPlayed(), "and for a moment after");
      juce::Thread::sleep(static_cast<int>(mp::MasterpieceProcessor::kPlayedForMs) + 100);
      MP_CHECK(!p.beingPlayed(), "then no longer");
      p.savePlayedPipes(true);

      mp::ui::MixerPanel strips(p);
      MP_CHECK(strips.settled(), "the organ's strips stay as built");
      mp::ui::MixerPanel outputs(p, mp::ui::MixerPanel::Part::Outputs);
      MP_CHECK(outputs.settled(), "and the outputs' strips");
    }
    mp::MasterpieceProcessor p;
    p.holdSampleFill(true);
    const auto loaded = start(p);
    MP_CHECK(loaded.ok && p.samplesFilling().samples > 0, "the organ opens with samples still to come");
    p.setRateAndBufferSizeDetails(48000.0, 256);  // the blocks are timed
    MP_CHECK(!p.limitsVoicesForTests(), "no block yet");
    block(p, juce::MidiMessage::noteOn(1, 38, 0.8f));
    MP_CHECK(p.limitsVoicesForTests(), "the automatic limit is on while samples come in");
    block(p, juce::MidiMessage::noteOff(1, 38));
    {
      mp::ui::MasterpieceEditor editor(p);
      editor.setSize(1200, 700);
      const auto modal = [] { return juce::ModalComponentManager::getInstance()->getNumModalComponents(); };
      const int before = modal();
      editor.showLoadingForTest();
      MP_CHECK(modal() == before + 1, "the load itself keeps the console from being touched");
      editor.organLoadedForTest(loaded, false);
      MP_CHECK(editor.loadWindowForTest() == nullptr, "the window goes when the organ can play");
      MP_CHECK(modal() == before, "and the console takes clicks");
      // Until the status bar's timer has said it: a busy Mac needs longer than
      // a few ticks of it.
      const auto look = [&editor](const char* until) {
        for (int i = 0; i < 100; ++i) {
          juce::Thread::sleep(100);
          juce::Timer::callPendingTimersSynchronously();
          if (editor.statusForTest().contains(until)) return;
        }
      };
      look("reduced performance");
      auto& cancel = editor.cancelFillForTest();
      MP_CHECK(editor.statusForTest().startsWith("reduced performance while loading: "), "the status bar says so: " + editor.statusForTest().toStdString());
      MP_CHECK(cancel.isVisible() && cancel.getWidth() > 60 && cancel.getY() >= 670, "with Cancel loading beside it");
      cancel.onClick();
      look("INCOMPLETE");
      MP_CHECK(p.samplesFilling().samples == 0 && !cancel.isVisible(), "pressed, the load ends and the button goes");
      MP_CHECK(editor.statusForTest().contains("INCOMPLETE") && !editor.statusForTest().contains("reduced performance"),
               "and the organ is said to be incomplete: " + editor.statusForTest().toStdString());
    }
    p.holdSampleFill(false);
    p.finishLoadingSamples();
    block(p, juce::MidiMessage::noteOn(1, 40, 0.8f));
    MP_CHECK(!p.limitsVoicesForTests(), "then it is as the player set it");
    p.forgetPlayedPipes();
  }
};
static ConsoleWhileLoadingTest g_consoleWhileLoading;

// The box to name a mix stays open while the mixer follows the organ (#1859):
// strips built again at every tick took it away as it opened.
class MixerNameStaysOpenTest final : public mp::test::Test {
public:
  MixerNameStaysOpenTest() : Test("functional.ui.mixer-name-stays", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    Room room;
    mp::MasterpieceProcessor p;
    p.setCacheDirectory(room.dir.getChildFile("cache"));
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(writeEight(room.dir), 0, false).ok, "the organ loads");
    MP_CHECK(!p.organModel().ranks.empty(), "with a rank to mix");
    mp::MasterpieceProcessor::RankMix mix;
    mix.id = 1;
    mix.name = "Chamade";
    mix.ranks.push_back(p.organModel().ranks.begin()->first);
    p.setRankMixes({mix});

    mp::ui::MixerPanel strips(p);
    strips.setSize(1200, 500);
    strips.setVisible(true);
    strips.addToDesktop(0);
    juce::Component::SafePointer<juce::Label> name = labelReading(strips, "Chamade");
    MP_CHECK(name != nullptr, "the mix has its strip");
    if (name != nullptr) {
      name->showEditor();
      MP_CHECK(name->isBeingEdited(), "its name opens to be typed");
      if (auto* box = name->getCurrentTextEditor()) box->setText("Trompet", false);
      // The mixer looks at the organ several times a second.
      for (int i = 0; i < 15; ++i) {
        juce::Thread::sleep(60);
        juce::Timer::callPendingTimersSynchronously();
      }
      MP_CHECK(name != nullptr && name->isBeingEdited(), "and stays open while the mixer follows the organ");
      if (name != nullptr) name->hideEditor(false);
      MP_CHECK(p.rankMixes().size() == 1 && p.rankMixes()[0].name == "Trompet", "the name typed is the mix's");
    }
    strips.removeFromDesktop();
  }

private:
  static juce::Label* labelReading(juce::Component& c, const juce::String& text) {
    for (auto* child : c.getChildren()) {
      if (auto* l = dynamic_cast<juce::Label*>(child); l != nullptr && l->getText() == text) return l;
      if (auto* found = labelReading(*child, text)) return found;
    }
    return nullptr;
  }
};
static MixerNameStaysOpenTest g_mixerNameStaysOpen;

// Off, the default: every sample is in before the organ opens, from the files
// and from the cache. On: both open early.
class OpensWholeTest final : public mp::test::Test {
public:
  OpensWholeTest() : Test("functional.load.opens-whole", Category::Functional) {}

  void run() override {
    Room room;
    mp::OrganModel model;
    int64_t bytes = 0;
    for (int i = 1; i <= 40; ++i) {
      mp::SampleRef ref;
      ref.sampleId = i;
      ref.fileName = "s" + std::to_string(i) + ".wav";
      const auto file = room.dir.getChildFile(ref.fileName);
      writeLoop(file, 100.0 + 7.0 * i, 6000, 24);
      bytes += file.getSize();
      model.samples[i] = ref;
    }
    const auto coming = [&](bool early, int64_t budget) {
      mp::SampleLibrary l;
      l.setCacheDir(room.dir.getChildFile("cache").getFullPathName().toStdString());
      l.setCacheMode(mp::SampleLibrary::CacheMode::PerOrgan);
      l.setCacheIdentity("First-1", "definition 01|100");
      mp::SampleLibrary::LoadOrder order;
      order.playWhileLoading = early;
      order.keepMostUsed = true;
      order.tiers = {{31, 32}, {5}};
      l.setLoadOrder(order);
      l.holdFill(true);
      mp::LoadProgress progress;
      progress.resetBudget(budget);
      const auto report = l.loadAll(model, room.dir.getFullPathName().toStdString(), 0, mp::LoopSelection::Longest, &progress);
      MP_CHECK(report.loaded == 40, "all are counted: " + std::to_string(report.loaded));
      const int left = l.filling().samples;
      l.holdFill(false);
      l.finishFill(false);
      l.finishCacheWrite(false);
      return left;
    };
    const auto forget = [&] { room.dir.getChildFile("cache").deleteRecursively(); };
    MP_CHECK(coming(false, bytes * 4) == 0, "off: the first load reads every sample first");
    MP_CHECK(coming(false, bytes * 4) == 0, "and so does the next, from the cache");
    MP_CHECK(coming(true, bytes * 4) == 38, "on: the cache opens after the first tier");
    forget();
    MP_CHECK(coming(true, bytes * 4) == 38, "and the first load too");
  }
};
static OpensWholeTest g_opensWhole;

// A sound that never stops, such as a blower, with no key down: the cache is
// written all the same (#1861).
class CacheBesideBlowerTest final : public mp::test::Test {
public:
  CacheBesideBlowerTest() : Test("functional.load.cache-beside-blower", Category::Functional) {}

  void run() override {
    Room room;
    mp::OrganModel model;
    for (int i = 1; i <= 12; ++i) {
      mp::SampleRef ref;
      ref.sampleId = i;
      ref.fileName = "s" + std::to_string(i) + ".wav";
      writeLoop(room.dir.getChildFile(ref.fileName), 100.0 + 7.0 * i, 6000, 24);
      model.samples[i] = ref;
    }
    std::atomic<bool> playing{true};
    mp::SampleLibrary l;
    l.setCacheDir(room.dir.getChildFile("cache").getFullPathName().toStdString());
    l.setCacheMode(mp::SampleLibrary::CacheMode::PerOrgan);
    l.setCacheIdentity("Blower-1", "definition 01|100");
    l.setCacheWhilePlaying(true);
    l.setCacheBusy([] { return true; });
    l.setPlaying([&playing] { return playing.load(); });
    MP_CHECK(l.loadAll(model, room.dir.getFullPathName().toStdString(), 0, mp::LoopSelection::Longest).loaded == 12, "the files load");
    juce::Thread::sleep(300);
    MP_CHECK(l.cacheWriting(), "the cache waits while keys are down");
    playing = false;
    for (int i = 0; i < 1000 && l.cacheWriting(); ++i) juce::Thread::sleep(10);
    MP_CHECK(!l.cacheWriting(), "and is written once they are up, with the blower running");
    l.finishCacheWrite(true);
    MP_CHECK(room.dir.getChildFile("cache").findChildFiles(juce::File::findFiles, false, "*.mpcache").size() == 1, "the cache is there");
  }
};
static CacheBesideBlowerTest g_cacheBesideBlower;

// The whole program with a memory that holds part of the organ: a key on a
// pipe left on the disk sounds, at the first load and from the cache.
class KeyOnDiskTest final : public mp::test::Test {
public:
  KeyOnDiskTest() : Test("functional.load.key-on-disk", Category::Functional) {}

  void run() override {
    Room room;
    const juce::File odf = writeEight(room.dir, 480000);
    const auto suiteCache = mp::MasterpieceProcessor::defaultCacheDirectory();
    // Not played while it loads, the organ keeps what fits just the same.
    for (const int round : {0, 1, 2, 3}) {
      const bool fromCache = (round & 1) != 0, early = round < 2;
      const std::string what = std::string(fromCache ? "from the cache" : "from the files") + (early ? "" : ", opened whole");
      const auto cache = room.dir.getChildFile(early ? "cache" : "cache-whole");
      cache.createDirectory();
      mp::MasterpieceProcessor::setCacheDirectoryForTests(cache);
      mp::MasterpieceProcessor p;
      p.setPlayWhileLoading(early);
      p.setCacheMode(mp::SampleLibrary::CacheMode::PerOrgan);
      p.prepareToPlay(48000.0, 256);
      // The limit below decides, whatever this computer has free.
      p.memoryProbe = [] { return int64_t{1} << 40; };
      // Room for the voices, and for some of the eight pipes of 1.4 MB.
      const int64_t voices = p.voicePoolBytes(p.voicePool(), mp::MasterpieceProcessor::kShortestRingSeconds);
      p.overrideMemoryLimitMB(static_cast<int>(voices / (1024 * 1024)) + 6);
      MP_CHECK(p.loadOrgan(odf, 0, false).ok, what + ": the organ opens");
      p.setStopEngaged(901, true);
      p.finishLoadingSamples();
      while (p.cacheWriting()) juce::Thread::sleep(5);
      const auto left = p.samplesLeftOnDisk();
      MP_CHECK(left.samples > 0 && left.samples < 8, what + ": part of it is on the disk: " + std::to_string(left.samples));
      MP_CHECK((p.sampleLibrary().cacheBytesRead() > 0) == fromCache, what + ": read from there");
      // The voices keep the place the load left them.
      p.prepareToPlay(48000.0, 256);
      MP_CHECK(p.voicePoolSize() == p.voicePool(),
               what + ": every voice asked for: " + std::to_string(p.voicePoolSize()) + " of " + std::to_string(p.voicePool()));
      int played = 0;
      for (int i = 0; i < 8 && played < 3; ++i) {
        if (p.sampleLibrary().describe(101 + i)->here()) continue;
        ++played;
        block(p, {juce::MidiMessage::noteOn(1, 36 + i, 0.8f)});
        float loudest = 0.0f;
        for (int b = 0; b < 2000 && loudest < 0.01f; ++b) {
          loudest = std::max(loudest, block(p));
          juce::Thread::sleep(1);
        }
        MP_CHECK(loudest > 0.01f, what + ": key " + std::to_string(36 + i) + " sounds once its pipe is read");
        block(p, {juce::MidiMessage::noteOff(1, 36 + i)});
        for (int b = 0; b < 600; ++b) block(p);
        MP_CHECK(block(p) < 0.0001f, what + ": and stops with its key");
      }
      MP_CHECK(played > 0, what + ": a pipe on the disk was played");
      // A bounce with a key on the disk ends.
      p.setNonRealtime(true);
      for (int i = 0; i < 8; ++i) block(p, {juce::MidiMessage::noteOn(1, 36 + i, 0.8f)});
      for (int b = 0; b < 200; ++b) block(p);
      p.setNonRealtime(false);
    }
    mp::MasterpieceProcessor::setCacheDirectoryForTests(suiteCache);
  }

  static float block(mp::MasterpieceProcessor& p, std::initializer_list<juce::MidiMessage> messages = {}) {
    juce::MidiBuffer midi;
    for (const auto& m : messages) midi.addEvent(m, 0);
    juce::AudioBuffer<float> buf(2, 256);
    buf.clear();
    p.processBlock(buf, midi);
    return buf.getMagnitude(0, 256);
  }
};
static KeyOnDiskTest g_keyOnDisk;

// A bounce of an organ larger than the memory, without a silent moment in
// it: every pipe starts in its place and goes into its own release, as with
// the whole organ in memory, and the memory stays within its limit.
class BouncePastMemoryTest final : public mp::test::Test {
public:
  BouncePastMemoryTest() : Test("functional.load.bounce-past-memory", Category::Functional) {}

  struct Take {
    std::vector<float> sound;
    int onDisk = 0;
    int64_t most = 0;  // bytes of samples in memory
    bool fromCache = false;
  };

  static Take bounce(const juce::File& odf, int extraMB) {
    Take t;
    mp::MasterpieceProcessor p;
    p.setCacheMode(mp::SampleLibrary::CacheMode::PerOrgan);
    p.prepareToPlay(48000.0, 256);
    p.memoryProbe = [] { return int64_t{1} << 40; };
    const int64_t voices = p.voicePoolBytes(p.voicePool(), mp::MasterpieceProcessor::kShortestRingSeconds);
    p.overrideMemoryLimitMB(static_cast<int>(voices / (1024 * 1024)) + extraMB);
    MP_CHECK(p.loadOrgan(odf, 0, false).ok, "the organ opens");
    p.setStopEngaged(901, true);
    p.finishLoadingSamples();
    while (p.cacheWriting()) juce::Thread::sleep(5);
    t.onDisk = p.samplesLeftOnDisk().samples;
    t.fromCache = p.sampleLibrary().cacheBytesRead() > 0;
    p.prepareToPlay(48000.0, 256);
    p.setNonRealtime(true);
    const auto block = [&](std::initializer_list<juce::MidiMessage> messages) {
      juce::MidiBuffer midi;
      for (const auto& m : messages) midi.addEvent(m, 0);
      juce::AudioBuffer<float> buf(2, 256);
      buf.clear();
      p.processBlock(buf, midi);
      t.sound.insert(t.sound.end(), buf.getReadPointer(0), buf.getReadPointer(0) + 256);
      int64_t here = 0;
      for (int i = 0; i < 8; ++i)
        for (const int id : {101 + i, 121 + i})
          if (const auto* s = p.sampleLibrary().describe(id); s->here()) here += s->residentBytes();
      t.most = std::max(t.most, here);
    };
    // Every key three times, each let go once the next one sounds.
    int before = 0;
    for (int step = 0; step < 24; ++step) {
      const int key = 36 + step * 5 % 8;
      block({juce::MidiMessage::noteOn(1, key, 0.8f)});
      for (int b = 0; b < 5; ++b) block({});
      if (before != 0) block({juce::MidiMessage::noteOff(1, before)});
      for (int b = 0; b < 20; ++b) block({});
      before = key;
    }
    block({juce::MidiMessage::noteOff(1, before)});
    for (int b = 0; b < 100; ++b) block({});
    p.setNonRealtime(false);
    return t;
  }

  void run() override {
    Room room;
    const juce::File odf = writeEight(room.dir, 480000, 12000);
    const auto suiteCache = mp::MasterpieceProcessor::defaultCacheDirectory();
    const auto cache = room.dir.getChildFile("cache");
    cache.createDirectory();
    mp::MasterpieceProcessor::setCacheDirectoryForTests(cache);
    const Take whole = bounce(odf, 1000);
    MP_CHECK(whole.onDisk == 0, "with room for it the whole organ is in memory");
    for (const bool fromCache : {false, true}) {
      const std::string what = fromCache ? "from the cache: " : "from the files: ";
      if (!fromCache) {
        cache.deleteRecursively();
        cache.createDirectory();
      }
      const Take part = bounce(odf, 6);
      MP_CHECK(part.fromCache == fromCache, what + "read from there");
      MP_CHECK(part.onDisk > 3, what + "most pipes are on the disk: " + std::to_string(part.onDisk) + " samples");
      MP_CHECK(part.most < 6 * 1024 * 1024, what + "the memory stays within its limit: " + std::to_string(part.most) + " bytes");
      // A release chosen at the note-off is added to the sum in another order
      // than one chosen while it renders: the last bit may differ.
      size_t at = 0;
      while (at < whole.sound.size() && at < part.sound.size() && std::fabs(whole.sound[at] - part.sound[at]) < 1.0e-6f) ++at;
      MP_CHECK(part.sound.size() == whole.sound.size() && at == whole.sound.size(),
               what + "it sounds as with the organ in memory, up to frame " + std::to_string(at) + " of " +
                   std::to_string(whole.sound.size()));
    }
    mp::MasterpieceProcessor::setCacheDirectoryForTests(suiteCache);
  }
};
static BouncePastMemoryTest g_bouncePastMemory;

// How soon a real organ opens from its cache, run by hand: MP_PROBE_ODF names
// the definition. A first load writes the cache, packed with Adaptive, and a
// few chords leave a record of the pipes played. Then the organ opens with
// everything in memory, and with each choice of Load first.
class OpenRealOrganProbe final : public mp::test::Test {
public:
  OpenRealOrganProbe() : Test("probe.load.play-while-loading", Category::Functional) {}

  void run() override {
    const char* odf = std::getenv("MP_PROBE_ODF");
    if (odf == nullptr) return;
    Room room;
    const auto seconds = [](double from) { return (juce::Time::getMillisecondCounterHiRes() - from) / 1000.0; };
    const auto open = [&](mp::MasterpieceProcessor& p) {
      p.licenceAsker = [](const std::string&, const std::string&) { return true; };
      p.setCacheDirectory(room.dir.getChildFile("cache"));
      p.setCacheMode(mp::SampleLibrary::CacheMode::PerOrgan);
      p.setCodeSamples(true);
      p.setCodeLevel(mp::SplitRiceLevel::Adaptive);
      p.prepareToPlay(48000.0, 256);
      const auto loaded = p.loadOrgan(juce::File(juce::String::fromUTF8(odf)), 0, false);
      MP_CHECK(loaded.ok && !loaded.incomplete, "the whole organ loads");
    };
    {
      mp::MasterpieceProcessor p;
      p.setPlayWhileLoading(true);
      const double from = juce::Time::getMillisecondCounterHiRes();
      open(p);
      std::printf("    open: first load, from the files %.1f s\n", seconds(from));
      while (p.cacheWriting()) juce::Thread::sleep(50);
      std::printf("    open: cache written after %.1f s, %.0f MB\n", seconds(from),
                  static_cast<double>(p.sampleLibrary().residentBytes()) / 1048576.0);
      for (const auto& [id, stop] : p.organModel().stops) p.setStopEngaged(id, true);
      juce::AudioBuffer<float> buf(2, 256);
      for (int chord = 0; chord < 8; ++chord)
        for (const bool on : {true, false}) {
          juce::MidiBuffer m;
          for (const int key : {48, 55, 60, 64, 67})
            m.addEvent(on ? juce::MidiMessage::noteOn(1, key + chord, 0.8f) : juce::MidiMessage::noteOff(1, key + chord), 0);
          for (int i = 0; i < 40; ++i) {
            buf.clear();
            p.processBlock(buf, m);
            m.clear();
          }
        }
      p.savePlayedPipes(true);
    }
    const auto timed = [&](const char* name, bool early, mp::LoadFirst first) {
      mp::MasterpieceProcessor p;
      p.setPlayWhileLoading(early);
      p.setLoadFirst(first);
      const double from = juce::Time::getMillisecondCounterHiRes();
      open(p);
      const double opened = seconds(from);
      const auto left = p.samplesFilling();
      while (p.samplesFilling().samples > 0) juce::Thread::sleep(5);
      std::printf("    open: %-14s opens in %.2f s with %d samples to come, all in after %.2f s, %d pipes on record\n", name,
                  opened, static_cast<int>(left.samples), seconds(from), p.playedPipesKnown());
      MP_CHECK(!p.samplesFillFailed(), "every sample came in");
    };
    // The first reads the cache from the disk into the system's own memory.
    for (int round = 0; round < 2; ++round) {
      timed("everything", false, mp::LoadFirst::LastSession);
      timed("last session", true, mp::LoadFirst::LastSession);
      timed("most played", true, mp::LoadFirst::MostPlayed);
      timed("main manual", true, mp::LoadFirst::MainManual);
      timed("whole ranks", true, mp::LoadFirst::WholeRanks);
    }
  }
};
static OpenRealOrganProbe g_openRealOrgan;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
