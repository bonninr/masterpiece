// The automatic setup and the performance check try settings of their own: the
// player's stay in their files, and what a check changed goes back.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_core/TestSound.h"
#include "../src/mp_ui/PerformanceCheckWindow.h"
#include "../src/mp_ui/Settings.h"

namespace {

using mp::test::Category;

// The names of the files under `folder` that name the bench organ.
std::string ofTheBench(const juce::File& folder) {
  std::string names;
  for (const auto& f : folder.findChildFiles(juce::File::findFiles, true, "*erformance-bench*"))
    names += " " + f.getRelativePathFrom(folder).toStdString();
  return names;
}

// What the automatic setup does with its engine, a step at a time: the
// general file and the folders of settings stay as the player left them.
class SetupLeavesSettingsTest final : public mp::test::Test {
public:
  SetupLeavesSettingsTest() : Test("functional.diagnostics.setup-leaves-settings", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-setup-leaves");
    root.deleteRecursively();
    // Other tests load a bench organ too, and leave its cache in theirs.
    struct OwnFolders {
      juce::File data = mp::dataFolder(), cache = mp::MasterpieceProcessor::defaultCacheDirectory();
      ~OwnFolders() {
        mp::setDataFolder(data);
        mp::MasterpieceProcessor::setCacheDirectoryForTests(cache);
      }
    } back;
    mp::setDataFolder(root.getChildFile("data"));
    mp::MasterpieceProcessor::setCacheDirectoryForTests(root.getChildFile("cache"));
    mp::BenchOrganOptions o;
    o.manuals = 1;
    o.stopsPerManual = 1;
    const auto made = mp::writeBenchOrgan(root.getFullPathName().toStdString(), o);
    MP_CHECK(made.ok, "the bench organ written: " + made.error);

    mp::MasterpieceProcessor player;
    player.setRateAndBufferSizeDetails(48000.0, 256);
    player.prepareToPlay(48000.0, 256);
    player.setPolyphonyLimit(4096);
    player.setAutoVoiceLimit(true);
    const auto file = player.globalSettingsFile();
    const auto before = file.loadFileAsString();
    MP_CHECK(before.contains("polyphony 4096") && before.contains("autovoicelimit 1"), "the player's settings are there");
    {
      mp::ui::BenchCheck check(player);
      check.start();
      auto* bench = check.bench();
      MP_CHECK(bench != nullptr, "the setup has an engine of its own");
      MP_CHECK(bench->loadOrgan(juce::File(juce::String(made.organFile.string()))).ok, "the bench organ loads");
      bench->setPolyphonyLimit(mp::MasterpieceProcessor::checkPolyphony());
      mp::ui::ProcessorPerfRig rig(*bench);
      auto other = rig.save();
      rig.fullOrgan();
      other.prefetch = other.prefetch == 0 ? 4 : 0;
      other.sharing = other.sharing == 1 ? 0 : 1;
      rig.apply(other);
      rig.restore();
      bench->saveEverythingPending();
    }
    const auto after = file.loadFileAsString();
    MP_CHECK(after == before, "the general file is the player's still:\n" + after.toStdString());
    mp::MasterpieceProcessor next;
    next.loadGlobalDefaults();
    MP_CHECK(next.polyphonyLimit() == 4096, "the next start reads the player's limit: " + std::to_string(next.polyphonyLimit()));
    const auto kept = ofTheBench(mp::dataFolder()) + ofTheBench(player.cacheDirectory());
    MP_CHECK(kept.empty(), "no file of the bench organ stays:" + kept);
    root.deleteRecursively();
  }
};
SetupLeavesSettingsTest g_setupLeavesSettings;

// A performance check on the player's organ: the options it tries stay out of
// the general file, what the player changes meanwhile is in it at the end,
// and an organ that comes under the check keeps its own effects.
class CheckKeepsSettingsTest final : public mp::test::Test {
public:
  CheckKeepsSettingsTest() : Test("functional.diagnostics.check-keeps-settings", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    mp::test::SmallOrgan first("mp-check-keeps-1", 1, 7171), second("mp-check-keeps-2", 1, 7172);
    mp::test::Hands p(first.odf);
    auto& proc = p.proc;
    proc.setAutoVoiceLimit(true);
    const auto file = proc.globalSettingsFile();
    const auto before = file.loadFileAsString();
    MP_CHECK(before.contains("autovoicelimit 1"), "the player's choice is in the file");

    mp::ui::ProcessorPerfRig rig(proc);
    auto other = rig.save();
    rig.fullOrgan();
    MP_CHECK(file.loadFileAsString() == before, "the check's own limit is not the player's");
    const int ahead = other.prefetch;
    other.prefetch = ahead == 0 ? 4 : 0;
    rig.apply(other);
    MP_CHECK(proc.prefetchVoices() == other.prefetch, "the option is tried");
    MP_CHECK(file.loadFileAsString() == before, "and is not in the file");
    proc.setMemoryLimitMB(7171);
    rig.restore();
    const auto after = file.loadFileAsString();
    MP_CHECK(after.contains("autovoicelimit 1") && proc.prefetchVoices() == ahead, "the player's settings are back");
    MP_CHECK(after.contains("memlimit 7171"), "a change made meanwhile is saved");

    auto sw = proc.engineSwitch();
    MP_CHECK(!sw.simpleWavOnly, "the effects are on at the start");
    sw.simpleWavOnly = true;
    proc.setEngineSwitch(sw);
    rig.save();
    rig.fullOrgan();
    MP_CHECK(proc.loadOrgan(second.odf).ok, "another organ comes under the check");
    sw = proc.engineSwitch();
    sw.simpleWavOnly = false;
    proc.setEngineSwitch(sw);
    rig.organChanged();
    rig.restore();
    MP_CHECK(!proc.engineSwitch().simpleWavOnly, "it keeps its own effects");
  }
};
CheckKeepsSettingsTest g_checkKeepsSettings;

// Copy to other on the Voicing page: the copy is the organ's at the next start.
class CopyToOtherKeptTest final : public mp::test::Test {
public:
  CopyToOtherKeptTest() : Test("functional.voicing.copy-to-other-kept", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    mp::test::SmallOrgan organ("mp-copy-to-other", 1, 7173);
    {
      mp::test::Hands p(organ.odf);
      mp::PipeVoicing quieter;
      quieter.gainDb = -6.0f;
      p.proc.voicing().live().setRank(201, quieter);
      p.proc.voicingChanged();
      p.proc.saveSettingsIfDirty();
      mp::ui::VoicingPanel panel(p.proc);
      juce::TextButton* copy = nullptr;
      for (auto* c : panel.getChildren())
        if (auto* b = dynamic_cast<juce::TextButton*>(c); b != nullptr && b->getButtonText() == TRANS("Copy to other")) copy = b;
      MP_CHECK(copy != nullptr && copy->onClick, "the button is on the page");
      copy->onClick();
      MP_CHECK(p.proc.voicing().b.rank(201).gainDb == -6.0f, "the other set has the level");
      p.proc.saveEverythingPending();
    }
    mp::test::Hands again(organ.odf);
    MP_CHECK(again.proc.voicing().a.rank(201).gainDb == -6.0f, "the first set came back");
    MP_CHECK(again.proc.voicing().b.rank(201).gainDb == -6.0f,
             "and the copy: " + std::to_string(again.proc.voicing().b.rank(201).gainDb) + " dB");
  }
};
CopyToOtherKeptTest g_copyToOtherKept;

}  // namespace

#endif
