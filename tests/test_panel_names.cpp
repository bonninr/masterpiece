// Stop names on a generated panel (#1012): a division's prefix goes with every
// space after it, and a half stop's mark stays on the footage's line.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"

#include "../src/mp_ui/Panels.h"

#include <string>

namespace {

using mp::test::Category;

class PanelNamesTest final : public mp::test::Test {
public:
  PanelNamesTest() : Test("functional.ui.panel-names", Category::Functional) {}
  void run() override {
    mp::ui::PanelSection sec;
    for (const char* n : {"P  Subbas 16'", "P Octavbas 8'", "P   Posaune 16'", "I / P"}) {
      mp::ui::PanelElement e;
      e.name = n;
      sec.elements.push_back(e);
    }
    mp::ui::dropSharedPrefix(sec);
    MP_CHECK(sec.elements[0].name == "Subbas 16'", "two spaces after the prefix go too: '" + sec.elements[0].name + "'");
    MP_CHECK(sec.elements[1].name == "Octavbas 8'", "one space: '" + sec.elements[1].name + "'");
    MP_CHECK(sec.elements[2].name == "Posaune 16'", "three spaces: '" + sec.elements[2].name + "'");
    MP_CHECK(sec.elements[3].name == "I / P", "a coupler keeps its name: '" + sec.elements[3].name + "'");

    std::string name, foot;
    mp::ui::splitFootage("Gedackt 8' D", name, foot);
    MP_CHECK(name == "Gedackt" && foot == "8' D", "a discant's mark on the footage's line: " + name + " / " + foot);
    mp::ui::splitFootage("Trompete 8' B", name, foot);
    MP_CHECK(name == "Trompete" && foot == "8' B", "a bass half's mark: " + name + " / " + foot);
    mp::ui::splitFootage("Cornet V (Dessus)", name, foot);
    MP_CHECK(name == "Cornet" && foot == "V (Dessus)", "a mark in brackets: " + name + " / " + foot);

    // Moved by the player (Discussion #1860): written with the panel, and
    // what the organ gains later comes after.
    mp::ui::PanelSection great;
    great.key = "d801";
    for (int id : {1, 2, 3, 4}) {
      mp::ui::PanelElement e;
      e.id = id;
      great.elements.push_back(e);
    }
    const auto ids = [](const mp::ui::PanelSection& s) {
      std::string t;
      for (const auto& e : s.elements) t += std::to_string(e.id);
      return t;
    };
    mp::ui::PanelLayout layout;
    auto moved = great;
    MP_CHECK(mp::ui::moveElement(moved, layout, "s4", "s1") && ids(moved) == "4123", "the last to the front: " + ids(moved));
    MP_CHECK(mp::ui::moveElement(moved, layout, "s4", "s2") && ids(moved) == "1243", "and on to the third place: " + ids(moved));
    MP_CHECK(!mp::ui::moveElement(moved, layout, "s4", "s9") && !mp::ui::moveElement(moved, layout, "s4", "s4"), "nowhere to go");
    mp::ui::PanelLayout back;
    back.fromText(layout.toText());
    MP_CHECK(back == layout, "the order is written and read back");
    mp::ui::PanelElement added;
    added.id = 5;
    great.elements.insert(great.elements.begin(), added);
    std::vector<mp::ui::PanelSection> sections{great};
    mp::ui::orderSections(sections, back);
    MP_CHECK(ids(sections[0]) == "12435", "a new stop comes last: " + ids(sections[0]));
  }
};
static PanelNamesTest g_panelNames;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
