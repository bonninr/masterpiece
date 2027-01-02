// What counts as one press of a button, a tab, a pedal or a key: a pedal on
// its way down is one press, a contact that bounces ends where it comes to
// rest, a button answers to the values it was given.
#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_control/MidiMap.h"

namespace {

using mp::MidiTargetKind;
using mp::MidiTrigger;
using mp::OrganNetwork;
using mp::test::Category;
using mp::test::control;
using mp::test::Hands;
using mp::test::noteOff;
using mp::test::noteOn;
using mp::test::onBothNetworks;
using mp::test::SmallOrgan;

constexpr mp::Id kTab = 1190, kOther = 1191;

mp::MidiBinding onController(int number, MidiTargetKind kind, mp::Id id, MidiTrigger trigger = MidiTrigger::Toggle) {
  mp::MidiBinding b;
  b.source = {mp::MidiSourceKind::ControlChange, 1, number};
  b.targetKind = kind;
  b.targetId = id;
  b.trigger = trigger;
  b.latching = trigger == MidiTrigger::Toggle;
  return b;
}

// How many times the metronome's tempo button was pressed since the last look:
// a button that does one thing at each press, as a piston does.
struct Presses {
  explicit Presses(mp::MasterpieceProcessor& p) : proc(p) { proc.metronome().setTempo(100.0); }
  int count() {
    const int n = static_cast<int>(std::lround(proc.metronome().tempo() - 100.0));
    proc.metronome().setTempo(100.0);
    return n;
  }
  mp::MasterpieceProcessor& proc;
};

// A pedal learned for a button goes through its whole travel, a value at a
// time, and presses once.
class PedalIsOnePressTest final : public mp::test::Test {
public:
  PedalIsOnePressTest() : Test("functional.midi.press.pedal", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-press-pedal");
    Hands h(organ.odf);
    const int console = h.proc.registerMidiDevice("Console A");
    h.proc.midiMap().bind(onController(66, MidiTargetKind::MetronomeTempo, 1));
    h.proc.midiMap().bind(onController(67, MidiTargetKind::Switch, kTab));
    Presses presses(h.proc);

    const auto travel = [&](int controller) {
      for (const int v : {5, 18, 37, 60, 88, 127, 90, 40, 0}) h.from(console, {control(1, controller, v)});
    };
    travel(66);
    const int first = presses.count();
    MP_CHECK(first == 1, "a pedal put down and let up is one press of the button: " + std::to_string(first));
    travel(66);
    const int second = presses.count();
    MP_CHECK(second == 1, "and so is the next: " + std::to_string(second));
    // A button that sends its press and never its release.
    h.from(console, {control(1, 66, 127)});
    h.run(20);
    h.from(console, {control(1, 66, 127)});
    const int repeated = presses.count();
    MP_CHECK(repeated == 2, "a button with no release counts at every press: " + std::to_string(repeated));
    h.from(console, {control(1, 66, 0)});

    travel(67);
    MP_CHECK(h.proc.switchEngaged(kTab), "a pedal put down once draws the stop");
    travel(67);
    MP_CHECK(!h.proc.switchEngaged(kTab), "and the next time puts it in");
  }
};
PedalIsOnePressTest g_pedalIsOnePress;

// A button whose on and off are values of its own.
class ButtonOwnValuesTest final : public mp::test::Test {
public:
  ButtonOwnValuesTest() : Test("functional.midi.press.own-values", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-press-values");
    Hands h(organ.odf);
    auto b = onController(22, MidiTargetKind::MetronomeTempo, 1);
    b.lowValue = 2;
    b.highValue = 1;
    h.proc.midiMap().bind(b);
    Presses presses(h.proc);
    h.host({control(1, 22, 1)});
    MP_CHECK(presses.count() == 1, "value 1, its on, is a press");
    h.host({control(1, 22, 2)});
    MP_CHECK(presses.count() == 0, "value 2, its off, is none");
    h.host({control(1, 22, 1)});
    MP_CHECK(presses.count() == 1, "and value 1 after it is a press again");

    // On the whole range a soft button is a press still.
    h.proc.midiMap().bind(onController(23, MidiTargetKind::MetronomeTempo, 1));
    h.host({control(1, 23, 20)});
    MP_CHECK(presses.count() == 1, "with no values of its own, a button that sends 20 is a press");
  }
};
ButtonOwnValuesTest g_buttonOwnValues;

// On/Off toggle: a tab that sends one message going down and another coming
// up, each a change, at whatever velocity.
class TabTogglesBothWaysTest final : public mp::test::Test {
public:
  TabTogglesBothWaysTest() : Test("functional.midi.press.on-off-toggle", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-press-both");
    Hands h(organ.odf);
    mp::MidiBinding b;
    b.source = {mp::MidiSourceKind::Note, 9, 70};
    b.targetKind = MidiTargetKind::Switch;
    b.targetId = kTab;
    b.trigger = MidiTrigger::ToggleBoth;
    b.latching = false;
    h.proc.midiMap().bind(b);
    h.host({noteOn(9, 70, 90)});
    MP_CHECK(h.proc.switchEngaged(kTab), "the tab going down changes its stop");
    h.host({noteOff(9, 70)});
    MP_CHECK(!h.proc.switchEngaged(kTab), "and so does the tab coming up");
  }
};
TabTogglesBothWaysTest g_tabTogglesBothWays;

// A pedal or a held button that comes up while a learn waits lets go of what
// it holds.
class LetGoInLearnTest final : public mp::test::Test {
public:
  LetGoInLearnTest() : Test("functional.midi.press.let-go-in-learn", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-press-learn");
    Hands h(organ.odf);
    h.proc.midiMap().bind(onController(21, MidiTargetKind::Switch, kTab, MidiTrigger::Momentary));
    h.host({control(1, 21, 127)});
    MP_CHECK(h.proc.switchEngaged(kTab), "the button holds its switch");
    h.proc.beginLearn(MidiTargetKind::Switch, kOther);
    h.run(2);
    h.host({control(1, 21, 0)});
    h.run(2);
    h.proc.serviceMidiRequests();
    MP_CHECK(!h.proc.switchEngaged(kTab), "let go while a learn waits, it lets go of it");
    MP_CHECK(h.proc.midiMap().learning(), "and the learn waits on");
    h.proc.cancelLearn();
  }
};
LetGoInLearnTest g_letGoInLearn;

// Forty tabs on one controller, a value each, and a piston learned beside
// them with Keep both.
class PistonBesideTabsTest final : public mp::test::Test {
public:
  PistonBesideTabsTest() : Test("functional.midi.press.piston-beside-tabs", Category::Functional) {}
  void run() override {
    mp::MidiMap map;
    for (int n = 1; n <= 40; ++n) {
      auto tab = onController(20, MidiTargetKind::Switch, 2000 + n);
      tab.exactValues = true;
      tab.highValue = n;
      map.bind(tab);
    }
    auto piston = onController(20, MidiTargetKind::PlayerGeneral, 3);
    piston.exactValues = true;
    piston.highValue = 50;
    map.bindAlongside(piston);
    const auto check = [](const mp::MidiMap& m, const std::string& when) {
      const mp::MidiSource cc20{mp::MidiSourceKind::ControlChange, 1, 20};
      const auto works = [&](int value, MidiTargetKind kind, mp::Id id) {
        const auto a = m.actionFor(cc20, value);
        if (a.valid() && a.kind == kind && a.targetId == id) return true;
        if (a.valid() && a.alsoDrives != nullptr)
          for (const auto& b : *a.alsoDrives)
            if (const auto more = m.switchAction(b, value); more.valid() && more.targetId == id) return true;
        mp::MidiAction cross[16];
        const int n = m.crossActions(cc20, value, cross, 16);
        for (int i = 0; i < n; ++i)
          if (cross[i].kind == kind && cross[i].targetId == id) return true;
        return false;
      };
      for (const int n : {1, 17, 40})
        MP_CHECK(works(n, MidiTargetKind::Switch, 2000 + n), "tab " + std::to_string(n) + " answers " + when);
      MP_CHECK(works(50, MidiTargetKind::PlayerGeneral, 3), "the piston answers its own value " + when);
      MP_CHECK(!works(17, MidiTargetKind::PlayerGeneral, 3), "and no tab's " + when);
      MP_CHECK(m.bindings().size() == 41, "41 rows " + when + ": " + std::to_string(m.bindings().size()));
    };
    check(map, "beside the piston");
    mp::MidiMap back;
    MP_CHECK(back.fromText(map.toText()), "the mapping reads back");
    check(back, "after a save");

    // One piston with two rows in its window, a value each.
    auto second = piston;
    second.highValue = 60;
    map.setBindingsFor(MidiTargetKind::PlayerGeneral, 3, {piston, second});
    mp::MidiMap both;
    MP_CHECK(both.fromText(map.toText()), "the two rows read back");
    for (const mp::MidiMap* m : {static_cast<const mp::MidiMap*>(&map), static_cast<const mp::MidiMap*>(&both)})
      MP_CHECK(m->bindingsFor(MidiTargetKind::PlayerGeneral, 3).size() == 2,
               "both rows are there: " + std::to_string(m->bindingsFor(MidiTargetKind::PlayerGeneral, 3).size()));
  }
};
PistonBesideTabsTest g_pistonBesideTabs;

// Debounce: the contact that bounces as it closes is closed, the one that
// bounces as it opens is open.
class BouncingContactTest final : public mp::test::Test {
public:
  BouncingContactTest() : Test("functional.midi.press.bouncing", Category::Functional) {}
  void run() override {
    onBothNetworks([](OrganNetwork::Kind network, const std::string& which) {
      SmallOrgan organ("mp-press-bounce");
      Hands h(organ.odf, network);
      const int console = h.proc.registerMidiDevice("Console A");
      mp::MidiMap::KeyboardBinding keys;
      keys.channel = 1;
      keys.keyboardId = 701;
      keys.debounceMs = 30;
      h.proc.midiMap().addKeyboardBinding(keys);

      // 5.3 ms a block: on, off, on and held, all inside the 30 ms.
      h.from(console, {noteOn(1, 40)});
      MP_CHECK(h.voices() == 1, "the key speaks at the first contact" + which);
      h.from(console, {noteOff(1, 40)});
      h.from(console, {noteOn(1, 40)});
      h.run(200);
      MP_CHECK(h.voices() == 1 && h.proc.keyDownOnKeyboard(701, 40), "a key held after a bounce sounds" + which);
      h.from(console, {noteOff(1, 40)});
      h.from(console, {noteOn(1, 40)});
      h.from(console, {noteOff(1, 40)});
      MP_CHECK(h.silent(), "and one let go with a bounce is silent" + which);
      MP_CHECK(!h.proc.keyDownOnKeyboard(701, 40), "its drawn key up" + which);

      // The same on a tab whose switch follows it.
      auto tab = onController(24, MidiTargetKind::Switch, kTab, MidiTrigger::Momentary);
      tab.debounceMs = 30;
      h.proc.midiMap().bind(tab);
      for (const int v : {127, 0, 127}) h.from(console, {control(1, 24, v)});
      h.run(20);
      MP_CHECK(h.proc.switchEngaged(kTab), "a tab pressed with a bounce is on" + which);
      for (const int v : {0, 127, 0}) h.from(console, {control(1, 24, v)});
      h.run(20);
      MP_CHECK(!h.proc.switchEngaged(kTab), "and off when it comes up with one" + which);

      // A piston presses once.
      auto piston = onController(25, MidiTargetKind::MetronomeTempo, 1);
      piston.debounceMs = 30;
      h.proc.midiMap().bind(piston);
      Presses presses(h.proc);
      for (const int v : {127, 0, 127, 0}) h.from(console, {control(1, 25, v)});
      h.run(20);
      MP_CHECK(presses.count() == 1, "a piston that bounces is pressed once" + which);
      for (const int v : {127, 0}) h.from(console, {control(1, 25, v)});
      MP_CHECK(presses.count() == 1, "and once more at the next press" + which);
    });
  }
};
BouncingContactTest g_bouncingContact;

// A velocity window turned round: contacts that open when the key goes down
// send their note-off for the press.
class ClosedContactTest final : public mp::test::Test {
public:
  ClosedContactTest() : Test("functional.midi.press.closed-contact", Category::Functional) {}
  void run() override {
    onBothNetworks([](OrganNetwork::Kind network, const std::string& which) {
      SmallOrgan organ("mp-press-closed");
      Hands h(organ.odf, network);
      const int console = h.proc.registerMidiDevice("Console A");
      mp::MidiMap::KeyboardBinding keys;
      keys.channel = 1;
      keys.keyboardId = 701;
      keys.lowVelocity = 127;
      keys.highVelocity = 1;
      h.proc.midiMap().addKeyboardBinding(keys);
      h.from(console, {noteOff(1, 40)});
      h.run(4);
      MP_CHECK(h.voices() == 1, "the contact that opens plays its key" + which);
      h.from(console, {noteOn(1, 40)});
      MP_CHECK(h.silent(), "and lets go as it closes" + which);
    });
  }
};
ClosedContactTest g_closedContact;

// A key learned for a stop is a button at any velocity, and plays no note.
class SoftPressOfLearnedKeyTest final : public mp::test::Test {
public:
  SoftPressOfLearnedKeyTest() : Test("functional.midi.press.soft-learned-key", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-press-soft");
    Hands h(organ.odf);
    mp::MidiBinding b;
    b.source = {mp::MidiSourceKind::Note, 1, 40};
    b.targetKind = MidiTargetKind::Switch;
    b.targetId = kTab;
    b.trigger = MidiTrigger::Toggle;
    h.proc.midiMap().bind(b);
    h.host({noteOn(1, 40, 20)});
    h.run(4);
    MP_CHECK(h.proc.switchEngaged(kTab) && h.voices() == 0, "a soft press of a learned key works its stop, and no note");
    h.host({noteOff(1, 40)});
    h.host({noteOn(1, 40, 100)});
    h.run(4);
    MP_CHECK(!h.proc.switchEngaged(kTab) && h.voices() == 0, "a full one too");
    h.host({noteOff(1, 40)});
    // A window of its own keeps its middle.
    b.lowValue = 1;
    h.proc.midiMap().unbindTarget(b.targetKind, b.targetId);
    h.proc.midiMap().bind(b);
    h.host({noteOn(1, 40, 20)});
    h.run(4);
    MP_CHECK(!h.proc.switchEngaged(kTab), "given values of its own, a soft press is none");
    h.host({noteOff(1, 40)});
    h.host({noteOn(1, 41, 20)});
    h.run(4);
    MP_CHECK(h.voices() == 1, "the key beside it plays as softly as it is pressed");
    h.host({noteOff(1, 41)});
  }
};
SoftPressOfLearnedKeyTest g_softPressOfLearnedKey;

// A button learned for a stop that is on lights as it is learned, and one for
// a stop that is in stays dark.
class LearnedLampTest final : public mp::test::Test {
public:
  LearnedLampTest() : Test("functional.midi.press.learned-lamp", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-press-lamp", 2);
    Hands h(organ.odf);
    h.proc.setMidiFeedbackEnabled(true);
    h.proc.setSwitchEngaged(1102, false);
    int lit = 0;
    h.proc.outgoingProbe = [&lit](const juce::MidiBuffer& b) {
      for (const auto m : b)
        if (m.getMessage().isNoteOn() && m.getMessage().getNoteNumber() >= 100) ++lit;
    };
    h.run(4);
    const auto learn = [&](mp::Id stop, int button) {
      lit = 0;
      h.proc.beginLearn(MidiTargetKind::Switch, stop);
      h.host({noteOn(1, button, 100)});
      h.host({noteOff(1, button)});
      h.proc.serviceMidiRequests();
      MP_CHECK(!h.proc.midiMap().learning(), "the button is learned");
      h.run(2);
      return lit;
    };
    MP_CHECK(h.proc.switchEngaged(1101) && learn(1101, 100) == 1, "a stop that is on lights its button, once: " + std::to_string(lit));
    MP_CHECK(!h.proc.switchEngaged(1102) && learn(1102, 101) == 0, "one that is in leaves it dark");
    lit = 0;
    h.proc.setMidiFeedbackEnabled(false);
    h.run(2);
    MP_CHECK(learn(1101, 102) == 0, "and none is told with the lamps off");
  }
};
LearnedLampTest g_learnedLamp;

}  // namespace

#endif
