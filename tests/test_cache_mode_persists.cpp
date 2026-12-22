// The sample cache choice is the program's and outlives it (#565). It was
// kept with each organ, so "Off" chosen in Settings came back as "One cache"
// after a restart: every organ's file carried a "cache 1" line from before,
// and that line was read at each load.
#include "MpTest.h"

#include <cmath>

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

using mp::test::Category;
using CacheMode = mp::SampleLibrary::CacheMode;

namespace {

juce::File writeOrgan(const juce::File& dir, const juce::String& name = "Cache", int id = 83) {
  const auto odf = dir.getChildFile(name.toLowerCase() + ".Organ_Hauptwerk_xml");
  odf.replaceWithText(R"(<?xml version="1.0"?><Hauptwerk FileFormat="Organ">)"
                      R"(<ObjectList ObjectType="_General"><_General>)"
                      "<Identification_Name>" + name + "</Identification_Name>"
                      "<Identification_UniqueOrganID>" + juce::String(id) + "</Identification_UniqueOrganID>"
                      R"(</_General></ObjectList></Hauptwerk>)");
  return odf;
}

}  // namespace

class CacheModePersistsTest final : public mp::test::Test {
public:
  CacheModePersistsTest() : Test("functional.settings.cache-mode-persists", Category::Functional) {}

  void run() override {
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-cache-mode");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto odf = writeOrgan(dir);
    // The program's own settings file is not this test's to change.
    const auto data = dir.getChildFile("data");
    data.createDirectory();
    const auto previous = mp::dataFolder();
    mp::setDataFolder(data);

    {
      // An organ saved by an earlier version, with the cache line in its file.
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      MP_CHECK(proc.cacheMode() == CacheMode::PerOrgan, "the cache starts as one per organ (#1033)");
      const auto organFile = proc.settingsFileFor(odf);
      organFile.getParentDirectory().createDirectory();
      organFile.replaceWithText("# Masterpiece per-organ settings\ncache 1\n");

      proc.setCacheMode(CacheMode::Off);
      MP_CHECK(proc.globalSettingsFile().loadFileAsString().contains("samplecache 0"),
               "the choice is written the moment it is made");
    }
    {
      // The next start: a new engine, the same settings, the same organ.
      mp::MasterpieceProcessor again;
      again.prepareToPlay(48000.0, 256);
      again.loadGlobalDefaults();
      MP_CHECK(again.cacheMode() == CacheMode::Off, "Off is read back at the next start");
      MP_CHECK(again.loadOrgan(odf, 0, false).ok, "the organ loads again");
      MP_CHECK(again.cacheMode() == CacheMode::Off,
               "and the organ's old cache line does not bring one cache back");
      MP_CHECK(again.saveSettings(), "the organ's settings are saved");
      MP_CHECK(!again.settingsFileFor(odf).loadFileAsString().contains("\ncache "),
               "and the organ's file holds no cache line of its own");

      // From the command line: for this session, never written.
      again.overrideCacheMode(CacheMode::PerOrgan);
      MP_CHECK(again.cacheMode() == CacheMode::PerOrgan, "the command line holds for the session");
      again.setLastOrgan(dir.getChildFile("other.Organ_Hauptwerk_xml"));
      MP_CHECK(again.globalSettingsFile().loadFileAsString().contains("samplecache 0"),
               "and the player's own choice is the one written");
    }
    {
      // A global file from before, with "Save as global defaults"'s line only.
      data.getChildFile("settings.mpglobal").replaceWithText("cache 2\n");
      mp::MasterpieceProcessor older;
      older.loadGlobalDefaults();
      MP_CHECK(older.cacheMode() == CacheMode::PerOrgan, "a default saved by an earlier version is kept");
    }
    {
      // The single shared cache chosen before #1033 is one per organ now.
      data.getChildFile("settings.mpglobal").replaceWithText("samplecache 1\n");
      mp::MasterpieceProcessor single;
      single.loadGlobalDefaults();
      MP_CHECK(single.cacheMode() == CacheMode::PerOrgan, "the old single cache reads as one per organ");
    }

    mp::setDataFolder(previous);
    dir.deleteRecursively();
  }
};
static CacheModePersistsTest g_cacheModePersists;

// An organ's own sample cache choice (#1033): a cache for the organs played
// most with the program's setting Off, none for one organ with it on. Kept
// with the organ, and the one the load uses.
class OrganCacheChoiceTest final : public mp::test::Test {
public:
  OrganCacheChoiceTest() : Test("functional.settings.organ-cache-choice", Category::Functional) {}

  void run() override {
    using OrganCache = mp::MasterpieceProcessor::OrganCache;
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-organ-cache");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto odf = writeOrgan(dir);
    const auto data = dir.getChildFile("data");
    data.createDirectory();
    const auto previous = mp::dataFolder();
    mp::setDataFolder(data);

    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      MP_CHECK(proc.organCache() == OrganCache::AsProgram, "an organ follows the program's setting at first");
      MP_CHECK(proc.organCacheMode() == CacheMode::PerOrgan, "which is one cache per organ");

      proc.setCacheMode(CacheMode::Off);
      MP_CHECK(proc.organCacheMode() == CacheMode::Off, "the program's Off holds for an organ with no choice");
      proc.setOrganCache(OrganCache::Own);
      MP_CHECK(proc.organCacheMode() == CacheMode::PerOrgan, "an organ's own cache holds with the program's Off");
      MP_CHECK(proc.saveSettings(), "the organ's settings are saved");
      MP_CHECK(proc.settingsFileFor(odf).loadFileAsString().contains("organcache 1"),
               "with the organ's choice in its file");
    }
    {
      mp::MasterpieceProcessor again;
      again.prepareToPlay(48000.0, 256);
      again.loadGlobalDefaults();
      MP_CHECK(again.loadOrgan(odf, 0, false).ok, "the organ loads again");
      MP_CHECK(again.organCache() == OrganCache::Own, "its own cache is read back");
      MP_CHECK(again.sampleLibrary().cacheMode() == CacheMode::PerOrgan, "and the load used a cache of its own");

      // Deleting this organ's cache leaves the other organs' alone.
      const auto mine = again.organCacheFile();
      MP_CHECK(mine.getFileName().startsWith("samples-") && mine.getFileName().endsWith(".mpcache"),
               "the organ's cache is its own file, got " + mine.getFullPathName().toStdString());
      const auto other = mine.getSiblingFile("samples-another-organ-7.mpcache");
      mine.getParentDirectory().createDirectory();
      mine.replaceWithText("cache");
      mine.getSiblingFile(mine.getFileName() + ".part").replaceWithText("part");
      other.replaceWithText("cache");
      MP_CHECK(again.deleteOrganCache(), "the organ's cache is deleted");
      MP_CHECK(!mine.exists() && !mine.getSiblingFile(mine.getFileName() + ".part").exists(),
               "with the part of a write that stopped");
      MP_CHECK(other.existsAsFile(), "and another organ's cache stays");
      other.deleteFile();

      again.setCacheMode(CacheMode::Single);
      again.setOrganCache(OrganCache::None);
      MP_CHECK(again.organCacheMode() == CacheMode::Off, "no cache for this organ holds with the program's on");
      again.setOrganCache(OrganCache::AsProgram);
      MP_CHECK(again.organCacheMode() == CacheMode::Single, "and back to the program's choice");
      MP_CHECK(again.saveSettings(), "saved again");
      MP_CHECK(!again.settingsFileFor(odf).loadFileAsString().contains("organcache"),
               "an organ that follows the program writes no line");
      again.setKeepPortableCopy(true);
      again.setOrganCache(OrganCache::None);
      MP_CHECK(again.organCacheMode() == CacheMode::PerOrgan, "a portable copy keeps its cache");
    }

    mp::setDataFolder(previous);
    dir.deleteRecursively();
  }
};
static OrganCacheChoiceTest g_organCacheChoice;

// Save as default keeps an organ's cache choice and its sound realism for
// every organ without its own; the wizard's sound realism goes the same way
// (#1774). Both used to be written and then left unread: each new organ
// came up at As in Settings and Fastest.
class SavedDefaultsReachOrgansTest final : public mp::test::Test {
public:
  SavedDefaultsReachOrgansTest() : Test("functional.settings.saved-defaults-reach-organs", Category::Functional) {}

  void run() override {
    using OrganCache = mp::MasterpieceProcessor::OrganCache;
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-saved-defaults");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto first = writeOrgan(dir, "First", 91);
    const auto second = writeOrgan(dir, "Second", 92);
    const auto data = dir.getChildFile("data");
    data.createDirectory();
    const auto previous = mp::dataFolder();
    mp::setDataFolder(data);

    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(first, 0, false).ok, "the first organ loads");
      proc.setOrganCache(OrganCache::Own);
      proc.setWindRealism(3);
      MP_CHECK(proc.saveGlobalDefaults(), "Save as default");
      const auto global = data.getChildFile("settings.mpglobal").loadFileAsString();
      MP_CHECK(global.contains("organcache 1") && global.contains("windrealism 3"), "both are in the defaults");
    }
    {
      mp::MasterpieceProcessor later;
      later.prepareToPlay(48000.0, 256);
      MP_CHECK(later.loadOrgan(second, 0, false).ok, "an organ never loaded, in the next session");
      MP_CHECK(later.organCache() == OrganCache::Own, "takes the saved cache choice");
      MP_CHECK(later.windRealism() == 3, "and the saved sound realism");

      later.setOrganCache(OrganCache::AsProgram);
      later.setWindRealism(1);
      MP_CHECK(later.saveSettings(), "its own choices are saved");
      const auto own = later.settingsFileFor(second).loadFileAsString();
      MP_CHECK(own.contains("organcache 2") && own.contains("windrealism 1"),
               "written where they differ from the defaults");
      MP_CHECK(later.loadOrgan(first, 0, false).ok, "the first organ");
      MP_CHECK(later.organCache() == OrganCache::Own && later.windRealism() == 3, "keeps the defaults");
      MP_CHECK(later.loadOrgan(second, 0, false).ok, "the second organ again");
      MP_CHECK(later.organCache() == OrganCache::AsProgram && later.windRealism() == 1, "keeps its own");
    }

    mp::setDataFolder(previous);
    dir.deleteRecursively();
  }
};
static SavedDefaultsReachOrgansTest g_savedDefaultsReachOrgans;

// The master volume at each start, and the most a new organ starts at
// (D#1774). An organ with a volume of its own loads at that.
class StartVolumeTest final : public mp::test::Test {
public:
  StartVolumeTest() : Test("functional.settings.start-volume", Category::Functional) {}

  void run() override {
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-start-volume");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto first = writeOrgan(dir, "First", 93);
    const auto second = writeOrgan(dir, "Second", 94);
    const auto third = writeOrgan(dir, "Third", 95);
    const auto data = dir.getChildFile("data");
    data.createDirectory();
    const auto previous = mp::dataFolder();
    mp::setDataFolder(data);
    const auto gainOf = [](mp::MasterpieceProcessor& p) {
      return juce::Decibels::gainToDecibels(p.apvts().getRawParameterValue("masterGain")->load());
    };
    const auto setGain = [](mp::MasterpieceProcessor& p, float db) {
      auto* g = p.apvts().getParameter("masterGain");
      g->setValueNotifyingHost(g->convertTo0to1(juce::Decibels::decibelsToGain(db)));
    };
    const auto near = [](float a, float b) { return std::abs(a - b) < 0.1f; };

    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.startVolume() == 0.0f, "0 dB until the player sets one");
      proc.setStartVolume(-20.0f);
      const auto global = data.getChildFile("settings.mpglobal").loadFileAsString();
      MP_CHECK(global.contains("startvolume -20.0"), "the starting volume is in the global file");
      MP_CHECK(proc.loadOrgan(first, 0, false).ok, "the first organ loads");
      setGain(proc, -12.0f);
      MP_CHECK(proc.saveSettings(), "the first organ keeps its volume");
    }
    {
      mp::MasterpieceProcessor later;
      later.prepareToPlay(48000.0, 256);
      later.loadGlobalDefaults();
      MP_CHECK(near(later.startVolume(), -20.0f), "the next session reads it");
      later.applyStartVolume();
      MP_CHECK(near(gainOf(later), -20.0f), "and starts at it");
      MP_CHECK(later.loadOrgan(first, 0, false).ok, "the first organ");
      MP_CHECK(near(gainOf(later), -12.0f), "loads at its own volume: " + std::to_string(gainOf(later)));
      MP_CHECK(later.loadOrgan(second, 0, false).ok, "a new organ");
      MP_CHECK(near(gainOf(later), -20.0f),
               "starts no louder than the starting volume: " + std::to_string(gainOf(later)));
      setGain(later, -30.0f);
      MP_CHECK(later.loadOrgan(third, 0, false).ok, "another new organ");
      MP_CHECK(near(gainOf(later), -30.0f), "below it, it keeps the volume in force: " + std::to_string(gainOf(later)));
      later.setStartVolume(-40.0f);
      later.applyStartVolume();
      MP_CHECK(later.apvts().getRawParameterValue("masterGain")->load() == 0.0f, "-40 dB starts in silence");
      later.setStartVolume(0.0f);
      MP_CHECK(!data.getChildFile("settings.mpglobal").loadFileAsString().contains("startvolume"),
               "0 dB leaves no line");
    }

    mp::setDataFolder(previous);
    dir.deleteRecursively();
  }
};
static StartVolumeTest g_startVolume;

// Save as default can reach the organs that hold loading settings of their
// own (#1774): only the Loading lines leave their files.
class DefaultLoadingForAllTest final : public mp::test::Test {
public:
  DefaultLoadingForAllTest() : Test("functional.settings.default-loading-for-all", Category::Functional) {}

  void run() override {
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-default-loading");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto first = writeOrgan(dir, "First", 85), second = writeOrgan(dir, "Second", 86);
    const auto data = dir.getChildFile("data");
    data.createDirectory();
    const auto previous = mp::dataFolder();
    mp::setDataFolder(data);
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(first, 0, false).ok, "the first organ loads");
      proc.setSampleStorage(mp::SampleStorage::Int16);
      proc.setLoadMono(true);
      proc.setTranspose(3);
      MP_CHECK(proc.saveSettings(), "it keeps settings of its own");
      const auto file = proc.settingsFileFor(first);
      MP_CHECK(proc.loadOrgan(second, 0, false).ok, "the second organ loads");
      proc.setSampleStorage(mp::SampleStorage::Int20);
      proc.setLoadMono(false);
      MP_CHECK(proc.saveGlobalDefaults(), "the default is saved");
      MP_CHECK(proc.organsWithOwnLoading() == 1, "one organ differs from it: " + std::to_string(proc.organsWithOwnLoading()));
      MP_CHECK(file.loadFileAsString().contains("storage 16"), "and keeps its own until the player says otherwise");
      MP_CHECK(proc.useDefaultLoadingForEveryOrgan() == 1, "its file changes");
      const auto text = file.loadFileAsString();
      MP_CHECK(!text.contains("storage ") && !text.contains("mono "), "the loading lines are gone");
      MP_CHECK(text.contains("transpose 3") && text.contains("gain "), "the others stay");
      MP_CHECK(proc.organsWithOwnLoading() == 0, "none differs any more");
      MP_CHECK(proc.loadOrgan(first, 0, false).ok, "the first organ loads again");
      MP_CHECK(proc.sampleStorage() == mp::SampleStorage::Int20 && !proc.loadMono(), "with the default");
      MP_CHECK(proc.transpose() == 3, "and its own transposition");
    }
    mp::setDataFolder(previous);
    dir.deleteRecursively();
  }
};
static DefaultLoadingForAllTest g_defaultLoadingForAll;

#endif  // MP_TEST_HAS_AUDIO
