// Memory levels of the divisionals (#1553): the level the generals' level
// buttons select also selects the bank of divisionals, so each piston of each
// division holds one registration per level. Level 1 is the bank every file
// already holds.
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
    MP_CHECK(pc.memoryLevel() == 1, "no frame chosen: level 1");
    drawn = {100};
    MP_CHECK(pc.captureDivisional(1, 2, read), "Pedal divisional 2 captures at level 1");
    drawn = {102};
    MP_CHECK(pc.captureDivisional(3, 2, read), "Great divisional 2 captures at level 1");
    MP_CHECK(pc.litDivisional(3) == 2, "and lights");

    MP_CHECK(goTo(pc, 9) && pc.memoryLevel() == 2, "frame 9 of levels of eight is level 2");
    MP_CHECK(pc.litDivisional(3) == 0, "a level change puts the divisional lamps out");
    MP_CHECK(!pc.divisionalSet(3, 2), "level 2 starts with no divisional 2");
    drawn = {103};
    MP_CHECK(pc.captureDivisional(3, 2, read), "Great divisional 2 captures at level 2");
    MP_CHECK(pc.litDivisional(3) == 2 && pc.lastDivisional() == 2, "and lights at level 2");
    out.clear();
    pc.recallDivisional(3, 2, out);
    MP_CHECK(engaged(103) && !engaged(102), "level 2 recalls its own stops");
    MP_CHECK(!pc.divisionalSet(1, 2), "the Pedal's divisional 2 of level 2 is untouched");
    MP_CHECK(!pc.captureDivisional(3, 6, read), "a piston beyond the count shown does not exist at any level");

    MP_CHECK(goTo(pc, 1) && pc.memoryLevel() == 1, "back to level 1");
    MP_CHECK(pc.litDivisional(3) == 0 && pc.lastDivisional() == 0, "no divisional lit after the move");
    out.clear();
    pc.recallDivisional(3, 2, out);
    MP_CHECK(engaged(102) && !engaged(103), "level 1 recalls its own stops");
    out.clear();
    pc.recallDivisional(1, 2, out);
    MP_CHECK(engaged(100) && !engaged(102), "the Pedal's level-1 divisional is as it was");

    // Clearing touches the level shown only.
    goTo(pc, 9);
    pc.setDivisionalName(3, 2, "Mixture");
    pc.clearDivisional(3, 2);
    MP_CHECK(!pc.divisionalSet(3, 2) && pc.divisionalName(3, 2).empty(), "level 2's piston is cleared");
    goTo(pc, 1);
    MP_CHECK(pc.divisionalSet(3, 2), "level 1's piston stays");

    // Save and load: both levels come back, names too.
    goTo(pc, 9);
    drawn = {103};
    pc.captureDivisional(3, 2, read);
    pc.setDivisionalName(3, 2, "Mixture");
    goTo(pc, 1);
    pc.setDivisionalName(3, 2, "Cornet");
    const std::string text = pc.toText();
    PC again;
    make(again);
    MP_CHECK(again.fromText(text), "the file reads");
    out.clear();
    again.recallDivisional(3, 2, out);
    MP_CHECK(engaged(102) && !engaged(103) && again.divisionalName(3, 2) == "Cornet", "level 1 comes back");
    goTo(again, 9);
    out.clear();
    again.recallDivisional(3, 2, out);
    MP_CHECK(engaged(103) && !engaged(102) && again.divisionalName(3, 2) == "Mixture", "level 2 comes back");
    MP_CHECK(again.toText() == text, "and writes the same file");

    // Levels off: one bank, and the file as it was written before levels.
    PC off;
    make(off);
    levelSize = 0;
    drawn = {102};
    off.captureDivisional(3, 2, read);
    off.setDivisionalName(3, 2, "Cornet");
    goTo(off, 9);
    MP_CHECK(off.memoryLevel() == 1 && off.divisionalSet(3, 2), "levels off: the frame does not change the bank");
    MP_CHECK(off.toText() == "counts 10 5\ndivisional 3 2 s102\ndivisionalname 3 2 Cornet\n",
             "levels off: the file is the one written before levels");

    // A file written before levels loads into level 1.
    levelSize = 8;
    PC old;
    make(old);
    MP_CHECK(old.fromText("counts 10 5\ndivisional 3 2 s102\ndivisionalname 3 2 Cornet\n"),
             "a file from before reads");
    MP_CHECK(old.divisionalSet(3, 2) && old.divisionalName(3, 2) == "Cornet", "it is level 1");
    goTo(old, 9);
    MP_CHECK(!old.divisionalSet(3, 2) && old.divisionalName(3, 2).empty(), "and level 2 is empty");

    // Frames past the last level share its bank: levels of one frame reach
    // frame 41 and beyond, and their divisionals still store and recall.
    levelSize = 1;
    PC deep;
    make(deep);
    MP_CHECK(goTo(deep, PC::kMaxLevels + 5) && deep.memoryLevel() == PC::kMaxLevels,
             "a frame past the last level works at the last level");
    drawn = {103};
    MP_CHECK(deep.captureDivisional(3, 2, read), "a divisional captures there");
    out.clear();
    deep.recallDivisional(3, 2, out);
    MP_CHECK(engaged(103), "and recalls");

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
    MP_CHECK(own.memoryLevel() == own.generalLevel(), "off: the divisionals follow the generals again");
    own.setOwnDivisionalLevels(true);
    make(own);
    MP_CHECK(own.ownDivisionalLevels() && own.memoryLevel() == 1, "a reset keeps the setting and starts at level 1");
  }
};
static DivisionalLevelsTest g_divisionalLevels;

} // namespace
