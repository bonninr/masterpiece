// The divisionals keep one bank at every level of the generals (#1655): a
// level button changes neither their registrations nor their lamps.
#include "MpTest.h"

#include "../src/mp_control/PlayerCombinations.h"

#include <algorithm>
#include <set>
#include <string>

namespace {

using mp::test::Category;
using PC = mp::PlayerCombinations;

class DivisionalLevelsTest final : public mp::test::Test {
public:
  DivisionalLevelsTest() : Test("functional.control.divisional-levels", Category::Functional) {}
  void run() override {
    std::vector<PC::Element> elements;
    auto stop = [&](mp::Id id, mp::Id division) {
      PC::Element e;
      e.id = id;
      e.divisionId = division;
      elements.push_back(e);
    };
    stop(100, 1);
    stop(101, 1);
    stop(102, 3);
    stop(103, 3);
    const std::vector<PC::Division> divisions = {{1, "Pedal"}, {3, "Great"}};

    int levelSize = 8;
    std::set<mp::Id> drawn;
    const PC::Reader read = [&](const PC::Element& e) { return drawn.count(e.id) != 0; };
    auto make = [&](PC& pc) {
      pc.reset(elements, divisions);
      pc.setLevelSource([&levelSize] { return levelSize; });
    };
    std::vector<PC::Change> out;
    auto engaged = [&](mp::Id id) {
      return std::any_of(out.begin(), out.end(), [&](const auto& c) { return c.id == id && c.engage; });
    };
    auto goTo = [&](PC& pc, int frame) {
      out.clear();
      return pc.gotoFrame(frame, false, read, out);
    };

    PC pc;
    make(pc);
    MP_CHECK(pc.generalLevel() == 1, "no frame chosen: level 1");
    drawn = {100};
    MP_CHECK(pc.captureDivisional(1, 2, read), "Pedal divisional 2 captures");
    drawn = {102};
    MP_CHECK(pc.captureDivisional(3, 2, read), "Great divisional 2 captures");
    pc.setDivisionalName(3, 2, "Cornet");

    // Another level of generals leaves the divisionals as they are.
    MP_CHECK(goTo(pc, 9) && pc.generalLevel() == 2, "frame 9 of levels of eight is level 2");
    MP_CHECK(pc.divisionalSet(3, 2) && pc.divisionalName(3, 2) == "Cornet", "the divisional is there at level 2");
    out.clear();
    pc.recallDivisional(3, 2, out);
    MP_CHECK(engaged(102), "and recalls its stops");
    out.clear();
    pc.recallDivisional(1, 2, out);
    MP_CHECK(engaged(100), "the Pedal's too");

    // A level button alone chooses the level: the divisional's lamp stays lit.
    out.clear();
    pc.recallDivisional(3, 2, out);
    pc.lightDivisional(3, 2);
    MP_CHECK(pc.litDivisional(3) == 2, "the divisional is lit");
    MP_CHECK(pc.chooseLevel(17) && pc.generalLevel() == 3 && !pc.frameRecalled(), "level 3, no general of it yet");
    MP_CHECK(pc.litDivisional(3) == 2, "the lamp stays on a level change");

    // Stored at another level, it is the one divisional of every level.
    drawn = {103};
    MP_CHECK(pc.captureDivisional(3, 2, read), "captures at level 3");
    MP_CHECK(goTo(pc, 1), "back to level 1");
    out.clear();
    pc.recallDivisional(3, 2, out);
    MP_CHECK(engaged(103) && !engaged(102), "level 1 recalls what level 3 stored");

    // Banks of higher levels in a file stay in it, unused.
    const std::string text =
        "counts 10 5\ndivisional 3 2 s102\ndivisionallevel 3 2 2 s103\n"
        "divisionalname 3 2 Cornet\ndivisionallevelname 3 2 2 Mixture\n";
    PC again;
    make(again);
    MP_CHECK(again.fromText(text), "a file with a second level reads");
    goTo(again, 9);
    out.clear();
    again.recallDivisional(3, 2, out);
    MP_CHECK(engaged(102) && !engaged(103) && again.divisionalName(3, 2) == "Cornet", "level 1's bank at every level");
    MP_CHECK(again.toText() == text, "and the file is written the same: " + again.toText());

    // The sequencer alone: the same bank, and no lines of levels.
    PC off;
    make(off);
    levelSize = 0;
    drawn = {102};
    off.captureDivisional(3, 2, read);
    goTo(off, 9);
    MP_CHECK(off.generalLevel() == 1 && off.divisionalSet(3, 2), "levels off: one bank");
    MP_CHECK(off.toText() == "counts 10 5\ndivisional 3 2 s102\n", "levels off: one line");

    // Their own level (#1640): the generals' level leaves it alone, and its
    // own up and down move it.
    levelSize = 8;
    PC own;
    make(own);
    own.setOwnDivisionalLevels(true);
    MP_CHECK(own.memoryLevel() == 1 && own.ownDivisionalLevel() == 1, "own levels start at 1");
    drawn = {102};
    MP_CHECK(own.captureDivisional(3, 2, read), "Great divisional 2 captures at own level 1");
    MP_CHECK(goTo(own, 17) && own.generalLevel() == 3 && own.memoryLevel() == 1,
             "the generals at level 3 leave the divisionals at level 1");
    // A frame sets the whole console, so it puts every divisional lamp out.
    MP_CHECK(own.litDivisional(3) == 0 && own.divisionalSet(3, 2), "the lamp is out, the piston still stored");
    MP_CHECK(own.stepOwnDivisionalLevel(1) && own.memoryLevel() == 2, "up: level 2");
    MP_CHECK(own.litDivisional(3) == 0 && !own.divisionalSet(3, 2), "level 2: no lamp, nothing stored");
    drawn = {103};
    MP_CHECK(own.captureDivisional(3, 2, read), "Great divisional 2 captures at own level 2");
    MP_CHECK(goTo(own, 1) && own.memoryLevel() == 2, "the generals back at level 1: still level 2");
    out.clear();
    own.recallDivisional(3, 2, out);
    MP_CHECK(engaged(103) && !engaged(102), "level 2 recalls its own stops");
    MP_CHECK(own.stepOwnDivisionalLevel(-1) && own.memoryLevel() == 1, "down: level 1");
    out.clear();
    own.recallDivisional(3, 2, out);
    MP_CHECK(engaged(102) && !engaged(103), "level 1 recalls its own stops");
    MP_CHECK(!own.stepOwnDivisionalLevel(-1) && own.memoryLevel() == 1, "no level below 1");
    for (int i = 1; i < PC::kMaxLevels; ++i) own.stepOwnDivisionalLevel(1);
    MP_CHECK(!own.stepOwnDivisionalLevel(1) && own.memoryLevel() == PC::kMaxLevels, "none above the last");
    own.setOwnDivisionalLevels(false);
    MP_CHECK(own.memoryLevel() == 1, "off: the divisionals use the one bank again");
    own.setOwnDivisionalLevels(true);
    make(own);
    MP_CHECK(own.ownDivisionalLevels() && own.memoryLevel() == 1, "a reset keeps the setting and starts at level 1");
  }
};
static DivisionalLevelsTest g_divisionalLevels;

} // namespace
