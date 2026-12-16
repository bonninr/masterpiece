// A manual that plays two divisions (#1523): Caen's Hauptwerk definition gives
// each keyboard a second division, the fonds on the first hint and the anches
// on the second. The player sees one manual, so its divisionals take both.
#include "MpTest.h"

#include "../src/mp_control/PlayerCombinations.h"

#include <algorithm>
#include <string>

namespace {

using mp::test::Category;

class PlayerSplitDivisionsTest final : public mp::test::Test {
public:
  PlayerSplitDivisionsTest() : Test("functional.control.player-split-divisions", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    m.keyboards[1].keyboardId = 1;
    m.keyboards[1].primaryDivisionHint = 1;
    m.keyboards[2].keyboardId = 2;
    m.keyboards[2].primaryDivisionHint = 3;
    const auto addDivision = [&](mp::Id id, const char* name, int manual, std::vector<mp::Id> keyboards) {
      m.divisions[id].divisionId = id;
      m.divisions[id].name = name;
      m.divisions[id].manualNumber = manual;
      m.divisions[id].keyboardIds = std::move(keyboards);
    };
    addDivision(1, "Pedal", 0, {1});
    addDivision(2, "PedalAnches", 0, {1});
    addDivision(3, "GrandOrgue", 1, {2});
    addDivision(4, "GrandOrgueAnches", 1, {2});
    // Control cases: no keyboard, and two keyboards.
    addDivision(5, "Echo", 2, {});
    addDivision(6, "Shared", 3, {1, 2});

    const auto addStop = [&](mp::Id id, const char* name, mp::Id division) {
      mp::Switch sw;
      sw.switchId = 1000 + id;
      sw.name = name;
      sw.clickable = true;
      m.switches[sw.switchId] = sw;
      m.stops[id].stopId = id;
      m.stops[id].name = name;
      m.stops[id].divisionId = division;
      m.stops[id].controllingSwitchId = sw.switchId;
    };
    addStop(10, "Montre 8", 3);
    addStop(11, "Trompette 8", 4);
    addStop(12, "Soubasse 16", 1);
    addStop(13, "Bombarde 16", 2);
    addStop(14, "Flute 4", 5);
    addStop(15, "Cornet", 6);

    const auto elements = mp::PlayerCombinations::collect(m, nullptr);
    const auto divisionOf = [&](mp::Id stop) -> mp::Id {
      const auto it = std::find_if(elements.begin(), elements.end(), [&](const auto& e) {
        return e.kind == mp::PlayerCombinations::ElementKind::Stop && e.id == stop;
      });
      return it == elements.end() ? -1 : it->divisionId;
    };
    MP_CHECK(divisionOf(10) == 3, "the fonds stay in their division");
    MP_CHECK(divisionOf(11) == 3, "the anches join the manual's division");
    MP_CHECK(divisionOf(12) == 1, "the pedal fonds stay in their division");
    MP_CHECK(divisionOf(13) == 1, "the pedal anches join the pedal");
    MP_CHECK(divisionOf(14) == 5, "a division without a keyboard keeps its own id");
    MP_CHECK(divisionOf(15) == 6, "a division on two keyboards keeps its own id");

    const auto divisions = mp::PlayerCombinations::divisionsOf(m, elements);
    const auto has = [&](mp::Id id) {
      return std::any_of(divisions.begin(), divisions.end(), [&](const auto& d) { return d.divisionId == id; });
    };
    MP_CHECK(has(1) && has(3), "the pedal and the grand orgue have divisionals");
    MP_CHECK(!has(2) && !has(4), "the anches have none of their own");
    MP_CHECK(divisions.size() == 4, "two manuals plus the two control divisions");

    mp::PlayerCombinations pc;
    pc.reset(elements, divisions);
    const auto drawn = [](const mp::PlayerCombinations::Element&) { return true; };
    MP_CHECK(pc.captureDivisional(3, 1, drawn), "divisional 1 of the grand orgue stores");
    std::vector<mp::PlayerCombinations::Change> out;
    pc.recallDivisional(3, 1, out);
    const auto recalled = [&](mp::Id stop) {
      return std::any_of(out.begin(), out.end(), [&](const auto& c) {
        return c.kind == mp::PlayerCombinations::ElementKind::Stop && c.id == stop && c.engage;
      });
    };
    MP_CHECK(recalled(10) && recalled(11), "it recalls the fonds and the anches");
    MP_CHECK(!recalled(12) && !recalled(13), "and nothing of the pedal");
  }
};
static PlayerSplitDivisionsTest g_playerSplitDivisions;

}  // namespace
