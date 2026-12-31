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
    MP_CHECK(!on.empty() && on.front().binding.targetId == 10 && on.front().binding.source.number == 11,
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
    MP_CHECK(placed.size() == 1 && mp::MidiMap::controlValue(placed.front().binding, 12) == 0 &&
                 mp::MidiMap::controlValue(placed.front().binding, 118) == 127,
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

// Which pedal moves which box on one organ (#1887). Landau's third box had the
// first pedal learned for it, and that pedal went on moving the first box too.
class PedalBoxesRulesTest final : public mp::test::Test {
public:
  PedalBoxesRulesTest() : Test("unit.midi.pedal-boxes", mp::test::Category::Functional) {}

  // "shoe<pedal", in the order of the shoes.
  static std::string placed(const mp::MidiMap& console, const mp::MidiMap& organ, const mp::PedalChoices& choices = {}) {
    std::string s;
    for (const auto& p : mp::consolePedalsOnOrgan(console, {10, 20, 30}, organ, 90, choices))
      s += (s.empty() ? "" : " ") + std::to_string(p.binding.targetId) + "<" + std::to_string(p.pedal);
    return s;
  }
  static void same(const std::string& got, const std::string& wanted, const std::string& what) {
    MP_CHECK(got == wanted, what + ": " + got + ", expected " + wanted);
  }
  static mp::MidiMap mapped(mp::Id target, int cc, mp::MidiTargetKind kind = mp::MidiTargetKind::ContinuousControl) {
    mp::MidiMap m;
    auto b = pedal(1, cc);
    b.targetKind = kind;
    b.targetId = target;
    m.bind(b);
    return m;
  }

  void run() override {
    mp::MidiMap console;
    for (int n = 1; n <= 3; ++n) console.bind(pedal(n, 10 + n));
    console.bind(pedal(mp::kConsoleCrescendo, 50));
    same(placed(console, {}), "10<1 20<2 30<3 90<100", "by order");
    same(placed(console, mapped(30, 11)), "20<2 90<100", "the first pedal learned for the third box moves that one alone");
    same(placed(console, mapped(77, 12)), "10<1 30<3 90<100", "nor does one the organ uses for another control");
    same(placed(console, mapped(5, 12, mp::MidiTargetKind::Switch)), "10<1 30<3 90<100", "or for a stop");
    same(placed(console, mapped(0, 12, mp::MidiTargetKind::Panic)), "10<1 20<2 30<3 90<100",
         "a button of the console is not the organ's");

    same(placed(console, {}, {{30, 1}}), "20<2 30<1 90<100", "a pedal chosen for one box leaves the one it had by order");
    same(placed(console, {}, {{10, 2}, {20, 1}}), "10<2 20<1 30<3 90<100", "two pedals change places");
    same(placed(console, {}, {{10, 1}, {20, 1}}), "10<1 20<1 30<3 90<100", "one pedal chosen for two boxes moves both");
    same(placed(console, {}, {{20, 0}}), "10<1 30<3 90<100", "none");
    same(placed(console, {}, {{90, 0}}), "10<1 20<2 30<3", "nor the crescendo");
    same(placed(console, {}, {{10, 4}}), "20<2 30<3 90<100", "a pedal not learned yet moves nothing");
    same(placed(console, mapped(10, 7), {{10, 2}}), "20<2 30<3 90<100", "what the organ maps itself comes first");

    // The maps number their devices apart; "any device" is every one.
    mp::MidiMap desk, organ;
    organ.devices().idFor("Pads", "");
    auto b = pedal(1, 11);
    b.source.deviceId = desk.devices().idFor("Swell shoes", "");
    desk.bind(b);
    b.targetId = 30;
    b.source.deviceId = organ.devices().idFor("Swell shoes", "");
    organ.bind(b);
    same(placed(desk, organ), "", "the same pedal, under another number");
    same(placed(desk, mapped(30, 11)), "", "and on any device");
    mp::MidiMap other;
    b.source.deviceId = other.devices().idFor("Pads", "");
    other.bind(b);
    same(placed(desk, other), "10<1", "the same controller of another device is another pedal");
  }
};
static PedalBoxesRulesTest g_pedalBoxesRules;

}  // namespace
