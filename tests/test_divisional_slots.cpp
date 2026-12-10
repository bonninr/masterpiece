// The place of a division's piston on the console (#1558): by manual, and
// within a manual by the order of the window's rows, so the divisional pistons
// learned on one organ reach the row of the same manual on the next. An organ
// that splits a manual over a played and an unplayed division, or plays two
// divisions from one manual, gets each row its own piston.
#include "MpTest.h"

#include "../src/mp_control/PlayerCombinations.h"

#include <set>

namespace {

using mp::test::Category;

void division(mp::OrganModel& m, mp::Id id, const char* name) {
  m.divisions[id].divisionId = id;
  m.divisions[id].name = name;
}

void keyboard(mp::OrganModel& m, mp::Id id, int code, mp::Id hint, mp::Id second = 0) {
  m.keyboards[id].keyboardId = id;
  m.keyboards[id].assignmentCode = code;
  m.keyboards[id].primaryDivisionHint = hint;
  m.divisions[hint].keyboardIds.push_back(id);
  if (second != 0) m.divisions[second].keyboardIds.push_back(id);
}

void stop(mp::OrganModel& m, mp::Id id, mp::Id div) {
  m.stops[id].stopId = id;
  m.stops[id].divisionId = div;
  m.stops[id].name = "Stop " + std::to_string(id);
}

class DivisionalSlotsTest final : public mp::test::Test {
public:
  DivisionalSlotsTest() : Test("functional.control.divisional-slots-by-manual", Category::Functional) {}
  void run() override {
    // Organ A: the pedal and manuals I, II, III, one division each.
    mp::OrganModel a;
    for (int i = 0; i < 4; ++i) {
      const mp::Id d = 10 + i * 10;
      division(a, d, "A");
      keyboard(a, i + 1, i + 1, d);
      stop(a, 100 + i, d);
    }
    // Organ B: manual II is split over division 21 (unplayed, lower number)
    // and division 22 (played); manual III plays two divisions, 33 and 34.
    mp::OrganModel b;
    division(b, 10, "Pedal");
    division(b, 11, "Great");
    division(b, 21, "Aux");
    division(b, 22, "Swell");
    division(b, 33, "Choir");
    division(b, 34, "Echo III");
    keyboard(b, 1, 1, 10);
    keyboard(b, 2, 2, 11);
    keyboard(b, 3, 3, 22, 21);
    keyboard(b, 4, 4, 33);
    for (mp::Id d : {10, 11, 21, 22, 33, 34}) stop(b, 200 + d, d);

    const auto rowsA = mp::PlayerCombinations::divisionsOf(a, mp::PlayerCombinations::collect(a, nullptr));
    const auto rowsB = mp::PlayerCombinations::divisionsOf(b, mp::PlayerCombinations::collect(b, nullptr));
    MP_CHECK(rowsA.size() == 4, "organ A has four rows");
    MP_CHECK(rowsB.size() == 5, "organ B has five rows: the unplayed division has none, got " + std::to_string(rowsB.size()));

    std::set<int> seen;
    for (const auto& r : rowsB) {
      const int slot = mp::PlayerCombinations::manualSlot(b, rowsB, r.divisionId);
      MP_CHECK(slot >= 0, "row " + std::to_string(r.divisionId) + " has a slot");
      MP_CHECK(seen.insert(slot).second, "no two rows share slot " + std::to_string(slot));
      MP_CHECK(mp::PlayerCombinations::divisionAtSlot(b, rowsB, slot) == r.divisionId,
               "slot " + std::to_string(slot) + " leads back to row " + std::to_string(r.divisionId));
    }
    MP_CHECK(mp::PlayerCombinations::manualSlot(b, rowsB, 21) < 0, "the unplayed division has no slot");

    // Each manual of A reaches the row of the same manual in B.
    const mp::Id expected[4] = {10, 11, 22, 33};
    for (int i = 0; i < 4; ++i) {
      const int slot = mp::PlayerCombinations::manualSlot(a, rowsA, 10 + i * 10);
      MP_CHECK(slot == i, "organ A's manual " + std::to_string(i) + " keeps its own number as slot");
      MP_CHECK(mp::PlayerCombinations::divisionAtSlot(b, rowsB, slot) == expected[i],
               "manual " + std::to_string(i) + " reaches division " + std::to_string(expected[i]) + " on organ B");
    }
    MP_CHECK(mp::PlayerCombinations::divisionAtSlot(b, rowsB, 1003) == 34,
             "the second row of manual III is its own slot");
    MP_CHECK(mp::PlayerCombinations::divisionAtSlot(a, rowsA, 1003) == 0, "organ A has no second row there");
  }
};
static DivisionalSlotsTest g_divisionalSlots;

}  // namespace
