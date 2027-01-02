// The lamps of a console: each shows what its button works for as long as it
// works it, on every console it is learned on, and goes dark with its mapping,
// its organ or a load that comes to none.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "Lamps.h"

#include <map>
#include <string>

namespace {

using mp::OrganNetwork;
using mp::test::Category;
using mp::test::Lamps;
using mp::test::Lit;
using mp::test::onBothNetworks;
using mp::test::SmallOrgan;
using K = mp::MidiTargetKind;
using Source = mp::MidiSourceKind;

mp::MidiBinding on(Source kind, int number, int device = 0, mp::MidiTrigger trigger = mp::MidiTrigger::Toggle) {
  mp::MidiBinding b;
  b.source = {kind, 1, number, device};
  b.trigger = trigger;
  b.latching = trigger == mp::MidiTrigger::Toggle;
  return b;
}
mp::MidiBinding onNote(int number, int device = 0) { return on(Source::Note, number, device); }

mp::MidiSend light(int note, int high) {
  mp::MidiSend s;
  s.kind = Source::Note;
  s.channel = 1;
  s.number = note;
  s.high = high;
  return s;
}

class LampsClearedTest final : public mp::test::Test {
public:
  LampsClearedTest() : Test("functional.midi.lamps.cleared", Category::Functional) {}
  void run() override {
    const SmallOrgan organ("mp-lamps-cleared", 1, 7144);
    onBothNetworks([&](OrganNetwork::Kind network, const std::string& which) {
      Lit h(organ.odf, network);
      auto& p = h.proc;
      // One pad has a light of its own, the other shows the stop it is learned for.
      p.setObjectBindings(K::Switch, 1190, {onNote(40)});
      p.setObjectSends(K::Switch, 1190, {light(40, 21)});
      p.setObjectBindings(K::Switch, 1191, {onNote(41)});
      p.setSwitchEngaged(1190, true);
      p.setSwitchEngaged(1191, true);
      h.run(2);
      MP_CHECK(h.lamps.of(40) == 21 && h.lamps.of(41) == 127, "both pads are lit:" + h.lamps.log() + which);
      h.lamps.forget();
      p.clearObjectMapping(K::Switch, 1190);
      p.clearObjectMapping(K::Switch, 1191);
      h.run(2);
      MP_CHECK(h.lamps.of(40) == 0 && h.lamps.of(41) == 0, "cleared, both go dark:" + h.lamps.log() + which);
      MP_CHECK(p.switchEngaged(1190) && p.switchEngaged(1191), "and the stops stay drawn" + which);
      h.lamps.forget();
      p.setSwitchEngaged(1190, false);
      h.run(2);
      MP_CHECK(h.lamps.log().empty(), "nothing more is sent to them:" + h.lamps.log() + which);
      p.setSwitchEngaged(1191, false);
    });
  }
};
LampsClearedTest g_lampsCleared;

class LampsNextOrganTest final : public mp::test::Test {
public:
  LampsNextOrganTest() : Test("functional.midi.lamps.next-organ", Category::Functional) {}
  void run() override {
    const SmallOrgan first("mp-lamps-first", 1, 7145);
    // A switch that is on from the start, as a blower's.
    const SmallOrgan second("mp-lamps-second", 1, 7146, false,
                            "<Switch><SwitchID>1195</SwitchID><Name>W1195</Name><Latching>Y</Latching>"
                            "<DefaultToEngaged>Y</DefaultToEngaged></Switch>");
    onBothNetworks([&](OrganNetwork::Kind network, const std::string& which) {
      Lit h(second.odf, network);
      auto& p = h.proc;
      MP_CHECK(p.setLoadMessage("F0 7D 01 F7"), "there is a message for a load");
      MP_CHECK(p.switchEngaged(1195), "its switch is on" + which);
      p.setObjectSends(K::Switch, 1195, {light(42, 33)});

      h.load(first.odf);
      p.setObjectSends(K::Switch, 1190, {light(40, 21)});
      p.setObjectBindings(K::Switch, 1191, {onNote(41)});
      p.setObjectSends(K::Switch, 1192, {light(42, 21)});
      for (const mp::Id sw : {1190, 1191, 1192}) p.setSwitchEngaged(sw, true);
      h.run(2);
      MP_CHECK(h.lamps.of(40) == 21 && h.lamps.of(41) == 127 && h.lamps.of(42) == 21,
               "three pads are lit:" + h.lamps.log() + which);

      h.lamps.forget();
      h.load(second.odf);
      h.run(2);
      const auto sent = h.lamps.log();
      MP_CHECK(h.lamps.of(40) == 0 && h.lamps.of(41) == 0, "the next organ has no use for two of them, dark:" + sent + which);
      MP_CHECK(h.lamps.of(42) == 33 && h.lamps.sent(42) == 1, "the third shows its own, sent once:" + sent + which);
      MP_CHECK(sent.rfind(" message", 0) == 0, "after the load message:" + sent + which);
    });
  }
};
LampsNextOrganTest g_lampsNextOrgan;

class SharedPadTest final : public mp::test::Test {
public:
  SharedPadTest() : Test("functional.midi.lamps.shared-pad", Category::Functional) {}
  void run() override {
    const SmallOrgan organ("mp-lamps-shared", 1, 7147);
    onBothNetworks([&](OrganNetwork::Kind network, const std::string& which) {
      Lit h(organ.odf, network);
      auto& p = h.proc;
      for (const mp::Id sw : {1190, 1191}) {
        p.setObjectBindings(K::Switch, sw, {onNote(40)});
        p.setSwitchEngaged(sw, true);
      }
      h.run(2);
      MP_CHECK(h.lamps.of(40) == 127, "one pad draws two stops, and is lit" + which);
      h.lamps.forget();
      p.clearObjectMapping(K::Switch, 1190);
      h.run(2);
      MP_CHECK(h.lamps.sent(40) == 0, "one of them cleared, it shows the other:" + h.lamps.log() + which);
      p.clearObjectMapping(K::Switch, 1191);
      h.run(2);
      MP_CHECK(h.lamps.of(40) == 0, "the other cleared too, it is dark:" + h.lamps.log() + which);
      for (const mp::Id sw : {1190, 1191}) p.setSwitchEngaged(sw, false);
    });
  }
};
SharedPadTest g_sharedPad;

class TwoConsolesTest final : public mp::test::Test {
public:
  TwoConsolesTest() : Test("functional.midi.lamps.two-consoles", Category::Functional) {}
  void run() override {
    const SmallOrgan organ("mp-lamps-two", 1, 7148);
    onBothNetworks([&](OrganNetwork::Kind network, const std::string& which) {
      Lit h(organ.odf, network);
      auto& p = h.proc;
      std::map<std::string, Lamps> consoles;
      const int left = p.registerMidiDevice("Left"), right = p.registerMidiDevice("Right");
      p.portProbe = [&consoles](const std::string& label, const juce::MidiBuffer& sent) { consoles[label].take(sent); };
      p.setMidiOutputPortsForTest({{"Left", "Left"}, {"Right", "Right"}});
      p.setObjectBindings(K::Switch, 1190, {onNote(40, left), onNote(50, right)});
      h.run(2);
      p.setSwitchEngaged(1190, true);
      h.run(2);
      MP_CHECK(consoles["Left"].of(40) == 127 && consoles["Right"].of(50) == 127,
               "the stop's pads are lit on both consoles:" + consoles["Left"].log() + " and" + consoles["Right"].log() + which);
      p.setSwitchEngaged(1190, false);
      h.run(2);
      MP_CHECK(consoles["Left"].of(40) == 0 && consoles["Right"].of(50) == 0, "and dark on both" + which);
      MP_CHECK(consoles["Left"].of(50) == -1 && consoles["Right"].of(40) == -1, "each is sent its own alone" + which);

      // A control with a value for on and one for off is one lamp.
      auto drawn = on(Source::ControlChange, 30, left, mp::MidiTrigger::EngageOnly);
      auto retired = on(Source::ControlChange, 30, left, mp::MidiTrigger::DisengageOnly);
      drawn.lowValue = drawn.highValue = 1;
      retired.lowValue = retired.highValue = 2;
      p.setObjectBindings(K::Switch, 1191, {drawn, retired});
      h.run(2);
      consoles["Left"].forget();
      p.setSwitchEngaged(1191, true);
      h.run(2);
      MP_CHECK(consoles["Left"].of(30, Source::ControlChange) == 127 && consoles["Left"].sent(30, Source::ControlChange) == 1,
               "a tab with a value each way is sent once:" + consoles["Left"].log() + which);
      p.setSwitchEngaged(1191, false);
      p.portProbe = nullptr;
    });
  }
};
TwoConsolesTest g_twoConsoles;

class FeedbackSwitchedTest final : public mp::test::Test {
public:
  FeedbackSwitchedTest() : Test("functional.midi.lamps.feedback-switched", Category::Functional) {}
  void run() override {
    const SmallOrgan organ("mp-lamps-switched", 1, 7149);
    onBothNetworks([&](OrganNetwork::Kind network, const std::string& which) {
      Lit h(organ.odf, network);
      auto& p = h.proc;
      p.setMidiFeedbackEnabled(false);
      p.setObjectBindings(K::Switch, 1190, {onNote(40)});
      p.setObjectBindings(K::Switch, 1191, {onNote(41)});
      p.setSwitchEngaged(1190, true);
      h.run(2);
      h.lamps.forget();
      h.run(2);
      MP_CHECK(h.lamps.log().empty(), "switched off, no lamp is sent:" + h.lamps.log() + which);
      p.setMidiFeedbackEnabled(true);
      h.run(2);
      MP_CHECK(h.lamps.of(40) == 127 && h.lamps.of(41) == 0, "switched on, each shows its stop:" + h.lamps.log() + which);
      p.setMidiFeedbackValues(5, 1);
      h.run(2);
      MP_CHECK(h.lamps.of(40) == 5 && h.lamps.of(41) == 1, "other values show at once:" + h.lamps.log() + which);
      p.setMidiFeedbackEnabled(false);
      h.lamps.forget();
      p.setSwitchEngaged(1190, false);
      h.run(2);
      MP_CHECK(h.lamps.log().empty(), "switched off again, they stay as they are:" + h.lamps.log() + which);
    });
  }
};
FeedbackSwitchedTest g_feedbackSwitched;

class LightTakenAwayTest final : public mp::test::Test {
public:
  LightTakenAwayTest() : Test("functional.midi.lamps.light-taken-away", Category::Functional) {}
  void run() override {
    const SmallOrgan organ("mp-lamps-taken", 1, 7150);
    onBothNetworks([&](OrganNetwork::Kind network, const std::string& which) {
      Lit h(organ.odf, network);
      auto& p = h.proc;
      p.setObjectBindings(K::Switch, 1190, {onNote(40)});
      p.setObjectSends(K::Switch, 1190, {light(40, 21)});
      p.setSwitchEngaged(1190, true);
      h.run(2);
      MP_CHECK(h.lamps.of(40) == 21, "the pad has a light of its own:" + h.lamps.log() + which);

      h.lamps.forget();
      p.setObjectSends(K::Switch, 1190, {light(40, 13)});
      h.run(2);
      MP_CHECK(h.lamps.of(40) == 13 && h.lamps.sent(40) == 1, "another colour comes at once, sent once:" + h.lamps.log() + which);

      h.lamps.forget();
      p.setObjectSends(K::Switch, 1190, {});
      h.run(2);
      MP_CHECK(h.lamps.of(40) == 127 && h.lamps.sent(40) == 1,
               "the light taken away, the pad shows the stop it is learned for:" + h.lamps.log() + which);

      h.lamps.forget();
      p.setObjectSends(K::Switch, 1190, {light(45, 21)});
      h.run(2);
      MP_CHECK(h.lamps.of(45) == 21 && h.lamps.of(40) == 0, "a light elsewhere takes its place:" + h.lamps.log() + which);
      p.clearObjectMapping(K::Switch, 1190);
      p.setSwitchEngaged(1190, false);
    });
  }
};
LightTakenAwayTest g_lightTakenAway;

class LampsAfterFailedLoadTest final : public mp::test::Test {
public:
  LampsAfterFailedLoadTest() : Test("functional.midi.lamps.failed-load", Category::Functional) {}
  void run() override {
    const SmallOrgan first("mp-lamps-held", 1, 7151), second("mp-lamps-stopped", 1, 7152);
    onBothNetworks([&](OrganNetwork::Kind network, const std::string& which) {
      Lit h(first.odf, network);
      auto& p = h.proc;
      p.setObjectSends(K::Switch, 1190, {light(40, 21)});
      p.setObjectBindings(K::Switch, 1191, {onNote(41)});
      p.setSwitchEngaged(1190, true);
      p.setSwitchEngaged(1191, true);
      h.run(2);
      MP_CHECK(h.lamps.of(40) == 21 && h.lamps.of(41) == 127, "both pads are lit:" + h.lamps.log() + which);
      // No memory, and nothing read: no organ comes of it.
      p.setKeepMostUsed(false);
      p.memoryProbe = [] { return int64_t{0}; };
      const auto r = p.loadOrgan(second.odf, 0, false);
      p.memoryProbe = nullptr;
      MP_CHECK(!r.ok && p.loadedOrganFile() == juce::File(), "the load ends with no organ" + which);
      h.lamps.forget();
      h.run(2);
      MP_CHECK(h.lamps.of(40) == 0 && h.lamps.of(41) == 0, "and its console is dark:" + h.lamps.log() + which);
    });
  }
};
LampsAfterFailedLoadTest g_lampsAfterFailedLoad;

}  // namespace

#endif
