// The sample cache of an organ opened from another folder (#1106). A cache
// written for a set on one drive serves the same set opened from another, and
// a cache passed over says why in the log: none there, another definition or
// another version of it, or other settings. A cache not written says why too.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/SampleLibrary.h"
#include "../src/mp_core/Temperament.h"
#include "../src/mp_core/Utf8Path.h"

#include <cmath>
#include <cstring>
#include <functional>

using mp::test::Category;

namespace {

struct CapturedLog final : juce::Logger {
  CapturedLog() : previous(juce::Logger::getCurrentLogger()) { juce::Logger::setCurrentLogger(this); }
  ~CapturedLog() override { juce::Logger::setCurrentLogger(previous); }
  // The load's own threads write to the log too.
  void logMessage(const juce::String& message) override {
    const juce::ScopedLock lock(writing);
    lines.add(message);
  }
  bool has(const juce::String& text) const {
    for (const auto& line : lines)
      if (line.contains(text)) return true;
    return false;
  }
  std::string all() const { return lines.joinIntoString(" | ").toStdString(); }
  juce::Logger* previous;
  juce::CriticalSection writing;
  juce::StringArray lines;
};

void writeWav(const juce::File& f) {
  juce::WavAudioFormat wav;
  std::unique_ptr<juce::FileOutputStream> os(f.createOutputStream());
  std::unique_ptr<juce::AudioFormatWriter> w(
      wav.createWriterFor(os.release(), 48000.0, 1, 16, juce::StringPairArray(), 0));
  juce::AudioBuffer<float> tone(1, 4800);
  for (int i = 0; i < 4800; ++i)
    tone.setSample(0, i, 0.3f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 440.0 * i / 48000.0)));
  w->writeFromAudioSampleBuffer(tone, 0, 4800);
}

}  // namespace

class CacheReasonsTest final : public mp::test::Test {
public:
  CacheReasonsTest() : Test("functional.load.cache-reasons", Category::Functional) {}

  void run() override {
    using L = mp::SampleLibrary;
    // The words, from the fingerprints alone.
    const std::string base = "v1|definition 00aa|100|w2|m0|r0";
    MP_CHECK(L::cacheDifference(base, "v1|definition 00bb|100|w2|m0|r0") ==
                 "was written for another definition, or another version of this one "
                 "(definition 00aa; this load: definition 00bb)",
             "another definition is named: " + L::cacheDifference(base, "v1|definition 00bb|100|w2|m0|r0"));
    MP_CHECK(L::cacheDifference(base, "v1|definition 00aa|101|w2|m0|r0").find("another version of this one") !=
                 std::string::npos,
             "a definition of another size is named");
    MP_CHECK(L::cacheDifference(base, "v1|definition 00aa|100|w3|m0|r0") ==
                 "was written with other settings: w2 -> w3",
             "a setting that differs is named: " + L::cacheDifference(base, "v1|definition 00aa|100|w3|m0|r0"));
    MP_CHECK(L::cacheDifference(base, base + "|z1") == "was written with other settings: - -> z1",
             "a setting only one side has is named");
    // A tuning is no loading setting (#1896).
    MP_CHECK(L::cacheDifference(base + "|b48000h:aa", base + "|b48000h:bb") ==
                 "was written for another pitch or temperament: b48000h:aa -> b48000h:bb",
             "a tuning is named: " + L::cacheDifference(base + "|b48000h:aa", base + "|b48000h:bb"));
    MP_CHECK(L::cacheDifference(base + "|b48000h:aa", base + "|b96000H:aa").find("another sample rate of the audio device") !=
                 std::string::npos,
             "a device's rate is named");
    MP_CHECK(L::cacheDifference(base + "|b48000h:aa", base).find("other settings: b48000h:aa -> -") != std::string::npos,
             "the tuning at load turned off is a setting");
    // A cache from a build before #1659: no setting changed (#1695).
    const std::string before = "v1|definition 00aa|100|w1|l0|s0|c0|r2", after = "v1|definition 00aa|100|w1|l0|c1|s0|c0|r2";
    for (const auto& [from, to] : {std::pair{before, after}, std::pair{after, before}})
      MP_CHECK(L::cacheDifference(from, to) ==
                   "was written by another version of Masterpiece, which reads the samples' loops differently",
               "another version's cache is named as that: " + L::cacheDifference(from, to));
    MP_CHECK(L::cacheDifference(before, "v1|definition 00aa|100|w1|l0|c1|s0|c1|r2").find("other settings: c0 -> c1") !=
                 std::string::npos,
             "a setting that changed too is still named");

    // The same in a real load.
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_cache_reasons");
    root.deleteRecursively();
    root.createDirectory();
    const auto cacheDir = root.getChildFile("cache");
    cacheDir.createDirectory();
    mp::OrganModel model;
    for (int i = 1; i <= 20; ++i) {
      const auto name = "s" + std::to_string(i) + ".wav";
      writeWav(root.getChildFile(name));
      mp::SampleRef ref;
      ref.sampleId = i;
      ref.fileName = name;
      model.samples[i] = ref;
    }
    auto load = [&](const std::string& stamp, CapturedLog& log) {
      mp::SampleLibrary lib;
      lib.setLoadThreads(1);
      lib.setCacheDir(cacheDir.getFullPathName().toStdString());
      lib.setCacheMode(L::CacheMode::PerOrgan);
      lib.setCacheIdentity("Organ-1", stamp);
      const auto report = lib.loadAll(model, root.getFullPathName().toStdString(), 0, mp::LoopSelection::Longest);
      lib.finishCacheWrite(false);
      (void)log;
      return report.loaded;
    };
    {
      CapturedLog log;
      MP_CHECK(load("definition 00aa|100", log) == 20, "the first load reads every sample");
      MP_CHECK(log.has("cache: not read: there is no cache at") && log.has("samples-Organ-1.mpcache"),
               "and says there was no cache yet: " + log.all());
      MP_CHECK(log.has("cache: saved"), "and saves one");
    }
    {
      CapturedLog log;
      MP_CHECK(load("definition 00aa|100", log) == 20 && !log.has("not read"),
               "the same load reads the cache and says nothing of a miss: " + log.all());
    }
    {
      CapturedLog log;
      MP_CHECK(load("definition 00bb|100", log) == 20, "another version of the definition loads");
      MP_CHECK(log.has("was written for another definition, or another version of this one"),
               "and the log says why the cache was passed over: " + log.all());
    }
    {
      // A sample that is there and cannot be read: no cache, and the log says why.
      root.getChildFile("s3.wav").replaceWithText("not a wav file");
      cacheDir.deleteRecursively();
      cacheDir.createDirectory();
      CapturedLog log;
      load("definition 00aa|100", log);
      MP_CHECK(log.has("cache: not written: 1 sample(s) could not be read"),
               "an unreadable sample leaves no cache, and the log says so: " + log.all());
    }
    root.deleteRecursively();
  }
};
static CacheReasonsTest g_cacheReasons;

namespace {

// One manual, one rank, one sample, under `root` as an installed set lies.
juce::File writeInstalledOrgan(const juce::File& root) {
  const auto defs = root.getChildFile("OrganDefinitions");
  const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
  defs.createDirectory();
  pkg.createDirectory();
  writeWav(pkg.getChildFile("tone.wav"));
  const auto odf = defs.getChildFile("moved.Organ_Hauptwerk_xml");
  odf.replaceWithText(
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
      "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Moved</Identification_Name>"
      "<Identification_UniqueOrganID>1106</Identification_UniqueOrganID></_General></ObjectList>"
      "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
      "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
      "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
      "<SampleFilename>tone.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
      "<Pitch_ExactSamplePitch>440</Pitch_ExactSamplePitch></Sample></ObjectList>"
      "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>A</Name></Rank></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01\">"
      "<Pipe_SoundEngine01><PipeID>301</PipeID><RankID>201</RankID><NormalMIDINoteNumber>69</NormalMIDINoteNumber></Pipe_SoundEngine01>"
      "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">"
      "<Pipe_SoundEngine01_Layer><LayerID>401</LayerID><PipeID>301</PipeID></Pipe_SoundEngine01_Layer>"
      "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">"
      "<Pipe_SoundEngine01_AttackSample><UniqueID>501</UniqueID><LayerID>401</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>"
      "</ObjectList><ObjectList ObjectType=\"Keyboard\">"
      "<Keyboard><KeyboardID>701</KeyboardID><Name>I</Name><DefaultInputOutputKeyboardAsgnCode>1</DefaultInputOutputKeyboardAsgnCode>"
      "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>"
      "</ObjectList><ObjectList ObjectType=\"Division\"><Division><DivisionID>801</DivisionID><Name>Gt</Name></Division></ObjectList>"
      "<ObjectList ObjectType=\"KeyAction\">"
      "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>801</DestDivisionID>"
      "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>"
      "</ObjectList><ObjectList ObjectType=\"Stop\">"
      "<Stop><StopID>901</StopID><Name>A</Name><DivisionID>801</DivisionID><ControllingSwitchID>1101</ControllingSwitchID></Stop>"
      "</ObjectList><ObjectList ObjectType=\"StopRank\">"
      "<StopRank><StopID>901</StopID><RankID>201</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
      "<NumberOfMappedDivisionInputNodes>61</NumberOfMappedDivisionInputNodes></StopRank>"
      "</ObjectList><ObjectList ObjectType=\"Switch\">"
      "<Switch><SwitchID>1101</SwitchID><Name>A</Name><Latching>Y</Latching></Switch>"
      "</ObjectList></Hauptwerk>");
  return odf;
}

}  // namespace

class CacheAnyFolderTest final : public mp::test::Test {
public:
  CacheAnyFolderTest() : Test("functional.load.cache-any-folder", Category::Functional) {}

  void run() override {
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_cache_any_folder");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto data = dir.getChildFile("data");
    data.createDirectory();
    const auto previous = mp::dataFolder();
    mp::setDataFolder(data);

    // The set installed on one drive, and the same files on another, copied
    // later: the copy's definition carries another date.
    const auto first = writeInstalledOrgan(dir.getChildFile("E"));
    MP_CHECK(dir.getChildFile("E").copyDirectoryTo(dir.getChildFile("G")), "the set is copied");
    // With the samples' times kept to the last tick, as a copy in the file
    // manager, cp -a or rsync -a keeps them: a sample file with another time
    // is a changed one. juce::File sets whole milliseconds only.
    for (const auto& f : dir.getChildFile("E").findChildFiles(juce::File::findFiles, true, "*.wav")) {
      const auto to = dir.getChildFile("G").getChildFile(f.getRelativePathFrom(dir.getChildFile("E")));
      std::error_code ec;
      std::filesystem::last_write_time(mp::pathOf(to.getFullPathName().toStdString()),
                                       std::filesystem::last_write_time(mp::pathOf(f.getFullPathName().toStdString()), ec),
                                       ec);
      MP_CHECK(!ec, "the sample keeps its time: " + ec.message());
    }
    const auto second = dir.getChildFile("G").getChildFile("OrganDefinitions").getChildFile("moved.Organ_Hauptwerk_xml");
    second.setLastModificationTime(juce::Time::getCurrentTime() + juce::RelativeTime::hours(2));
    // The suite's own cache folder; a cache left by an earlier run goes first.
    mp::MasterpieceProcessor::defaultCacheDirectory().getChildFile("samples-Moved-1106.mpcache").deleteFile();

    juce::File cacheFile;
    juce::Time written;
    {
      CapturedLog log;
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(first, 0, false).ok, "the organ loads from its first folder");
      cacheFile = proc.organCacheFile();
      MP_CHECK(cacheFile.existsAsFile() && log.has("cache: saved"),
               "and its cache is written: " + cacheFile.getFullPathName().toStdString() + " " + log.all());
      written = cacheFile.getLastModificationTime();
    }
    {
      CapturedLog log;
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(second, 0, false).ok, "the same organ loads from the other folder");
      MP_CHECK(proc.organCacheFile() == cacheFile, "with the same cache file");
      MP_CHECK(!log.has("cache: not read") && !log.has("cache: saved"),
               "read from that cache, which is left as it was: " + log.all());
      MP_CHECK(cacheFile.getLastModificationTime() == written, "the cache is not written again");
    }
    {
      // A changed definition is another organ's cache: read from the files,
      // and the log says why.
      second.replaceWithText(second.loadFileAsString().replace("<Name>A</Name></Rank>", "<Name>B</Name></Rank>"));
      CapturedLog log;
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(second, 0, false).ok, "the changed definition loads");
      MP_CHECK(log.has("was written for another definition, or another version of this one"),
               "from its files, and the log says why: " + log.all());
    }

    cacheFile.deleteFile();
    mp::setDataFolder(previous);
    dir.deleteRecursively();
  }
};
static CacheAnyFolderTest g_cacheAnyFolder;

// A file the definition does not name, in a folder with samples: a thumbnail
// database, a note, another program's settings. The cache stays good. A
// changed sample still makes it out of date. Each outcome gets a line in
// cache-history.txt beside the caches.
class CacheOtherFilesTest final : public mp::test::Test {
public:
  CacheOtherFilesTest() : Test("functional.load.cache-other-files", Category::Functional) {}

  void run() override {
    using L = mp::SampleLibrary;
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_cache_other_files");
    root.deleteRecursively();
    root.createDirectory();
    const auto cacheDir = root.getChildFile("cache");
    cacheDir.createDirectory();
    mp::OrganModel model;
    for (int i = 1; i <= 6; ++i) {
      const auto name = "s" + std::to_string(i) + ".wav";
      writeWav(root.getChildFile(name));
      mp::SampleRef ref;
      ref.sampleId = i;
      ref.fileName = name;
      model.samples[i] = ref;
    }
    auto load = [&](CapturedLog& log) {
      mp::SampleLibrary lib;
      lib.setLoadThreads(1);
      lib.setCacheDir(cacheDir.getFullPathName().toStdString());
      lib.setCacheMode(L::CacheMode::PerOrgan);
      lib.setCacheIdentity("Organ-2", "definition 00aa|100");
      const auto report = lib.loadAll(model, root.getFullPathName().toStdString(), 0, mp::LoopSelection::Longest);
      lib.finishCacheWrite(false);
      (void)log;
      return report.loaded;
    };
    {
      CapturedLog log;
      MP_CHECK(load(log) == 6 && log.has("cache: saved"), "the first load saves a cache: " + log.all());
    }
    root.getChildFile("Thumbs.db").replaceWithText("thumbnails");
    root.getChildFile("desktop.ini").replaceWithText("[.ShellClassInfo]");
    root.getChildFile("notes.txt").replaceWithText("another program's file");
    {
      CapturedLog log;
      MP_CHECK(load(log) == 6 && !log.has("not read"),
               "files the definition does not name leave the cache good: " + log.all());
    }
    root.getChildFile("notes.txt").replaceWithText("another program's file, changed later");
    {
      CapturedLog log;
      MP_CHECK(load(log) == 6 && !log.has("not read"), "a change to such a file leaves it good too: " + log.all());
    }
    {
      // A sample of another length.
      juce::WavAudioFormat wav;
      std::unique_ptr<juce::FileOutputStream> os(root.getChildFile("s2.wav").createOutputStream());
      os->setPosition(0);
      os->truncate();
      std::unique_ptr<juce::AudioFormatWriter> w(
          wav.createWriterFor(os.release(), 48000.0, 1, 16, juce::StringPairArray(), 0));
      juce::AudioBuffer<float> tone(1, 9600);
      tone.clear();
      w->writeFromAudioSampleBuffer(tone, 0, 9600);
    }
    {
      CapturedLog log;
      MP_CHECK(load(log) == 6 && log.has("cache: not read"), "a changed sample makes the cache out of date: " + log.all());
    }
    const auto history = cacheDir.getChildFile("cache-history.txt");
    MP_CHECK(history.existsAsFile(), "the history file is there");
    juce::StringArray lines;
    history.readLines(lines);
    lines.removeEmptyStrings();
    MP_CHECK(lines.size() >= 3, "it holds a line for each outcome: " + history.loadFileAsString().toStdString());
    MP_CHECK(lines[0].contains("samples-Organ-2.mpcache not read: there is no cache"),
             "the first line says there was no cache yet: " + lines[0].toStdString());
    MP_CHECK(history.loadFileAsString().contains("samples-Organ-2.mpcache saved"), "a save has its line");
    MP_CHECK(lines[lines.size() - 1].contains("saved") && lines[lines.size() - 2].contains("not read"),
             "the last lines say the cache was passed over and written again: " +
                 history.loadFileAsString().toStdString());
    root.deleteRecursively();
  }
};
static CacheOtherFilesTest g_cacheOtherFiles;

// A cache from an earlier release carries a stamp over every file in the
// sample folders. It serves on while those files stand as they were. A file
// change there that the new stamp leaves alone makes it out of date this
// once, and the cache written then carries the new stamp.
class CacheEarlierStampTest final : public mp::test::Test {
public:
  CacheEarlierStampTest() : Test("functional.load.cache-earlier-stamp", Category::Functional) {}

  void run() override {
    using L = mp::SampleLibrary;
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_cache_earlier_stamp");
    root.deleteRecursively();
    root.createDirectory();
    const auto cacheDir = root.getChildFile("cache");
    cacheDir.createDirectory();
    mp::OrganModel model;
    for (int i = 1; i <= 6; ++i) {
      const auto name = "s" + std::to_string(i) + ".wav";
      writeWav(root.getChildFile(name));
      mp::SampleRef ref;
      ref.sampleId = i;
      ref.fileName = name;
      model.samples[i] = ref;
    }
    const std::string rootPath = root.getFullPathName().toStdString();
    auto load = [&](CapturedLog& log) {
      mp::SampleLibrary lib;
      lib.setLoadThreads(1);
      lib.setCacheDir(cacheDir.getFullPathName().toStdString());
      lib.setCacheMode(L::CacheMode::PerOrgan);
      lib.setCacheIdentity("Organ-3", "definition 00aa|100");
      const auto report = lib.loadAll(model, rootPath, 0, mp::LoopSelection::Longest);
      lib.finishCacheWrite(false);
      (void)log;
      return report.loaded;
    };
    const auto cacheFile = cacheDir.getChildFile("samples-Organ-3.mpcache");
    // The fingerprint sits after the magic and the version, as a 32-bit
    // length and its bytes.
    auto fingerprintOf = [&] {
      juce::MemoryBlock b;
      cacheFile.loadFileAsData(b);
      if (b.getSize() < 12) return std::string();
      uint32_t n = 0;
      std::memcpy(&n, static_cast<const char*>(b.getData()) + 8, 4);
      if (b.getSize() < 12 + static_cast<size_t>(n)) return std::string();
      return std::string(static_cast<const char*>(b.getData()) + 12, n);
    };
    {
      CapturedLog log;
      MP_CHECK(load(log) == 6 && log.has("cache: saved"), "the first load saves a cache: " + log.all());
    }
    root.getChildFile("Thumbs.db").replaceWithText("thumbnails");
    // The cache as an earlier release wrote it: the same, with the stamp of
    // every file in the folder.
    {
      mp::SampleLibrary lib;
      const std::string now = "|n" + lib.sampleFilesStamp(model, rootPath);
      const std::string earlier = "|f" + lib.sampleFilesStamp(model, rootPath, false);
      MP_CHECK(now.substr(2) != earlier.substr(2), "the two stamps differ with a file the definition does not name");
      std::string fp = fingerprintOf();
      const auto at = fp.find(now);
      MP_CHECK(at != std::string::npos, "the cache carries the new stamp: " + fp);
      if (at == std::string::npos) return;
      fp.replace(at, now.size(), earlier);
      juce::MemoryBlock b;
      cacheFile.loadFileAsData(b);
      uint32_t n = 0;
      std::memcpy(&n, static_cast<const char*>(b.getData()) + 8, 4);
      juce::MemoryOutputStream out;
      out.write(b.getData(), 8);
      const auto len = static_cast<uint32_t>(fp.size());
      out.write(&len, 4);
      out.write(fp.data(), fp.size());
      out.write(static_cast<const char*>(b.getData()) + 12 + n, b.getSize() - 12 - n);
      MP_CHECK(cacheFile.replaceWithData(out.getData(), out.getDataSize()), "the earlier cache is written");
    }
    {
      CapturedLog log;
      MP_CHECK(load(log) == 6 && !log.has("not read") && !log.has("cache: saved"),
               "an earlier release's cache serves on, as it is: " + log.all());
      MP_CHECK(fingerprintOf().find("|f") != std::string::npos, "and keeps its stamp");
    }
    root.getChildFile("Thumbs.db").replaceWithText("thumbnails, changed later");
    {
      CapturedLog log;
      MP_CHECK(load(log) == 6 && log.has("cache: not read") && log.has("was written for other sample files") &&
                   log.has("cache: saved"),
               "a change it counted makes it out of date this once: " + log.all());
      MP_CHECK(fingerprintOf().find("|n") != std::string::npos, "and the new cache carries the new stamp");
    }
    root.getChildFile("Thumbs.db").replaceWithText("thumbnails, changed again");
    {
      CapturedLog log;
      MP_CHECK(load(log) == 6 && !log.has("not read"), "after that such changes leave it good: " + log.all());
    }
    root.deleteRecursively();
  }
};
static CacheEarlierStampTest g_cacheEarlierStamp;

// The stamp of the sample files is part of every cache's fingerprint: with
// another value the program would make each cache again. Here it is worked out
// by hand, for a definition that writes one folder in three ways.
class CacheStampValueTest final : public mp::test::Test {
public:
  CacheStampValueTest() : Test("functional.load.cache-stamp-value", Category::Functional) {}

  void run() override {
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_cache_stamp_value");
    root.deleteRecursively();
    const juce::Time changed(juce::int64(1600000000) * 1000);
#if defined(_WIN32)
    const int64_t when = (int64_t(1600000000) + 11644473600) * 10000000;
#else
    const int64_t when = int64_t(1600000000) * 1000000000;
#endif
    const auto fnv = [](uint64_t x, const void* data, size_t size) {
      for (size_t i = 0; i < size; ++i) x = (x ^ static_cast<const unsigned char*>(data)[i]) * 1099511628211ull;
      return x;
    };
    const uint64_t start = 1469598103934665603ull;
    const auto file = [&](const std::string& folder, const std::string& name, uint64_t size) {
      const auto f = root.getChildFile(folder).getChildFile(name);
      f.getParentDirectory().createDirectory();
      f.replaceWithText(juce::String::repeatedString("x", static_cast<int>(size)));
      f.setLastModificationTime(changed);
      return fnv(fnv(fnv(start, name.data(), name.size()), &size, sizeof size), &when, sizeof when);
    };
    const uint64_t great = file("Great", "036.wav", 30) + file("Great", "037.wav", 31) + file("Great", "038.wav", 32);
    const uint64_t pedal = file("Pedal", "036.wav", 33);
    file("Great", "Thumbs.db", 34);
    const auto folder = [&](uint64_t h, const std::string& name, uint64_t sum) {
      return fnv(fnv(h, name.data(), name.size()), &sum, sizeof sum);
    };
    const std::string wanted = "4-" + std::to_string(folder(folder(start, "Great", great), "Pedal", pedal));

    mp::OrganModel model;
    for (const char* name : {"Great\\036.wav", "/Great/037.WAV", "Great/038.wav", "Pedal/036.wav", "Pedal/away.wav"}) {
      mp::SampleRef ref;
      ref.sampleId = static_cast<mp::Id>(model.samples.size() + 1);
      ref.fileName = name;
      model.samples[ref.sampleId] = ref;
    }
    for (const int threads : {1, 8}) {
      mp::SampleLibrary lib;
      lib.setLoadThreads(threads);
      const std::string stamp = lib.sampleFilesStamp(model, root.getFullPathName().toStdString());
      MP_CHECK(stamp == wanted, "the stamp on " + std::to_string(threads) + " thread(s): " + stamp + ", by hand " + wanted);
    }
    root.deleteRecursively();
  }
};
static CacheStampValueTest g_cacheStampValue;

// Save writes every setting of the program and of the organ. What it writes
// makes no cache out of date unless the samples themselves would differ
// (#1896). A small organ, a change, Save, and the next load.
class CacheAfterSaveTest final : public mp::test::Test {
public:
  CacheAfterSaveTest() : Test("functional.load.cache-after-save", Category::Functional) {}

  void run() override {
    using Proc = mp::MasterpieceProcessor;
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_cache_after_save");
    dir.deleteRecursively();
    const auto data = dir.getChildFile("data");
    data.createDirectory();
    const auto previous = mp::dataFolder();
    mp::setDataFolder(data);
    const auto odf = writeInstalledOrgan(dir.getChildFile("organ"));
    const auto wav = dir.getChildFile("organ/OrganInstallationPackages/000001/tone.wav");
    const auto cacheFile = Proc::defaultCacheDirectory().getChildFile("samples-Moved-1106.mpcache");
    cacheFile.deleteFile();

    // One session: the organ loads, the change is made, Save is pressed.
    // Returns what the log said of the cache at the load.
    const auto session = [&](const std::function<void(Proc&)>& change, double rate = 48000.0) {
      CapturedLog log;
      Proc proc;
      proc.prepareToPlay(rate, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      juce::StringArray said;
      for (const auto& line : log.lines)
        if (line.contains("cache: not read") || line.contains("cache: saved") || line.contains("another compression"))
          said.add(line);
      if (change) change(proc);
      MP_CHECK(proc.saveEverything(), "Save writes the settings");
      return said.joinIntoString(" | ").toStdString();
    };
    MP_CHECK(session({}).find("there is no cache") != std::string::npos, "the first load writes the cache");

    const std::vector<std::pair<std::string, std::function<void(Proc&)>>> harmless{
        {"nothing", {}},
        {"the volume", [](Proc& p) { p.apvts().getParameter("masterGain")->setValueNotifyingHost(0.3f); }},
        {"the transposer", [](Proc& p) { p.setTranspose(2); }},
        {"the drift of the pipes", [](Proc& p) { p.setPipeDetuneCents(3.0f); }},
        {"the registration", [](Proc& p) { p.saveCurrentState(); }},
        {"the definition written again, the same",
         [&](Proc&) {
           const auto text = odf.loadFileAsString();
           odf.replaceWithText(text);
           odf.setLastModificationTime(juce::Time::getCurrentTime() + juce::RelativeTime::hours(3));
         }},
    };
    for (const auto& [name, change] : harmless) {
      session(change);
      const auto said = session({});
      MP_CHECK(said.empty(), "the cache is read after Save with a change to " + name + ": " + said);
    }

    // The samples are held tuned: these make it out of date once, by name.
    const std::vector<std::pair<std::string, std::function<void(Proc&)>>> tunings{
        {"the pitch", [](Proc& p) { p.setMasterPitchHz(430.0); }},
        {"the temperament", [this](Proc& p) {
           MP_CHECK(p.setTemperament("cents:" + mp::formatCents("Test", {0, -10, -7, -4, -14, -2, -12, -4, -8, -11, -4, -8})), "the temperament is set");
         }},
    };
    for (const auto& [name, change] : tunings) {
      session(change);
      const auto once = session({});
      MP_CHECK(once.find("another pitch or temperament") != std::string::npos,
               name + " is named as the reason: " + once);
      MP_CHECK(once.find("other settings") == std::string::npos, "and not as a loading setting: " + once);
      const auto twice = session({});
      MP_CHECK(twice.empty(), "and the load after it reads the cache: " + twice);
    }
    // A 48 kHz file is held in the same frames with the device at 48 and at
    // 96 kHz: one cache serves both.
    for (const double rate : {96000.0, 48000.0, 96000.0}) {
      const auto other = session({}, rate);
      MP_CHECK(other.empty(), "the cache serves the device at " + std::to_string(rate) + ": " + other);
    }
    const auto third = session({}, 44100.0);
    MP_CHECK(third.find("another sample rate of the audio device") != std::string::npos,
             "a rate that needs other frames is named: " + third);
    session({});

    // A sample file another program wrote again counts as changed.
    wav.setLastModificationTime(juce::Time::getCurrentTime() + juce::RelativeTime::hours(3));
    const auto touched = session({});
    MP_CHECK(touched.find("was written for other sample files") != std::string::npos,
             "a sample file with another date is named: " + touched);
    MP_CHECK(session({}).empty(), "once");

    cacheFile.deleteFile();
    mp::setDataFolder(previous);
    dir.deleteRecursively();
  }
};
static CacheAfterSaveTest g_cacheAfterSave;

// The Light compression of 0.11 opens as Adaptive. Its caches are compressed
// anew from the cache, once, and the sample files are not decoded (#1896).
class CacheFromLightTest final : public mp::test::Test {
public:
  CacheFromLightTest() : Test("functional.load.cache-from-light", Category::Functional) {}

  void run() override {
    using L = mp::SampleLibrary;
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_cache_from_light");
    root.deleteRecursively();
    const auto cacheDir = root.getChildFile("cache");
    cacheDir.createDirectory();
    mp::OrganModel model;
    for (int i = 1; i <= 6; ++i) {
      const auto name = "s" + std::to_string(i) + ".wav";
      writeWav(root.getChildFile(name));
      mp::SampleRef ref;
      ref.sampleId = i;
      ref.fileName = name;
      model.samples[i] = ref;
    }
    const auto load = [&](mp::SplitRiceLevel level) {
      CapturedLog log;
      L lib;
      lib.setLoadThreads(1);
      lib.setCodeSamples(true);
      lib.setCodeLevel(level);
      lib.setCacheDir(cacheDir.getFullPathName().toStdString());
      lib.setCacheMode(L::CacheMode::PerOrgan);
      lib.setCacheIdentity("Organ-5", "definition 00aa|100");
      const auto report = lib.loadAll(model, root.getFullPathName().toStdString(), 0, mp::LoopSelection::Longest);
      lib.finishCacheWrite(false);
      MP_CHECK(report.loaded == 6, "every sample loads");
      return log.all();
    };
    MP_CHECK(load(mp::SplitRiceLevel::UltraLight).find("cache: saved") != std::string::npos, "a Light cache is written");
    const auto first = load(mp::SplitRiceLevel::Adaptive);
    MP_CHECK(first.find("compressed anew from the cache") != std::string::npos &&
                 first.find("not read") == std::string::npos,
             "it is converted, not made from the files: " + first);
    const auto second = load(mp::SplitRiceLevel::Adaptive);
    MP_CHECK(second.find("anew") == std::string::npos && second.find("not read") == std::string::npos &&
                 second.find("cache: saved") == std::string::npos,
             "once: the next load reads the new one: " + second);
    root.deleteRecursively();
  }
};
static CacheFromLightTest g_cacheFromLight;

#endif  // MP_TEST_HAS_AUDIO
