// The console's expression pedals, learned once for every organ (#1389): the
// organ's swell shoes in the order of their boxes, pedal n on the n-th, and a
// shoe the organ maps itself keeps its own.
#include "MpTest.h"
#include "../src/mp_control/ConsolePedals.h"

#include <string>

namespace {

mp::MidiBinding pedal(int n, int cc) {
  mp::MidiBinding b;
  b.source.kind = mp::MidiSourceKind::ControlChange;
  b.source.channel = 1;
  b.source.number = cc;
  b.targetKind = mp::MidiTargetKind::ContinuousControl;
  b.targetId = mp::consolePedalTarget(n);
  return b;
}

class ConsolePedalsTest final : public mp::test::Test {
public:
  ConsolePedalsTest() : Test("unit.midi.console-pedals", mp::test::Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    // Boxes 3, 1, 2, read in any order; box 4 shares box 2's shoe, box 5 has none.
    m.enclosures[3].continuousControlId = 30;
    m.enclosures[1].continuousControlId = 10;
    m.enclosures[2].continuousControlId = 20;
    m.enclosures[4].continuousControlId = 20;
    m.enclosures[5].continuousControlId = 0;
    const auto shoes = mp::expressionShoes(m);
    MP_CHECK((shoes == std::vector<mp::Id>{10, 20, 30}), "the shoes in the order of their boxes, each once");

    mp::MidiMap console;
    console.bind(pedal(1, 11));
    console.bind(pedal(2, 12));
    console.bind(pedal(4, 14));  // past this organ's shoes
    int named = 0;
    for (const auto& b : console.bindings())
      if (b.source.number == 11) named = mp::consolePedalOf(b);
    MP_CHECK(named == 1, "the console names pedal 1");

    mp::MidiMap organ;
    auto own = pedal(1, 7);
    own.targetId = 20;  // this organ maps its second box itself
    organ.bind(own);
    const auto on = mp::consolePedalsOnOrgan(console, shoes, organ);
    MP_CHECK(on.size() == 1, "one pedal placed: " + std::to_string(on.size()));
    MP_CHECK(!on.empty() && on.front().targetId == 10 && on.front().source.number == 11,
             "pedal 1 on the first box's shoe");

    const auto none = mp::consolePedalsOnOrgan(console, {}, mp::MidiMap{});
    MP_CHECK(none.empty(), "an organ without a swell box takes no pedal");
  }
};
static ConsolePedalsTest g_consolePedals;

}  // namespace
