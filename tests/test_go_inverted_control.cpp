// A GrandOrgue control shown the other way round: off as on, and on as off.
// The control's own section says it, and every panel that shows the control
// follows, as in GrandOrgue. A pedal that couples a manual to its own division
// is made this way, from a unison off shown inverted: down it plays, up it is
// silent. The same key in a panel's section of its own means nothing.
#include "MpTest.h"

#include "../src/mp_core/GrandOrgueImport.h"
#include "../src/mp_core/OdfLoader.h"
#include "../src/mp_core/OrganModel.h"

#include <string>
#include <vector>

namespace {

using mp::test::Category;

const char* const kPictures = "ImageOn=down.png\nImageOff=up.png\nWidth=20\nHeight=20\n";

std::string sound(const std::string& shown) {
  return "[WindchestGroup001]\nName=Main\n"
         "[Manual001]\nName=Grand Orgue\nNumberOfLogicalKeys=2\nFirstAccessibleKeyMIDINoteNumber=36\n"
         "NumberOfAccessibleKeys=2\nNumberOfStops=1\nStop001=1\nNumberOfCouplers=1\nCoupler001=1\n"
         "[Stop001]\nName=Montre 8\nNumberOfLogicalPipes=2\nNumberOfAccessiblePipes=2\n"
         "FirstAccessiblePipeLogicalKeyNumber=1\nWindchestGroup=1\nPipe001=P\\036.wav\nPipe002=P\\037.wav\n" + shown +
         "[Coupler001]\nName=G.O.\nUnisonOff=Y\nDefaultToEngaged=Y\nDisplayInInvertedState=Y\n" + shown;
}

std::string element(const std::string& sec, const std::string& what, int x, const std::string& more = {}) {
  return "[" + sec + "]\nType=" + what + "\nManual=1\n" + what + "=1\nPositionX=" + std::to_string(x) +
         "\nPositionY=10\n" + kPictures + more;
}

// Panel000 is the main console, Panel001 the simple screen.
std::string newerFormat() {
  return "[Organ]\nChurchName=Newer\nHasPedals=N\nNumberOfManuals=1\nNumberOfWindchestGroups=1\nNumberOfPanels=1\n"
         "[Panel000]\nName=Main\nHasPedals=N\nNumberOfGUIElements=2\n" +
         element("Panel000Element001", "Coupler", 10) + element("Panel000Element002", "Stop", 40) +
         "[Panel001]\nName=Simple screen\nHasPedals=N\nNumberOfGUIElements=2\n" +
         element("Panel001Element001", "Coupler", 10) +
         element("Panel001Element002", "Stop", 40, "DisplayInInvertedState=Y\n") + sound({});
}

// The main console from the controls' own sections, the panel from its own.
std::string olderFormat() {
  const std::string shown = std::string("Displayed=Y\nPositionX=10\nPositionY=10\n") + kPictures;
  const std::string pictures = kPictures;
  return "[Organ]\nChurchName=Older\nHasPedals=N\nNumberOfManuals=1\nNumberOfWindchestGroups=1\nNumberOfPanels=1\n"
         "[Panel001]\nName=Simple screen\nHasPedals=N\nNumberOfManuals=0\nNumberOfCouplers=1\nCoupler001Manual=1\n"
         "Coupler001=1\nNumberOfStops=1\nStop001Manual=1\nStop001=1\n"
         "[Panel001Coupler001]\nPositionX=10\nPositionY=10\n" + pictures +
         "[Panel001Stop001]\nPositionX=40\nPositionY=10\nDisplayInInvertedState=Y\n" + pictures + sound(shown);
}

// The picture a drawn switch shows while it is on, or while it is off.
std::string picture(const mp::OrganModel& m, const mp::Switch& s, bool on) {
  for (const auto& [pid, page] : m.displayPages)
    for (const auto& inst : page.instances)
      if (inst.instanceId == s.dispInstanceId)
        for (const auto& el : m.imageSets.at(inst.imageSetId).elements)
          if (el.index == (on ? s.dispIndexEngaged : s.dispIndexDisengaged)) return el.bitmapFile;
  return {};
}

class GrandOrgueInvertedControlTest final : public mp::test::Test {
public:
  GrandOrgueInvertedControlTest() : Test("functional.grandorgue.inverted-control", Category::Functional) {}
  void run() override {
    for (const bool newer : {false, true}) {
      const std::string which = newer ? "newer format: " : "older format: ";
      const auto rep = mp::convertGrandOrgueText(newer ? newerFormat() : olderFormat());
      MP_CHECK(rep.ok, which + "the definition converts: " + rep.error);
      mp::OdfLoader loader;
      mp::OrganModel m;
      mp::OdfDiagnostics diag;
      mp::OdfLoader::Options options;
      MP_CHECK(loader.loadFromXmlString(rep.xml, "inverted.organ", options, m, diag), which + "it loads");
      int pedals = 0, knobs = 0;
      for (const auto& [id, s] : m.switches) {
        if (s.dispInstanceId == 0) continue;
        const std::string on = picture(m, s, true), off = picture(m, s, false);
        if (on.find("up") != std::string::npos && off.find("down") != std::string::npos) ++pedals;
        if (on.find("down") != std::string::npos && off.find("up") != std::string::npos) ++knobs;
      }
      MP_CHECK(pedals == 2, which + "both panels show the pedal down while the unison plays, got " + std::to_string(pedals));
      MP_CHECK(knobs == 2, which + "both panels show the stop as it is, got " + std::to_string(knobs));
      int own = 0;
      for (const auto& k : m.keyActions)
        if (k.conditionSwitchId != 0 && !k.conditionWhenEngaged && m.switches.at(k.conditionSwitchId).defaultEngaged) ++own;
      MP_CHECK(own == 1, which + "the manual waits for the pedal from the start");
    }
  }
};
GrandOrgueInvertedControlTest g_goInvertedControl;

}  // namespace
