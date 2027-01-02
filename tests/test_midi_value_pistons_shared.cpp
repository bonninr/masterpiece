// Value pistons on several divisions (#1558): the divisional piston 1 of two
// divisions bound to one controller and one value is one console button for
// both, as a piston on a plain message is (#637). The message presses both,
// and giving one of them another value leaves the other where it was.
#include "MpTest.h"

#include "../src/mp_control/MidiMap.h"

#include <algorithm>

using mp::test::Category;

class MidiValuePistonsSharedTest final : public mp::test::Test {
public:
  MidiValuePistonsSharedTest() : Test("functional.midi.value-pistons-shared", Category::Functional) {}

  static mp::MidiBinding piston(mp::Id division, int n, int value) {
    mp::MidiBinding b;
    b.source = {mp::MidiSourceKind::ControlChange, 1, 20};
    b.targetKind = mp::MidiTargetKind::PlayerDivisional;
    b.targetId = mp::playerDivisionalTarget(division, n);
    b.exactValues = true;
    b.lowValue = 0;
    b.highValue = value;
    return b;
  }

  void run() override {
    mp::MidiMap map;
    const mp::MidiSource cc20{mp::MidiSourceKind::ControlChange, 1, 20};
    map.bind(piston(3, 1, 1));
    map.bind(piston(4, 1, 1));
    map.bind(piston(3, 2, 2));
    map.bind(piston(4, 2, 2));

    auto targets = [&](int value) {
      std::vector<mp::Id> ids;
      const auto a = map.actionFor(cc20, value);
      if (!a.valid()) return ids;
      ids.push_back(a.targetId);
      if (a.alsoDrives)
        for (const auto& b : *a.alsoDrives) ids.push_back(b.targetId);
      std::sort(ids.begin(), ids.end());
      return ids;
    };
    const auto both1 = std::vector<mp::Id>{mp::playerDivisionalTarget(3, 1), mp::playerDivisionalTarget(4, 1)};
    const auto both2 = std::vector<mp::Id>{mp::playerDivisionalTarget(3, 2), mp::playerDivisionalTarget(4, 2)};
    MP_CHECK(targets(1) == both1, "value 1 presses piston 1 of both divisions");
    MP_CHECK(targets(2) == both2, "value 2 presses piston 2 of both divisions");
    MP_CHECK(targets(3).empty(), "another value presses nothing");

    // The second division's piston moves to value 5: the first keeps value 1.
    map.bind(piston(4, 1, 5));
    MP_CHECK(targets(1) == std::vector<mp::Id>{mp::playerDivisionalTarget(3, 1)},
             "the first division keeps value 1 alone");
    MP_CHECK(targets(5) == std::vector<mp::Id>{mp::playerDivisionalTarget(4, 1)}, "the second answers value 5");
    MP_CHECK(targets(2) == both2, "the other pistons are untouched");

    mp::MidiMap back;
    back.fromText(map.toText());
    const auto a = back.actionFor(cc20, 2);
    MP_CHECK(a.valid() && a.alsoDrives != nullptr && a.alsoDrives->size() == 1, "the sharing survives saving");
  }
};
static MidiValuePistonsSharedTest g_midiValuePistonsShared;
