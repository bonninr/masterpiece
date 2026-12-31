// A GrandOrgue set with many panels, each drawing the manual and the same
// stop: the stop is a stop on every panel, whatever the number of keys drawn.
#include "MpTest.h"

#include "../src/mp_core/GrandOrgueImport.h"
#include "../src/mp_core/OdfLoader.h"
#include "../src/mp_core/OrganModel.h"

#include <string>

namespace {

class GrandOrgueManyPanelsTest final : public mp::test::Test {
public:
  GrandOrgueManyPanelsTest()
      : Test("functional.grandorgue.many-panels", mp::test::Category::Functional) {}

  void run() override {
    std::string organ =
        "[Organ]\nChurchName=Many\nHasPedals=N\nNumberOfManuals=1\nNumberOfWindchestGroups=1\n"
        "NumberOfSwitches=1\nNumberOfPanels=12\n[WindchestGroup001]\nName=Main\n"
        "[Switch001]\nName=Principal\nDisplayed=Y\nDispDrawstopCol=1\nDispDrawstopRow=1\n"
        "[Manual001]\nName=Great\nNumberOfLogicalKeys=61\nFirstAccessibleKeyMIDINoteNumber=36\n"
        "NumberOfAccessibleKeys=61\nDisplayed=Y\nNumberOfStops=1\nStop001=1\n"
        "[Stop001]\nName=Principal\nFunction=And\nSwitchCount=1\nSwitch001=1\nNumberOfLogicalPipes=2\n"
        "NumberOfAccessiblePipes=2\nFirstAccessiblePipeLogicalKeyNumber=1\nWindchestGroup=1\n"
        "Pipe001=P\\036.wav\nPipe002=P\\037.wav\n";
    for (int i = 1; i <= 12; ++i) {
      const std::string p = "Panel0" + std::string(i < 10 ? "0" : "") + std::to_string(i);
      organ += "[" + p + "]\nName=" + p + "\nHasPedals=N\nNumberOfManuals=1\nManual001=1\n"
               "NumberOfSwitches=1\nSwitch001=1\n[" + p + "Manual001]\nPositionX=10\nPositionY=300\n[" +
               p + "Switch001]\nPositionX=10\nPositionY=10\n";
    }
    const mp::GrandOrgueImportReport rep = mp::convertGrandOrgueText(organ);
    MP_CHECK(rep.ok, "the GrandOrgue definition converts: " + rep.error);
    mp::OdfLoader loader;
    mp::OrganModel m;
    mp::OdfDiagnostics diag;
    mp::OdfLoader::Options options;
    MP_CHECK(loader.loadFromXmlString(rep.xml, "many.organ", options, m, diag), "it loads");
    int mirrors = 0;
    bool taken = false;
    for (const auto& [id, sw] : m.switches)
      if (sw.name.rfind("__mirror of", 0) == 0) {
        ++mirrors;
        taken = taken || m.keyboardKeys.count(id) != 0;
      }
    MP_CHECK(mirrors == 12, "the stop is drawn again on every panel, got " + std::to_string(mirrors));
    MP_CHECK(m.keyboardKeys.size() >= 12u * 61u, "every panel's keys, got " + std::to_string(m.keyboardKeys.size()));
    MP_CHECK(!taken, "no stop drawn on a panel is taken for a key");
  }
};
GrandOrgueManyPanelsTest g_grandOrgueManyPanels;

}  // namespace
