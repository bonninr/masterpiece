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

    // A pedal that sends 12 closed and 118 open, set once (#1872).
    auto shorter = pedal(1, 11);
    MP_CHECK(mp::movePedalEnd(shorter, false, 12) && mp::movePedalEnd(shorter, true, 118), "both ends set");
    MP_CHECK((mp::pedalEnds(shorter) == std::pair<int, int>{12, 118}), "closed at 12, open at 118");
    mp::MidiMap ends;
    ends.bind(shorter);
    mp::MidiMap read;
    read.fromText(ends.toText());
    const auto placed = mp::consolePedalsOnOrgan(read, shoes, mp::MidiMap{});
    MP_CHECK(placed.size() == 1 && mp::MidiMap::controlValue(placed.front(), 12) == 0 &&
                 mp::MidiMap::controlValue(placed.front(), 118) == 127,
             "the organ's box closes and opens fully, after a save");
    MP_CHECK(!mp::movePedalEnd(shorter, true, 12), "two ends the same are refused");

    // Wired backwards: closed is 127, where the open end starts.
    auto backwards = pedal(2, 12);
    MP_CHECK(mp::movePedalEnd(backwards, false, 127), "closed at 127 is taken");
    MP_CHECK(mp::MidiMap::controlValue(backwards, 127) == 0 && mp::MidiMap::controlValue(backwards, 0) == 127,
             "and it opens towards 0");
    MP_CHECK(mp::movePedalEnd(backwards, false, 0) && (mp::pedalEnds(backwards) == std::pair<int, int>{0, 127}),
             "closed at 0 puts it right again");
  }
};
static ConsolePedalsTest g_consolePedals;

}  // namespace
