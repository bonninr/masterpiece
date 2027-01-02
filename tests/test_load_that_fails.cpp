// A load that comes to no organ: a file that is gone, a definition that cannot
// be read, a load stopped before its first sample. The organ on the console
// plays on with its settings when the next one was never opened, and nothing
// of it is left when it was.
#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include <atomic>
#include <stdexcept>
#include <thread>

namespace {

using mp::OrganNetwork;
using mp::test::Category;
using mp::test::control;
using mp::test::Hands;
using mp::test::noteOff;
using mp::test::noteOn;
using mp::test::onBothNetworks;
using mp::test::SmallOrgan;

class FailedLoadKeepsOrganTest final : public mp::test::Test {
public:
  FailedLoadKeepsOrganTest() : Test("functional.loading.fails.keeps-organ", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-fails-organ", 2, 7301);
    // One cut off in the middle, one for another program alone, one of no
    // known kind, and a GrandOrgue file without its first section.
    const auto defs = organ.root.getChildFile("OrganDefinitions");
    const auto write = [&defs](const char* name, const juce::String& text) {
      const auto f = defs.getChildFile(name);
      f.replaceWithText(text, false, false, "\n");
      return f;
    };
    const std::vector<juce::File> unreadable{
        defs.getChildFile("gone.Organ_Hauptwerk_xml"),
        write("cut.Organ_Hauptwerk_xml", "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\"><ObjectList Obj"),
        write("other.Organ_Hauptwerk_xml", "<?xml version=\"1.0\"?><Something/>"),
        write("empty.organ", "no organ\n"),
    };
    onBothNetworks([&](OrganNetwork::Kind kind, const std::string& which) {
      mp::test::Hands h(organ.odf, kind);
      auto& p = h.proc;
      const auto file = p.settingsFileFor(organ.odf);
      file.deleteFile();
      p.setTranspose(3);
      p.setReleaseTailMs(700);
      p.setRankMixes({{1, "Near", {201}}});
      p.markSettingsDirty();
      MP_CHECK(p.saveSettingsIfDirty() && file.existsAsFile(), "the organ's settings are saved" + which);
      const auto saved = file.loadFileAsString();
      MP_CHECK(saved.contains("transpose 3"), "its transposition among them" + which);
      for (const auto& odf : unreadable)
        for (const bool pictures : {false, true}) {
          const std::string what = ": " + odf.getFileName().toStdString() + (pictures ? ", console only" : "") + which;
          const auto r = p.loadOrgan(odf, 0, pictures);
          MP_CHECK(!r.ok && !r.error.empty(), "the load fails and says why" + what);
          MP_CHECK(p.loadedOrganFile() == organ.odf, "the organ before is still there" + what);
          MP_CHECK(p.transpose() == 3 && p.rankMixes().size() == 1, "with its settings" + what);
          h.host({noteOn(1, 45)});
          h.run(4);
          MP_CHECK(h.voices() > 0, "it sounds" + what);
          h.host({noteOff(1, 45)});
          MP_CHECK(h.silent(), "and falls silent" + what);
          p.markSettingsDirty();
          p.saveSettingsIfDirty();
          MP_CHECK(file.loadFileAsString() == saved, "the next save writes its own settings" + what);
        }
      MP_CHECK(p.loadOrgan(organ.odf, 0, false).ok, "it loads again" + which);
    });
  }
};
FailedLoadKeepsOrganTest g_failedLoadKeepsOrgan;

// The marker a start reads after a crash names the organ that plays, not the
// one that never came.
class FailedLoadMarkerTest final : public mp::test::Test {
public:
  FailedLoadMarkerTest() : Test("functional.loading.fails.marker", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-fails-marker", 1, 7302);
    const auto broken = organ.odf.getSiblingFile("broken.Organ_Hauptwerk_xml");
    broken.replaceWithText("<Hauptwerk FileFormat=\"Organ\"><Obj");
    {
      mp::MasterpieceProcessor p;
      p.loadGlobalDefaults();
      p.setCrashGuard(true);
      p.prepareToPlay(48000.0, 256);
      MP_CHECK(p.loadOrgan(organ.odf, 0, false).ok, "the organ loads");
      MP_CHECK(!p.loadOrgan(broken, 0, false).ok, "the next one cannot be read");
      // No clean exit.
    }
    mp::MasterpieceProcessor next;
    next.loadGlobalDefaults();
    MP_CHECK(next.crashedOrgan() == organ.odf, "the next start names the organ that played");
  }
};
FailedLoadMarkerTest g_failedLoadMarker;

// The first organ's stop hums while it is drawn and clicks as it goes in. The
// second one's load stops before its first sample, for want of memory: no
// organ is left, and the block after it looks for no noise of the first.
class NothingReadTest final : public mp::test::Test {
public:
  NothingReadTest() : Test("functional.loading.fails.nothing-read", Category::Functional) {}
  void run() override {
    SmallOrgan first("mp-fails-first", 1, 7303), second("mp-fails-second", 1, 7304);
    const auto noise = [](int effect, int pipe) {
      juce::String s;
      s << "<StopRank><StopID>901</StopID><RankID>201</RankID><ActionTypeCode>21</ActionTypeCode><ActionEffectCode>"
        << effect << "</ActionEffectCode><MIDINoteNumIncrementFromDivisionToRank>" << pipe
        << "</MIDINoteNumIncrementFromDivisionToRank></StopRank>";
      return s;
    };
    first.odf.replaceWithText(first.odf.loadFileAsString().replace(
        "</StopRank></ObjectList>", "</StopRank>" + noise(1, 36) + noise(2, 37) + noise(3, 38) + "</ObjectList>"));
    onBothNetworks([&](OrganNetwork::Kind kind, const std::string& which) {
      Hands h(first.odf, kind);
      auto& p = h.proc;
      h.run(4);
      MP_CHECK(h.voices() > 0, "the stop hums while it is drawn" + which);
      // With the most used samples kept, an organ too large for the memory
      // opens all the same and reads the rest from the disk.
      p.setKeepMostUsed(false);
      p.memoryProbe = [] { return int64_t{0}; };
      const auto r = p.loadOrgan(second.odf, 0, false);
      MP_CHECK(!r.ok && r.memoryLow && r.samples.loaded == 0, "the load stops with nothing read" + which);
      MP_CHECK(p.loadedOrganFile() == juce::File() && p.organModel().stops.empty(), "no organ is left" + which);
      h.run(4);
      MP_CHECK(h.voices() == 0, "and nothing sounds" + which);
      p.memoryProbe = nullptr;
      h.load(first.odf);
      h.run(4);
      MP_CHECK(h.voices() > 0, "the first organ loads and hums again" + which);
    });
  }
};
NothingReadTest g_nothingRead;

// An exception in the middle of a load: the question for the maker's licence
// fails. The load ends as a failed one, with the console told that no organ is
// ready.
class ThrownTest final : public mp::test::Test {
public:
  ThrownTest() : Test("functional.loading.fails.thrown", Category::Functional) {}
  void run() override {
    SmallOrgan first("mp-throws-first", 1, 7305), second("mp-throws-second", 1, 7306);
    second.odf.replaceWithText(second.odf.loadFileAsString().replace(
        "<SampleFilename>tone.wav</SampleFilename>",
        "<SampleFilename>tone.wav</SampleFilename>"
        "<LicenceSerialNumRequiredForSampleFile>1</LicenceSerialNumRequiredForSampleFile>"));
    onBothNetworks([&](OrganNetwork::Kind kind, const std::string& which) {
      Hands h(first.odf, kind);
      auto& p = h.proc;
      int lamp = -1;
      p.outgoingProbe = [&lamp](const juce::MidiBuffer& out) {
        for (const auto meta : out)
          if (const auto m = meta.getMessage(); m.isController() && m.getControllerNumber() == 20)
            lamp = m.getControllerValue();
      };
      MP_CHECK(p.setReadyLampMessages("b0 14 7f", "b0 14 00"), "the ready lamp has its messages" + which);
      h.run(8);
      MP_CHECK(lamp == 127, "it is lit while an organ is ready: " + std::to_string(lamp) + which);
      p.licenceAsker = [](const std::string&, const std::string&) -> bool { throw std::runtime_error("no answer"); };
      const int loads = p.organLoads();
      const auto r = p.loadOrgan(second.odf, 0, false);
      p.licenceAsker = nullptr;
      MP_CHECK(!r.ok && r.error.find("no answer") != std::string::npos, "the load fails and says why: " + r.error + which);
      MP_CHECK(!p.organLoading() && p.organLoads() == loads + 1, "it is over" + which);
      MP_CHECK(p.loadedOrganFile() == juce::File() && p.organModel().stops.empty(), "no organ is left" + which);
      h.run(8);
      MP_CHECK(lamp == 0, "and the lamp is dark: " + std::to_string(lamp) + which);
      h.load(first.odf);
      h.run(8);
      MP_CHECK(lamp == 127, "until the next organ is ready: " + std::to_string(lamp) + which);
      p.outgoingProbe = nullptr;
    });
  }
};
ThrownTest g_thrown;

// The program closes while an archive is still being opened: it waits for
// that to end, as it does for a load.
class PackageThenQuitTest final : public mp::test::Test {
public:
  PackageThenQuitTest() : Test("functional.loading.package-then-quit", Category::Functional) {}
  void run() override {
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-package-quit");
    folder.deleteRecursively();
    folder.createDirectory();
    const auto package = folder.getChildFile("late.orgue");
    {
      juce::ZipFile::Builder zip;
      const auto add = [&zip](const juce::String& text, const char* name) {
        zip.addEntry(new juce::MemoryInputStream(text.toRawUTF8(), text.getNumBytesAsUTF8(), true), 0, name,
                     juce::Time::getCurrentTime());
      };
      add("[General]\nTitle=Late\nPackageID=7307\nOrganCount=1\nDependencyCount=0\n[Organ000]\nFilename=late.organ\n"
          "Title=Late\n",
          "organindex.ini");
      add("[Organ]\nChurchName=Late\n", "late.organ");
      juce::FileOutputStream os(package);
      zip.writeToStream(os, nullptr);
    }
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    p.beginPackageLoad();
    p.holdLoad(true);
    std::atomic<bool> ended{false};
    std::thread opener([&] {
      juce::String error;
      p.openPackagedOrgan(package, error);
      ended = true;
    });
    const auto reading = [&p] { return p.loadProgress().phase.load() == mp::LoadProgress::Phase::ReadingArchive; };
    for (int i = 0; i < 500 && !reading(); ++i) juce::Thread::sleep(10);
    const bool began = reading();
    const bool stopped = p.stopLoad(5000);
    for (int i = 0; i < 20 && !ended; ++i) juce::Thread::sleep(10);
    const bool over = ended;
    p.cancelLoad();
    p.holdLoad(false);
    opener.join();
    folder.deleteRecursively();
    MP_CHECK(began, "the archive is being read");
    MP_CHECK(stopped && over, "the program closes once that has ended");
  }
};
PackageThenQuitTest g_packageThenQuit;

}  // namespace

#endif
