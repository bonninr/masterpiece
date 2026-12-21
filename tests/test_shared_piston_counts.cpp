// The combination screen's button counts kept for every organ (#1509): a
// console's pistons and toe studs are set up once, whatever organ is loaded.
#include "MpTest.h"

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

namespace {

using mp::test::Category;

class SharedPistonCountsTest final : public mp::test::Test {
public:
  SharedPistonCountsTest() : Test("functional.combinations.shared-piston-counts", Category::Functional) {}
  void run() override {
    const juce::File before = mp::dataFolder();
    const auto data = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-shared-counts");
    data.deleteRecursively();
    data.createDirectory();
    mp::setDataFolder(data);
    {
      const juce::String dir(MP_TEST_FIXTURES_DIR);
      const juce::File a(dir + "/minimal.Organ_Hauptwerk_xml"), b(dir + "/m22.tuning.Organ_Hauptwerk_xml"),
          c(dir + "/m24.expression.Organ_Hauptwerk_xml");
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      const auto& pc = proc.playerCombinations();
      const auto counts = [&] {
        return std::to_string(pc.generalCount()) + "/" + std::to_string(pc.divisionalCount()) + "/" +
               std::to_string(pc.reversibleCount()) + "/" + std::to_string(pc.scopedCount());
      };

      MP_CHECK(proc.loadOrgan(a, 0, true).ok, "the first organ loads");
      const auto ownDefault = counts();
      proc.setPlayerPistonCounts(20, 5);
      proc.setReversibleCount(30);
      MP_CHECK(!proc.sharedPistonCounts(), "off by default: each organ keeps its own");
      MP_CHECK(proc.loadOrgan(b, 0, true).ok, "a second organ");
      MP_CHECK(counts() == ownDefault, "off, a new organ has its own counts");

      MP_CHECK(proc.loadOrgan(a, 0, true).ok, "the first organ again");
      proc.setPlayerPistonCounts(20, 5);
      proc.setReversibleCount(30);
      proc.setScopedCount(40);
      proc.setSharedPistonCounts(true);
      MP_CHECK(proc.sharedPistonCounts(), "on");
      MP_CHECK(data.getChildFile("settings.mpglobal").loadFileAsString().contains("sharedpistoncounts 20 5 30 40"),
               "the counts are kept with the settings for every organ");
      MP_CHECK(proc.loadOrgan(b, 0, true).ok, "the second organ");
      MP_CHECK(counts() == "20/5/30/40", "has the first organ's counts, scoped pistons too (#1774)");
      proc.setPlayerPistonCounts(12, 3);
      proc.setScopedCount(20);
      MP_CHECK(proc.loadOrgan(c, 0, true).ok, "a third organ, never loaded");
      MP_CHECK(counts() == "12/3/30/20", "a change on one organ is every organ's");

      {
        mp::MasterpieceProcessor later;
        later.prepareToPlay(48000.0, 256);
        MP_CHECK(later.loadOrgan(a, 0, true).ok, "the first organ in the next session");
        MP_CHECK(later.sharedPistonCounts(), "still on in the next session");
        MP_CHECK(later.playerCombinations().generalCount() == 12, "with the counts kept");
        MP_CHECK(later.playerCombinations().scopedCount() == 20, "the scoped pistons' too");
      }

      proc.setSharedPistonCounts(false);
      MP_CHECK(!data.getChildFile("settings.mpglobal").loadFileAsString().contains("sharedpistoncounts"),
               "off: nothing kept");
    }
    mp::setDataFolder(before);
    data.deleteRecursively();
  }
};
static SharedPistonCountsTest g_sharedPistonCounts;

}  // namespace
