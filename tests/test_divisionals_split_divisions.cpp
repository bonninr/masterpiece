// One manual's pipework over two divisions (#1523): Caen's Grand Orgue is
// "GrandOrgue" and "GrandOrgueAnches", both on the first manual, which names
// the first as its division and the second as its second one. The Grand
// Orgue's divisionals cover both, and the window shows one row for it.
#include "MpTest.h"

#include "../src/mp_control/PlayerCombinations.h"

#include <algorithm>

namespace {

using mp::test::Category;

class DivisionalsSplitDivisionsTest final : public mp::test::Test {
public:
  DivisionalsSplitDivisionsTest()
      : Test("functional.control.divisionals-split-divisions", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    const char* names[] = {"", "Pedal", "PedalAnches", "GrandOrgue", "GrandOrgueAnches", "Echo"};
    for (int d = 1; d <= 5; ++d) {
      m.divisions[d].divisionId = d;
      m.divisions[d].name = names[d];
      m.divisions[d].manualNumber = d <= 2 ? 0 : 1;
    }
    // Keyboard 1, the pedal: Pedal first, PedalAnches second. Keyboard 2,
    // the first manual: GrandOrgue first, GrandOrgueAnches second. Echo is
    // second on both manuals' keyboards: a floating division stays itself.
    auto keyboard = [&](mp::Id k, mp::Id first, std::vector<mp::Id> others) {
      m.keyboards[k].keyboardId = k;
      m.keyboards[k].primaryDivisionHint = first;
      m.divisions[first].keyboardIds.push_back(k);
      for (mp::Id d : others) m.divisions[d].keyboardIds.push_back(k);
    };
    keyboard(1, 1, {2, 5});
    keyboard(2, 3, {4, 5});
    auto stop = [&](mp::Id id, mp::Id div, const char* name) {
      m.stops[id].stopId = id;
      m.stops[id].divisionId = div;
      m.stops[id].name = name;
    };
    stop(100, 1, "Soubasse 16");
    stop(101, 2, "Bombarde 16");
    stop(102, 3, "Montre 8");
    stop(103, 4, "Trompette 8");
    stop(104, 5, "Voix celeste 8");

    const auto elements = mp::PlayerCombinations::collect(m, nullptr);
    auto divisionOf = [&](mp::Id stopId) {
      const auto it = std::find_if(elements.begin(), elements.end(),
                                   [&](const auto& e) { return e.id == stopId; });
      return it == elements.end() ? mp::Id(-1) : it->divisionId;
    };
    MP_CHECK(divisionOf(101) == 1, "the pedal reeds belong to the Pedal");
    MP_CHECK(divisionOf(103) == 3, "the Trompette belongs to the Grand Orgue");
    MP_CHECK(divisionOf(102) == 3, "the Montre stays in the Grand Orgue");
    MP_CHECK(divisionOf(104) == 5, "a division on two keyboards stays itself");

    const auto divisions = mp::PlayerCombinations::divisionsOf(m, elements);
    MP_CHECK(divisions.size() == 3, "three rows: Pedal, Grand Orgue, Echo");

    mp::PlayerCombinations pc;
    pc.reset(elements, divisions);
    auto all = [](const mp::PlayerCombinations::Element&) { return true; };
    MP_CHECK(pc.captureDivisional(3, 1, all), "Grand Orgue divisional 1 captures");
    std::vector<mp::PlayerCombinations::Change> out;
    pc.recallDivisional(3, 1, out);
    auto recalls = [&](mp::Id id) {
      return std::any_of(out.begin(), out.end(),
                         [&](const auto& c) { return c.id == id && c.engage; });
    };
    MP_CHECK(recalls(102) && recalls(103), "it recalls the Montre and the Trompette");
    MP_CHECK(!recalls(100) && !recalls(101) && !recalls(104), "and nothing of another division");
  }
};
static DivisionalsSplitDivisionsTest g_divisionalsSplitDivisions;

} // namespace
