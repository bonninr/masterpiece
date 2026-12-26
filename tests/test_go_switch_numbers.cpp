// Every switch of a converted GrandOrgue set has a number of its own (#1815),
// on an organ of a few panels and on one of many. Each panel here draws the
// manual and the same stop, so each brings a row of keys and a second drawing
// of the stop, and both count their numbers up.
#include "MpTest.h"

#include "../src/mp_core/GrandOrgueImport.h"

#include <cstdio>
#include <pugixml.hpp>
#include <set>
#include <string>

namespace {

using mp::test::Category;

std::string three(int n) {
  char buf[16];
  std::snprintf(buf, sizeof buf, "%03d", n);
  return buf;
}

std::string organWith(int panels) {
  std::string s =
      "[Organ]\nChurchName=Numbers\nHasPedals=N\nNumberOfManuals=1\nNumberOfWindchestGroups=1\n"
      "NumberOfPanels=" + std::to_string(panels) + "\n"
      "[WindchestGroup001]\nName=Main\n"
      "[Manual001]\nName=Great\nNumberOfLogicalKeys=12\nFirstAccessibleKeyMIDINoteNumber=36\n"
      "NumberOfAccessibleKeys=12\nNumberOfStops=1\nStop001=1\n"
      "[Stop001]\nName=Principal 8\nNumberOfLogicalPipes=1\nNumberOfAccessiblePipes=1\n"
      "FirstAccessiblePipeLogicalKeyNumber=1\nWindchestGroup=1\nPipe001=P\\036.wav\n"
      "[Panel000]\nNumberOfGUIElements=0\n";
  for (int p = 1; p <= panels; ++p) {
    const std::string name = "Panel" + three(p);
    s += "[" + name + "]\nName=Side " + std::to_string(p) + "\nHasPedals=N\nNumberOfGUIElements=2\n"
         "[" + name + "Element001]\nType=Manual\nManual=1\n"
         "[" + name + "Element002]\nType=Stop\nManual=1\nStop=1\n";
  }
  return s;
}

class GrandOrgueSwitchNumbersTest final : public mp::test::Test {
public:
  GrandOrgueSwitchNumbersTest() : Test("functional.grandorgue.switch-numbers", Category::Functional) {}
  void run() override {
    for (const int panels : {2, 9, 12, 25}) {
      const std::string of = " with " + std::to_string(panels) + " panels";
      const auto rep = mp::convertGrandOrgueText(organWith(panels));
      MP_CHECK(rep.ok, "the set converts" + of + ": " + rep.error);
      pugi::xml_document doc;
      MP_CHECK(static_cast<bool>(doc.load_string(rep.xml.c_str())), "its definition reads back" + of);
      std::set<int> numbers, keys;
      int switches = 0, keyRows = 0, second = 0, taken = 0, highest = 0;
      for (const auto& found : doc.select_nodes("//Switch[SwitchID]")) {
        const int id = found.node().child("SwitchID").text().as_int();
        ++switches;
        if (!numbers.insert(id).second) ++taken;
        highest = id > highest ? id : highest;
      }
      for (const auto& found : doc.select_nodes("//KeyboardKey[SwitchID]")) {
        ++keyRows;
        keys.insert(found.node().child("SwitchID").text().as_int());
      }
      int keyIsStop = 0;
      for (const auto& found : doc.select_nodes("//Switch[SwitchID]")) {
        const std::string name = found.node().child("Name").text().get();
        if (name.rfind("__mirror of", 0) != 0) continue;
        ++second;
        if (keys.count(found.node().child("SwitchID").text().as_int()) != 0) ++keyIsStop;
      }
      MP_CHECK(switches > 0 && taken == 0,
               "no two switches share a number" + of + ", got " + std::to_string(taken) + " taken twice");
      MP_CHECK(keyRows == 12 * panels, "every panel has its keys" + of + ", got " + std::to_string(keyRows));
      MP_CHECK(second == panels - 1, "every further panel draws the stop" + of + ", got " + std::to_string(second));
      MP_CHECK(keyIsStop == 0, "no drawing of the stop is taken for a key" + of);
      // The couplers Masterpiece adds count from the next 100000.
      MP_CHECK(highest < 100000, "the numbers stay below 100000" + of + ", got " + std::to_string(highest));
    }
  }
};
static GrandOrgueSwitchNumbersTest g_grandOrgueSwitchNumbers;

}  // namespace
