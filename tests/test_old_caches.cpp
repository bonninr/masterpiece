// What an update does with the sample caches already on the disk. The fixtures
// are caches 0.11.0 itself wrote (tests/fixtures/caches) from the small organ
// made here: the program takes them as they are, sample for sample, adds its
// index to the file, and plays the next load from the first pipes. A cache of a
// version it does not know is written again from the sample files.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/SampleLibrary.h"
#include "../src/mp_sampler/SplitRice.h"

#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#ifndef MP_TEST_FIXTURES_DIR
#define MP_TEST_FIXTURES_DIR "fixtures"
#endif

namespace {

using mp::test::Category;
using L = mp::SampleLibrary;

// --- The organ: shared with the program that wrote the fixtures ---

constexpr int kSamples = 6;

void put(juce::MemoryOutputStream& o, const char* four) { o.write(four, 4); }

// Whole numbers alone, so that every computer makes the same file.
void writeSample(const juce::File& f, int n) {
  const int frames = 500 + 130 * n, channels = n % 3 == 0 ? 1 : 2, bytes = n % 2 == 0 ? 2 : 3;
  const bool marked = n % 2 == 1;
  juce::MemoryOutputStream data;
  uint32_t noise = 12345u + static_cast<uint32_t>(n);
  for (int i = 0; i < frames; ++i)
    for (int c = 0; c < channels; ++c) {
      noise = noise * 1664525u + 1013904223u;
      const int period = 40 + 7 * n, at = (i + 9 * c) % period;
      const int wave = (at < period / 2 ? at : period - at) * 90000 / period - 22500;
      const int v = wave * 60 + static_cast<int>(noise >> 24) * 16;
      if (bytes == 3) {
        data.writeByte(static_cast<char>(v & 255));
        data.writeByte(static_cast<char>((v >> 8) & 255));
        data.writeByte(static_cast<char>((v >> 16) & 255));
      } else {
        data.writeShort(static_cast<short>(v / 256));
      }
    }
  juce::MemoryOutputStream o;
  const auto size = static_cast<int>(data.getDataSize());
  const int extra = marked ? 8 + 36 + 24 + 8 + 4 + 24 : 0;
  put(o, "RIFF"); o.writeInt(36 + size + size % 2 + extra); put(o, "WAVE");
  put(o, "fmt "); o.writeInt(16); o.writeShort(1); o.writeShort(static_cast<short>(channels)); o.writeInt(48000);
  o.writeInt(48000 * channels * bytes); o.writeShort(static_cast<short>(channels * bytes)); o.writeShort(static_cast<short>(8 * bytes));
  put(o, "data"); o.writeInt(size); o.write(data.getData(), data.getDataSize());
  if (size % 2 != 0) o.writeByte(0);
  if (marked) {
    put(o, "smpl"); o.writeInt(36 + 24);
    for (const int v : {0, 0, 20833, 60, 0, 0, 0, 1, 0}) o.writeInt(v);
    for (const int v : {0, 0, frames / 4, frames / 2, 0, 0}) o.writeInt(v);
    put(o, "cue "); o.writeInt(4 + 24); o.writeInt(1);
    o.writeInt(1); o.writeInt(frames * 3 / 4); put(o, "data"); o.writeInt(0); o.writeInt(0); o.writeInt(frames * 3 / 4);
  }
  f.replaceWithData(o.getData(), o.getDataSize());
}

mp::OrganModel makeOrgan(const juce::File& root) {
  mp::OrganModel model;
  for (int i = 1; i <= kSamples; ++i) {
    mp::SampleRef ref;
    ref.sampleId = i;
    // The last id shares the first one's file.
    ref.fileName = "s" + std::to_string(i == kSamples ? 1 : i) + ".wav";
    if (i < kSamples) writeSample(root.getChildFile(ref.fileName), i);
    model.samples[i] = ref;
  }
  return model;
}

struct Kind {
  const char* name;
  mp::SampleStorage storage;
  bool coded;
  mp::SplitRiceLevel level;
};
// The names Settings gave them in 0.11.0.
const Kind kKinds[] = {{"24-bit", mp::SampleStorage::Int24, false, mp::SplitRiceLevel::Light},
                       {"16-bit", mp::SampleStorage::Int16, false, mp::SplitRiceLevel::Light},
                       {"light", mp::SampleStorage::Int24, true, mp::SplitRiceLevel::UltraLight},
                       {"medium", mp::SampleStorage::Int24, true, mp::SplitRiceLevel::Light},
                       {"maximum", mp::SampleStorage::Int24, true, mp::SplitRiceLevel::Medium}};

void configure(L& l, const Kind& k, const juce::File& cacheDir, bool cache) {
  l.setStorage(k.storage);
  l.setCodeSamples(k.coded);
  l.setCodeLevel(k.level);
  l.setLoadThreads(2);
  l.setCacheDir(cacheDir.getFullPathName().toStdString());
  l.setCacheMode(cache ? L::CacheMode::PerOrgan : L::CacheMode::Off);
  l.setCacheIdentity("Old-1", "definition 01|100");
}

// --- End of the shared part ---

struct Log final : juce::Logger {
  juce::CriticalSection lock;
  juce::StringArray lines;
  Log() { juce::Logger::setCurrentLogger(this); }
  ~Log() override { juce::Logger::setCurrentLogger(nullptr); }
  void logMessage(const juce::String& s) override {
    const juce::ScopedLock l(lock);
    lines.add(s);
  }
  bool has(const char* s) {
    const juce::ScopedLock l(lock);
    return lines.joinIntoString("\n").contains(s);
  }
  std::string all() {
    const juce::ScopedLock l(lock);
    return lines.joinIntoString(" | ").toStdString();
  }
};

struct Room {
  juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("mp_old_caches", {}, true);
  juce::File cacheDir = dir.getChildFile("cache");
  juce::File cache = cacheDir.getChildFile("samples-Old-1.mpcache");
  mp::OrganModel model;
  Room() {
    dir.createDirectory();
    cacheDir.createDirectory();
    model = makeOrgan(dir);
  }
  ~Room() {
    cache.setReadOnly(false);
    dir.deleteRecursively();
  }
  int load(L& l) const { return l.loadAll(model, dir.getFullPathName().toStdString(), 0, mp::LoopSelection::Longest).loaded; }
};

juce::MemoryBlock bytesOf(const juce::File& f) {
  juce::MemoryBlock b;
  f.loadFileAsData(b);
  return b;
}
uint32_t wordAt(const juce::MemoryBlock& b, size_t at) {
  uint32_t v = 0;
  if (at + 4 <= b.getSize()) std::memcpy(&v, static_cast<const char*>(b.getData()) + at, 4);
  return v;
}
// The magic, the version, and the description with its length before it.
std::string descriptionOf(const juce::MemoryBlock& b) {
  const size_t n = wordAt(b, 8);
  return b.getSize() < 12 + n ? std::string() : std::string(static_cast<const char*>(b.getData()) + 12, n);
}
juce::MemoryBlock withDescription(const juce::MemoryBlock& b, const std::string& s) {
  juce::MemoryOutputStream o;
  const auto n = static_cast<uint32_t>(s.size());
  o.write(b.getData(), 8);
  o.write(&n, 4);
  o.write(s.data(), s.size());
  const size_t rest = 12 + wordAt(b, 8);
  o.write(static_cast<const char*>(b.getData()) + rest, b.getSize() - rest);
  return o.getMemoryBlock();
}
// The stamp of the sample files, which holds their dates, taken out.
std::string withoutStamp(std::string s, std::string* stamp = nullptr) {
  const auto at = s.find("|n");
  if (at == std::string::npos) return s;
  const auto end = s.find('|', at + 1);
  if (stamp != nullptr) *stamp = s.substr(at, end - at);
  return s.erase(at, end == std::string::npos ? end : end - at);
}

std::string difference(const mp::SampleBuffer* a, const mp::SampleBuffer* b) {
  if (a == nullptr || b == nullptr) return "missing";
  if (a->numFrames != b->numFrames || a->numChannels != b->numChannels || a->sampleRate != b->sampleRate) return "shape";
  if (a->loopStart != b->loopStart || a->loopEnd != b->loopEnd || a->allLoops.size() != b->allLoops.size()) return "loops";
  if (a->releaseCue != b->releaseCue || a->fileMidiNote != b->fileMidiNote || a->pcmScale != b->pcmScale) return "markers";
  if (a->pcm16 != b->pcm16 || a->pcm24 != b->pcm24) return "frames";
  if ((a->coded == nullptr) != (b->coded == nullptr)) return "compression";
  if (a->coded != nullptr && a->coded->data != b->coded->data) return "compressed frames";
  return {};
}

class OldCachesTest final : public mp::test::Test {
public:
  OldCachesTest() : Test("functional.load.caches-of-0.11.0", Category::Functional) {}

  void run() override {
    const juce::File fixtures = juce::File(MP_TEST_FIXTURES_DIR).getChildFile("caches");
    for (const Kind& k : kKinds) {
      const std::string about = std::string("0.11.0, ") + k.name + ": ";
      const auto fixture = fixtures.getChildFile("0.11.0-" + juce::String(k.name) + ".mpcache");
      MP_CHECK(fixture.existsAsFile(), about + "the fixture is there");
      const auto old = bytesOf(fixture);
      Room room;
      // The samples as they are in the files.
      L whole;
      configure(whole, k, room.cacheDir, false);
      MP_CHECK(room.load(whole) == kSamples, about + "the organ loads");
      const auto same = [&](const L& l, const char* what) {
        for (int i = 1; i <= kSamples; ++i) {
          const auto d = difference(whole.provider()(i), l.provider()(i));
          MP_CHECK(d.empty(), about + what + ": sample " + std::to_string(i) + " differs in its " + d);
        }
      };
      // What this version would write says the same of the load.
      std::string stamp;
      {
        L l;
        configure(l, k, room.cacheDir, true);
        room.load(l);
        l.finishCacheWrite(false);
        const auto now = bytesOf(room.cache);
        const std::string mine = withoutStamp(descriptionOf(now), &stamp), theirs = withoutStamp(descriptionOf(old));
        MP_CHECK(mine == theirs, about + "one description of the load in both: " + theirs + " and " + mine);
        MP_CHECK(wordAt(old, 4) == 8 && wordAt(now, 4) == 8, about + "one version of the file in both");
      }
      // The cache as the player has it, with the dates of the files here.
      std::string said = descriptionOf(old), theirStamp;
      withoutStamp(said, &theirStamp);
      MP_CHECK(!theirStamp.empty(), about + "the fixture holds a stamp of the files");
      said.replace(said.find(theirStamp), theirStamp.size(), stamp);
      const auto mine = withDescription(old, said);

      for (const bool early : {false, true}) {
        room.cache.replaceWithData(mine.getData(), mine.getSize());
        for (const int time : {1, 2}) {
          const std::string what = std::string(early ? "played while it loads" : "loaded whole") + ", time " + std::to_string(time);
          Log log;
          L l;
          configure(l, k, room.cacheDir, true);
          L::LoadOrder order;
          order.playWhileLoading = early;
          order.tiers = {{2, 3}};
          l.setLoadOrder(order);
          if (early) l.holdFill(true);
          MP_CHECK(room.load(l) == kSamples && !log.has("not read") && l.cacheBytesRead() > 0, about + what + ": the cache is taken: " + log.all());
          // Without an index the first load reads all of it; the second plays.
          if (early) MP_CHECK((l.filling().samples > 0) == (time == 2), about + what + ": " + std::to_string(l.filling().samples) + " samples to come");
          l.holdFill(false);
          l.finishFill(false);
          l.finishCacheWrite(false);
          MP_CHECK(!log.has("cache: saved"), about + what + ": no second cache is written: " + log.all());
          same(l, what.c_str());
          const auto after = bytesOf(room.cache);
          MP_CHECK(after.getSize() > mine.getSize() && std::memcmp(after.getData(), mine.getData(), mine.getSize()) == 0,
                   about + what + ": the index follows what 0.11.0 wrote, which stays as it was");
        }
      }

      // On a disk that takes no writing it is read all the same.
      room.cache.replaceWithData(mine.getData(), mine.getSize());
      room.cache.setReadOnly(true);
      {
        Log log;
        L l;
        configure(l, k, room.cacheDir, true);
        MP_CHECK(room.load(l) == kSamples && !log.has("not read"), about + "read-only, the cache is taken: " + log.all());
        same(l, "read-only");
      }
      room.cache.setReadOnly(false);

      // Cut short, as by a computer switched off: the files are read, and the
      // cache is written again.
      room.cache.replaceWithData(mine.getData(), mine.getSize() * 2 / 3);
      {
        Log log;
        L l;
        configure(l, k, room.cacheDir, true);
        MP_CHECK(room.load(l) == kSamples && log.has("not read"), about + "cut short, the files are read: " + log.all());
        l.finishCacheWrite(false);
        same(l, "cut short");
        MP_CHECK(log.has("cache: saved"), about + "cut short, the cache is written again: " + log.all());
      }
    }
  }
};
OldCachesTest g_oldCaches;

class UnknownCacheVersionTest final : public mp::test::Test {
public:
  UnknownCacheVersionTest() : Test("functional.load.caches-of-other-versions", Category::Functional) {}

  void run() override {
    const Kind& k = kKinds[0];
    for (const uint32_t version : {1u, 5u, 6u, 7u, 9u, 12u, 4000000000u}) {
      const std::string about = "version " + std::to_string(version) + ": ";
      Room room;
      const auto load = [&](Log& log) {
        L l;
        configure(l, k, room.cacheDir, true);
        const int n = room.load(l);
        l.finishCacheWrite(false);
        (void)log;
        return n;
      };
      {
        Log log;
        MP_CHECK(load(log) == kSamples && log.has("cache: saved"), about + "a cache to start from");
      }
      auto b = bytesOf(room.cache);
      std::memcpy(static_cast<char*>(b.getData()) + 4, &version, 4);
      room.cache.replaceWithData(b.getData(), b.getSize());
      {
        Log log;
        MP_CHECK(load(log) == kSamples, about + "the organ loads from its files");
        MP_CHECK(log.has("another version of Masterpiece") && log.has("cache: saved"), about + "the log says why, and the cache is written again: " + log.all());
      }
      {
        Log log;
        MP_CHECK(load(log) == kSamples && !log.has("not read"), about + "the next load takes it: " + log.all());
      }
    }
  }
};
UnknownCacheVersionTest g_unknownCacheVersion;

// The move of an organ from 0.11 or earlier to Adaptive compression: at the
// first load, once, to the same samples; and never against a player's choice.
class EarlierCacheMovesTest final : public mp::test::Test {
public:
  EarlierCacheMovesTest() : Test("functional.load.earlier-cache-moves", Category::Functional) {}

  static constexpr int kPipes = 5;

  static juce::File writeOrgan(const juce::File& root) {
    const auto pkg = root.getChildFile("OrganInstallationPackages/000001"), defs = root.getChildFile("OrganDefinitions");
    pkg.createDirectory();
    defs.createDirectory();
    juce::String samples, pipes, layers, attacks;
    for (int i = 1; i <= kPipes; ++i) {
      const juce::String id(i);
      writeSample(pkg.getChildFile("s" + id + ".wav"), i);
      samples << "<Sample><SampleID>" << id << "</SampleID><InstallationPackageID>1</InstallationPackageID><SampleFilename>s" << id
              << ".wav</SampleFilename></Sample>";
      pipes << "<Pipe_SoundEngine01><PipeID>" << id << "</PipeID><RankID>1</RankID><NormalMIDINoteNumber>" << 59 + i
            << "</NormalMIDINoteNumber></Pipe_SoundEngine01>";
      layers << "<Pipe_SoundEngine01_Layer><LayerID>" << id << "</LayerID><PipeID>" << id << "</PipeID></Pipe_SoundEngine01_Layer>";
      attacks << "<Pipe_SoundEngine01_AttackSample><UniqueID>" << id << "</UniqueID><LayerID>" << id << "</LayerID><SampleID>" << id
              << "</SampleID></Pipe_SoundEngine01_AttackSample>";
    }
    const auto list = [](const char* type, const juce::String& body) {
      return "<ObjectList ObjectType=\"" + juce::String(type) + "\">" + body + "</ObjectList>";
    };
    const auto odf = defs.getChildFile("earlier.Organ_Hauptwerk_xml");
    odf.replaceWithText("<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">" +
                        list("_General", "<_General><Identification_Name>Earlier</Identification_Name>"
                                         "<Identification_UniqueOrganID>9201</Identification_UniqueOrganID></_General>") +
                        list("RequiredInstallationPackage", "<RequiredInstallationPackage><InstallationPackageID>1</InstallationPackageID>"
                                                            "<Name>P</Name></RequiredInstallationPackage>") +
                        list("Sample", samples) + list("Rank", "<Rank><RankID>1</RankID><Name>R</Name></Rank>") +
                        list("Pipe_SoundEngine01", pipes) + list("Pipe_SoundEngine01_Layer", layers) +
                        list("Pipe_SoundEngine01_AttackSample", attacks) + "</Hauptwerk>");
    return odf;
  }

  // What an earlier version wrote: the same file with no index at its end.
  static bool takeIndexOff(const juce::File& f) {
    const auto b = bytesOf(f);
    if (b.getSize() < 20 || std::memcmp(static_cast<const char*>(b.getData()) + b.getSize() - 4, "MPIX", 4) != 0) return false;
    uint64_t index = 0;
    std::memcpy(&index, static_cast<const char*>(b.getData()) + b.getSize() - 12, 8);
    return index + 20 < b.getSize() && f.replaceWithData(b.getData(), b.getSize() - 20 - static_cast<size_t>(index));
  }

  // Every frame of a sample as whole numbers, however it is held.
  static std::vector<int32_t> framesOf(const mp::SampleBuffer& b) {
    std::vector<int32_t> out;
    if (b.coded != nullptr) {
      out.resize(static_cast<size_t>(b.numFrames) * static_cast<size_t>(b.numChannels));
      if (!mp::decodeSplitRiceFrames(*b.coded, 0, static_cast<uint64_t>(b.numFrames), out.data())) out.clear();
      return out;
    }
    for (const auto v : b.pcm16) out.push_back(v);
    for (const auto& v : b.pcm24) out.push_back((v.b[0] | v.b[1] << 8 | v.b[2] << 16) << 8 >> 8);
    return out;
  }

  struct Loaded {
    bool ok = false, coded = false, migrates = false;
    mp::SplitRiceLevel level = mp::SplitRiceLevel::Light;
    std::vector<std::vector<int32_t>> samples;
    std::string log;
  };
  // One start of the program: its settings read, the organ opened, all of it in.
  template <typename Before, typename After>
  static Loaded start(const juce::File& odf, Before before, After after) {
    Log log;
    Loaded r;
    mp::MasterpieceProcessor p;
    p.loadGlobalDefaults();
    before(p);
    p.prepareToPlay(48000.0, 256);
    r.ok = p.loadOrgan(odf, 0, false).ok;
    p.finishLoadingSamples();
    for (int i = 0; i < 400 && p.cacheWriting(); ++i) juce::Thread::sleep(10);
    r.coded = p.codeSamples();
    r.level = p.codeLevel();
    r.migrates = p.migratesCache();
    for (int i = 1; i <= kPipes; ++i) {
      const auto* b = p.sampleLibrary().provider()(i);
      r.samples.push_back(b != nullptr ? framesOf(*b) : std::vector<int32_t>());
    }
    after(p);
    // The window saves only what is marked as changed: the move marks itself.
    if (r.migrates) p.saveSettingsIfDirty();
    else p.saveSettings();
    r.log = log.all();
    return r;
  }

  void run() override {
    const auto nothing = [](mp::MasterpieceProcessor&) {};
    const auto previous = mp::dataFolder();
    const auto suiteCache = mp::MasterpieceProcessor::defaultCacheDirectory();
    Room room;
    const auto data = room.dir.getChildFile("data");
    // Each case has settings and a cache of its own, as 0.11 left them.
    const auto fresh = [&](const juce::File& odf, auto choose) {
      data.deleteRecursively();
      data.createDirectory();
      room.cacheDir.deleteRecursively();
      room.cacheDir.createDirectory();
      mp::setDataFolder(data);
      mp::MasterpieceProcessor::setCacheDirectoryForTests(room.cacheDir);
      const auto r = start(odf, choose, nothing);
      const auto caches = room.cacheDir.findChildFiles(juce::File::findFiles, false, "*.mpcache");
      MP_CHECK(r.ok && caches.size() == 1, "the organ loads and its cache is written: " + r.log);
      return caches.isEmpty() ? juce::File() : caches[0];
    };
    const auto odf = writeOrgan(room.dir.getChildFile("organ"));

    {
      const auto cache = fresh(odf, nothing);
      const auto plain = start(odf, nothing, nothing);
      MP_CHECK(plain.ok && !plain.coded && !plain.migrates, "a cache of this version stays as it is: " + plain.log);
      MP_CHECK(takeIndexOff(cache), "the cache as an earlier version writes it");
      const auto before = cache.getSize();

      const auto moved = start(odf, nothing, nothing);
      MP_CHECK(moved.ok && moved.coded && moved.level == mp::SplitRiceLevel::Adaptive && moved.migrates,
               "the first load moves it to Adaptive compression: " + moved.log);
      for (int i = 0; i < kPipes; ++i) {
        const auto n = static_cast<size_t>(i);
        MP_CHECK(!plain.samples[n].empty() && plain.samples[n] == moved.samples[n], "sample " + std::to_string(i + 1) + " is the same to the bit");
      }
      MP_CHECK(cache.getSize() < before, "the new cache is smaller: " + std::to_string(cache.getSize()) + " of " + std::to_string(before));

      const auto next = start(odf, nothing, [](mp::MasterpieceProcessor& p) { p.setCodeSamples(false); });
      MP_CHECK(next.coded && !next.migrates && next.log.find("not read") == std::string::npos, "the next load takes the new cache: " + next.log);
      const auto off = start(odf, nothing, nothing);
      MP_CHECK(!off.coded && !off.migrates, "turned off by the player, it stays off: " + off.log);
      const auto offAgain = start(odf, nothing, nothing);
      MP_CHECK(!offAgain.coded && !offAgain.migrates, "and at the load after: " + offAgain.log);
    }
    // The choices it leaves alone.
    const auto stays = [&](const char* what, auto choose, auto now) {
      const auto cache = fresh(odf, choose);
      MP_CHECK(takeIndexOff(cache), std::string(what) + ": the cache as an earlier version writes it");
      const auto r = start(odf, now, nothing);
      MP_CHECK(r.ok && !r.migrates, std::string(what) + ": it is not moved: " + r.log);
      return r;
    };
    const auto medium = [](mp::MasterpieceProcessor& p) {
      p.setCodeSamples(true);
      p.setCodeLevel(mp::SplitRiceLevel::Light);
    };
    const auto kept = stays("Medium compression", medium, medium);
    MP_CHECK(kept.coded && kept.level == mp::SplitRiceLevel::Light, "Medium compression stays Medium");
    const auto twenty = [](mp::MasterpieceProcessor& p) { p.setSampleStorage(mp::SampleStorage::Int20); };
    MP_CHECK(!stays("20-bit samples", twenty, twenty).coded, "20-bit samples stay as they are");
    const auto line = [](mp::MasterpieceProcessor& p) { p.overrideSetting("compress"); };
    MP_CHECK(!stays("a choice on the command line", nothing, line).coded, "a choice on the command line holds");

    mp::MasterpieceProcessor::setCacheDirectoryForTests(suiteCache);
    mp::setDataFolder(previous);
  }
};
EarlierCacheMovesTest g_earlierCacheMoves;

// The compression changed: the samples come from the cache the organ has, to
// the bit what their files give, and the cache is written in the new one. A
// lossy cache is no source for the others.
class CacheConvertedTest final : public mp::test::Test {
public:
  CacheConvertedTest() : Test("functional.load.cache-converted", Category::Functional) {}

  void run() override {
    using Moves = EarlierCacheMovesTest;
    const auto nothing = [](mp::MasterpieceProcessor&) {};
    const auto previous = mp::dataFolder();
    const auto suiteCache = mp::MasterpieceProcessor::defaultCacheDirectory();
    Room room;
    const auto data = room.dir.getChildFile("data");
    const auto odf = Moves::writeOrgan(room.dir.getChildFile("organ"));
    const auto as = [](bool on, mp::SplitRiceLevel level, mp::LossyLevel lossy = mp::LossyLevel::None) {
      return [=](mp::MasterpieceProcessor& p) {
        p.setCodeSamples(on);
        p.setCodeLevel(level);
        p.setCodeLossy(lossy);
      };
    };
    const auto clear = [&] {
      data.deleteRecursively();
      data.createDirectory();
      room.cacheDir.deleteRecursively();
      room.cacheDir.createDirectory();
      mp::setDataFolder(data);
      mp::MasterpieceProcessor::setCacheDirectoryForTests(room.cacheDir);
    };
    const auto size = [&] {
      const auto found = room.cacheDir.findChildFiles(juce::File::findFiles, false, "*.mpcache");
      return found.size() == 1 ? found[0].getSize() : juce::int64{0};
    };
    const std::string said = "compressed anew from the cache";
    using L = mp::SplitRiceLevel;
    for (const L to : {L::Adaptive, L::Light}) {
      clear();
      const auto files = Moves::start(odf, as(true, to), nothing);
      const auto expected = size();
      MP_CHECK(files.ok && files.coded && expected > 0 && files.log.find(said) == std::string::npos, "read from the files: " + files.log);
      struct From { const char* name; bool on; L level; };
      for (const From from : {From{"uncompressed", false, L::Light}, From{"Light of 0.11", true, L::UltraLight},
                              From{"Full", true, L::Medium}, From{"Maximum", true, L::Max}}) {
        clear();
        const std::string what = std::string(from.name) + " to " + mp::splitRiceLevelName(to);
        MP_CHECK(Moves::start(odf, as(from.on, from.level), nothing).ok && size() > 0, what + ": the cache it starts from");
        // The settings kept for the organ go, the cache stays.
        data.deleteRecursively();
        data.createDirectory();
        const auto moved = Moves::start(odf, as(true, to), nothing);
        MP_CHECK(moved.ok && moved.log.find(said) != std::string::npos, what + ": read from the cache: " + moved.log);
        MP_CHECK(moved.samples == files.samples, what + ": every sample the same to the bit");
        MP_CHECK(size() == expected, what + ": the cache as the files give it: " + std::to_string(size()) + " of " + std::to_string(expected));
        const auto next = Moves::start(odf, as(true, to), nothing);
        MP_CHECK(next.ok && next.log.find(said) == std::string::npos && next.log.find("not read") == std::string::npos && next.samples == files.samples,
                 what + ": the next load takes the new cache: " + next.log);
      }
      clear();
      MP_CHECK(Moves::start(odf, as(true, L::Medium, mp::LossyLevel::Light), nothing).ok, "a lossy cache");
      data.deleteRecursively();
      data.createDirectory();
      const auto after = Moves::start(odf, as(true, to), nothing);
      MP_CHECK(after.log.find(said) == std::string::npos && after.samples == files.samples, "a lossy cache is passed over: " + after.log);
    }
    mp::MasterpieceProcessor::setCacheDirectoryForTests(suiteCache);
    mp::setDataFolder(previous);
  }
};
CacheConvertedTest g_cacheConverted;

// An organ whose sample files are not there, its drive unplugged or the files
// deleted, plays from its cache: as a portable copy, and where its definition
// alone is left. An earlier cache waits for the files before it moves.
class FilesAwayTest final : public mp::test::Test {
public:
  FilesAwayTest() : Test("functional.load.files-away", Category::Functional) {}
  using Organ = EarlierCacheMovesTest;

  void run() override {
    const auto nothing = [](mp::MasterpieceProcessor&) {};
    const auto previous = mp::dataFolder();
    const auto suiteCache = mp::MasterpieceProcessor::defaultCacheDirectory();
    Room room;
    const auto data = room.dir.getChildFile("data"), organ = room.dir.getChildFile("organ"), away = room.dir.getChildFile("away");
    // The organ loaded and its cache written, then the choice made, and the load after it.
    const auto ready = [&](const juce::File& odf, bool portable) {
      data.deleteRecursively();
      data.createDirectory();
      room.cacheDir.deleteRecursively();
      room.cacheDir.createDirectory();
      mp::setDataFolder(data);
      mp::MasterpieceProcessor::setCacheDirectoryForTests(room.cacheDir);
      Organ::start(odf, nothing, [portable](mp::MasterpieceProcessor& p) { p.setKeepPortableCopy(portable); });
      return Organ::start(odf, nothing, nothing);
    };
    const auto cacheFile = [&] {
      const auto caches = room.cacheDir.findChildFiles(juce::File::findFiles, false, "*.mpcache");
      return caches.isEmpty() ? juce::File() : caches[0];
    };
    const auto odf = Organ::writeOrgan(organ);
    const auto wavs = organ.getChildFile("OrganInstallationPackages/000001");

    for (const bool earlier : {false, true}) {
      const std::string which = earlier ? "a cache of an earlier version: " : "a cache of this version: ";
      {
        const auto whole = ready(odf, true);
        MP_CHECK(whole.ok && !whole.samples[0].empty(), which + "the organ loads");
        if (earlier) MP_CHECK(Organ::takeIndexOff(cacheFile()), which + "written");
        const auto copy = mp::MasterpieceProcessor::portableCopyFor(odf);
        MP_CHECK(copy.existsAsFile() && organ.moveFileTo(away), which + "the drive is unplugged, the portable copy stays");
        const auto r = Organ::start(copy, nothing, nothing);
        MP_CHECK(r.ok && r.samples == whole.samples, which + "the portable copy plays, the same to the bit: " + r.log);
        MP_CHECK(away.moveFileTo(organ), which + "the drive is back");
        const auto back = Organ::start(odf, nothing, nothing);
        MP_CHECK(back.ok && back.samples == whole.samples && back.log.find("not read") == std::string::npos,
                 which + "with its drive back the organ takes the same cache: " + back.log);
      }
      {
        const auto whole = ready(odf, false);
        if (earlier) MP_CHECK(Organ::takeIndexOff(cacheFile()), which + "written");
        MP_CHECK(wavs.moveFileTo(away), which + "the sample files are gone");
        const auto r = Organ::start(odf, nothing, nothing);
        MP_CHECK(r.ok && !r.coded && !r.migrates && r.samples == whole.samples,
                 which + "the organ plays from its cache, as it is: " + r.log);
        MP_CHECK(away.moveFileTo(wavs), which + "the files are back");
      }
    }
    {
      // An earlier version's cache, never opened by this one without its files: it moves once they are there.
      const auto whole = ready(odf, false);
      MP_CHECK(Organ::takeIndexOff(cacheFile()), "a cache of an earlier version");
      const auto r = Organ::start(odf, nothing, nothing);
      MP_CHECK(r.migrates && r.coded && r.samples == whole.samples, "with its files there it moves to Adaptive compression: " + r.log);
    }
    {
      // A file changed is another matter: the cache is passed over, as before.
      ready(odf, false);
      const auto one = wavs.getChildFile("s1.wav");
      MP_CHECK(one.deleteFile(), "one file goes");
      writeSample(one, 4);
      const auto r = Organ::start(odf, nothing, nothing);
      MP_CHECK(r.log.find("was written for other sample files") != std::string::npos, "a changed file is read again: " + r.log);
    }

    mp::MasterpieceProcessor::setCacheDirectoryForTests(suiteCache);
    mp::setDataFolder(previous);
  }
};
FilesAwayTest g_filesAway;

// A rate no sound has, from a damaged settings file: the files keep their own.
class LoadRateLimitsTest final : public mp::test::Test {
public:
  LoadRateLimitsTest() : Test("functional.load.rate-limits", Category::Functional) {}

  void run() override {
    L l;
    for (const double hz : {44100.0, 48000.0, 96000.0}) {
      l.setLoadSampleRate(hz);
      MP_CHECK(l.loadSampleRate() == hz, "a rate that is used: " + std::to_string(hz));
    }
    for (const double hz : {1e9, 1.0, -48000.0, 1e300}) {
      l.setLoadSampleRate(hz);
      MP_CHECK(l.loadSampleRate() == 0.0, "a rate that is not: " + std::to_string(hz));
    }
  }
};
LoadRateLimitsTest g_loadRateLimits;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
