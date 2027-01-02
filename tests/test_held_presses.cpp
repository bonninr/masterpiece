// Keys held while something changes under them: the transposer, the keyboard's
// own row, the manual a button puts on it, Panic, a load, an input switched
// off. Each key lets go of what it played, and nothing sounds on.
#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_control/MidiMap.h"

namespace {

using mp::OrganNetwork;
using mp::test::Category;
using mp::test::control;
using mp::test::Hands;
using mp::test::noteOff;
using mp::test::noteOn;
using mp::test::onBothNetworks;
using mp::test::SmallOrgan;

using Row = mp::MidiMap::KeyboardBinding;

Row row(mp::Id keyboard, int channel, int device = 0, int transpose = 0) {
  Row b;
  b.deviceId = device;
  b.channel = channel;
  b.transpose = transpose;
  b.keyboardId = keyboard;
  return b;
}

void setRows(mp::MasterpieceProcessor& proc, const std::vector<Row>& rows) {
  proc.editMidiMap([&rows](mp::MidiMap& map) {
    map.clearKeyboardBindings();
    for (const auto& r : rows) map.addKeyboardBinding(r);
  });
}

// A button on channel 16 that puts `keyboard` on `channel`.
void learnManualButton(mp::MasterpieceProcessor& proc, int program, mp::Id keyboard, int channel) {
  mp::MidiBinding b;
  b.source.kind = mp::MidiSourceKind::ProgramChange;
  b.source.channel = 16;
  b.source.number = program;
  b.targetKind = mp::MidiTargetKind::RouteKeyboard;
  b.targetId = mp::routeKeyboardTarget(keyboard, channel);
  b.trigger = mp::MidiTrigger::EngageOnly;
  b.latching = false;
  proc.midiMap().bind(b);
}

// A key held by the sustain pedal and struck again where it plays another
// note: the note the pedal held lets go.
class StruckUnderPedalTest final : public mp::test::Test {
public:
  StruckUnderPedalTest() : Test("functional.midi.held.struck-under-pedal", Category::Functional) {}
  void run() override {
    onBothNetworks([](OrganNetwork::Kind network, const std::string& which) {
      SmallOrgan organ("mp-held-pedal");
      Hands h(organ.odf, network);
      h.proc.setSustainPedal(true);
      h.host({control(1, 64, 127), noteOn(1, 40)});
      h.host({noteOff(1, 40)});
      h.run(4);
      MP_CHECK(h.voices() == 1, "the pedal holds the key" + which);
      h.proc.setTranspose(1);
      h.host({noteOn(1, 40)});
      h.run(4);
      h.host({noteOff(1, 40)});
      h.host({control(1, 64, 0)});
      MP_CHECK(h.silent(), "struck again a semitone higher: nothing sounds on when all is let go" + which);

      // Struck again in the same place it is one key: it speaks, and ends
      // with the hand once the pedal is up.
      h.proc.setTranspose(0);
      h.host({control(1, 64, 127), noteOn(1, 40)});
      h.host({noteOff(1, 40)});
      h.host({noteOn(1, 40)});
      h.host({control(1, 64, 0)});
      h.run(400);
      MP_CHECK(h.voices() == 1, "struck again and held: it sounds on as the pedal comes up" + which);
      h.host({noteOff(1, 40)});
      MP_CHECK(h.silent(), "and ends with the hand" + which);
    });
  }
};
StruckUnderPedalTest g_struckUnderPedal;

// The Transpose slider, the channel and the first row of a keyboard change
// while a key is down.
class RowChangesUnderKeyTest final : public mp::test::Test {
public:
  RowChangesUnderKeyTest() : Test("functional.midi.held.row-changes", Category::Functional) {}
  void run() override {
    onBothNetworks([](OrganNetwork::Kind network, const std::string& which) {
      SmallOrgan organ("mp-held-row", 2);
      Hands h(organ.odf, network);
      const int console = h.proc.registerMidiDevice("Console A");

      setRows(h.proc, {row(701, 1, console)});
      h.from(console, {noteOn(1, 40)});
      h.run(4);
      MP_CHECK(h.voices() == 1, "the key sounds" + which);
      setRows(h.proc, {row(701, 1, console, 2)});
      h.from(console, {noteOff(1, 40)});
      MP_CHECK(h.silent(), "Transpose moved under a held key: the key lets go" + which);

      h.from(console, {noteOn(1, 40)});
      setRows(h.proc, {row(701, 2, console)});
      h.from(console, {noteOff(1, 40)});
      MP_CHECK(h.silent(), "the channel changed under a held key: the key lets go" + which);

      // With no row the host's channel 1 plays manual 1 all the same.
      setRows(h.proc, {});
      h.host({noteOn(1, 40)});
      h.run(4);
      MP_CHECK(h.voices() == 1, "the host's key sounds" + which);
      setRows(h.proc, {row(702, 1, 0, 3)});
      h.host({noteOff(1, 40)});
      MP_CHECK(h.silent(), "the first row of a channel set under a held key: the key lets go" + which);
    });
  }
};
RowChangesUnderKeyTest g_rowChangesUnderKey;

// A button that puts another manual on a keyboard.
class ManualButtonKeepsRowTest final : public mp::test::Test {
public:
  ManualButtonKeepsRowTest() : Test("functional.midi.held.manual-button", Category::Functional) {}
  void run() override {
    onBothNetworks([](OrganNetwork::Kind network, const std::string& which) {
      SmallOrgan organ("mp-held-button", 2);
      Hands h(organ.odf, network);
      const int console = h.proc.registerMidiDevice("Console A");
      const int pads = h.proc.registerMidiDevice("Pads");
      const auto press = [&h, pads](int program) { h.from(pads, {juce::MidiMessage::programChange(16, program)}); };
      learnManualButton(h.proc, 5, 702, 1);

      // The keyboard's own row comes along: its console, its transposition,
      // its velocities.
      Row own = row(701, 1, console, 12);
      own.lowVelocity = 10;
      own.debounceMs = 7;
      setRows(h.proc, {own});
      h.from(console, {noteOn(1, 40)});
      h.run(4);
      MP_CHECK(h.voices() == 1, "the key sounds" + which);
      press(5);
      const auto& rows = h.proc.midiMap().keyboardBindings();
      MP_CHECK(rows.size() == 1, "one press, and still one row" + which);
      Row moved = own;
      moved.keyboardId = 702;
      MP_CHECK(rows.front() == moved, "the row plays the other manual, the rest of it as it was" + which);
      MP_CHECK(h.proc.keyDownOnKeyboard(702, 52) && !h.proc.keyDownOnKeyboard(701, 52),
               "the key held plays the other manual at once" + which);
      h.from(console, {noteOff(1, 40)});
      MP_CHECK(h.silent(), "and lets go of it" + which);

      // A key the pedal alone holds stays where it was played, and ends with
      // the pedal.
      setRows(h.proc, {row(701, 1, console)});
      h.proc.setSustainPedal(true);
      h.from(console, {control(1, 64, 127), noteOn(1, 41)});
      h.from(console, {noteOff(1, 41)});
      press(5);
      h.run(4);
      MP_CHECK(h.voices() == 1, "the pedal holds its key through the button" + which);
      h.from(console, {control(1, 64, 0)});
      MP_CHECK(h.silent(), "and lets it go" + which);
    });
  }
};
ManualButtonKeepsRowTest g_manualButtonKeepsRow;

// A manual learned after a button moved one is kept with the mapping.
class LearnAfterManualButtonTest final : public mp::test::Test {
public:
  LearnAfterManualButtonTest() : Test("functional.midi.held.learn-after-button", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-held-learn", 2);
    Hands h(organ.odf);
    const int console = h.proc.registerMidiDevice("Console A");
    const int second = h.proc.registerMidiDevice("Console B");
    setRows(h.proc, {row(701, 1, console), row(702, 2, console)});
    learnManualButton(h.proc, 5, 702, 1);
    h.host({juce::MidiMessage::programChange(16, 5)});

    // Its lowest key, then its highest.
    h.proc.beginKeyboardLearn(701);
    for (const int key : {36, 96}) {
      h.from(second, {noteOn(9, key)});
      h.from(second, {noteOff(9, key)});
      h.proc.serviceMidiRequests();
    }
    const auto learned = [&h] {
      for (const auto& b : h.proc.midiMap().keyboardBindings())
        if (b.keyboardId == 701 && b.channel == 9) return true;
      return false;
    };
    MP_CHECK(learned(), "the manual is learned on the second console");
    MP_CHECK(h.proc.saveMidiMap(), "the mapping is written");
    h.load(organ.odf);
    MP_CHECK(learned(), "and the next load has it");
  }
};
LearnAfterManualButtonTest g_learnAfterManualButton;

// Panic puts everything down: the keys' lamps, the keys a module was sent,
// and a pedal whose release was lost.
class PanicLeavesNothingTest final : public mp::test::Test {
public:
  PanicLeavesNothingTest() : Test("functional.midi.held.panic", Category::Functional) {}
  void run() override {
    onBothNetworks([](OrganNetwork::Kind network, const std::string& which) {
      SmallOrgan organ("mp-held-panic");
      Hands h(organ.odf, network);
      const int console = h.proc.registerMidiDevice("Console A");
      setRows(h.proc, {row(701, 1, console)});
      mp::MidiSend keys;
      keys.targetKind = mp::MidiTargetKind::Keyboard;
      keys.targetId = 701;
      keys.kind = mp::MidiSourceKind::Note;
      keys.channel = 7;
      h.proc.midiMap().setSendsFor(mp::MidiTargetKind::Keyboard, 701, {keys});
      int down = 0;
      h.proc.outgoingProbe = [&down](const juce::MidiBuffer& b) {
        for (const auto meta : b) {
          const auto m = meta.getMessage();
          if (!m.isNoteOnOrOff() || m.getChannel() != 7 || m.getNoteNumber() != 40) continue;
          down += m.isNoteOn() ? 1 : -1;
        }
      };
      h.proc.setSustainPedal(true);
      h.from(console, {control(1, 64, 127), noteOn(1, 40)});
      h.run(4);
      MP_CHECK(h.voices() == 1 && h.proc.keyDownOnKeyboard(701, 40), "the key is down and sounds" + which);
      MP_CHECK(down == 1, "and the module was sent it" + which);

      h.proc.releaseAllKeys();
      h.run(4);
      MP_CHECK(!h.proc.keyDownOnKeyboard(701, 40), "Panic puts the drawn key up" + which);
      MP_CHECK(down == 0, "and the module's" + which + ": " + std::to_string(down));
      MP_CHECK(h.silent(), "nothing sounds" + which);

      // The pedal's release never came: it is up now all the same.
      h.from(console, {noteOn(1, 41)});
      h.run(4);
      h.from(console, {noteOff(1, 41)});
      MP_CHECK(h.silent(), "a key played after Panic ends with the hand" + which);
      h.proc.outgoingProbe = nullptr;
    });
  }
};
PanicLeavesNothingTest g_panicLeavesNothing;

// Two keys that play the same pipes, each with its own drawn key.
class TwoKeysOneNoteTest final : public mp::test::Test {
public:
  TwoKeysOneNoteTest() : Test("functional.midi.held.two-keys-one-note", Category::Functional) {}
  void run() override {
    onBothNetworks([](OrganNetwork::Kind network, const std::string& which) {
      SmallOrgan organ("mp-held-two");
      Hands h(organ.odf, network);
      h.host({noteOn(1, 40)});
      h.proc.setTranspose(1);
      h.host({noteOn(1, 39)});
      h.run(4);
      MP_CHECK(h.proc.keyDownOnKeyboard(701, 40) && h.proc.keyDownOnKeyboard(701, 39), "both keys are lit" + which);
      h.host({noteOff(1, 40)});
      h.run(2);
      MP_CHECK(!h.proc.keyDownOnKeyboard(701, 40), "the one let go goes dark" + which);
      MP_CHECK(h.proc.keyDownOnKeyboard(701, 39), "the other stays" + which);
      h.host({noteOff(1, 39)});
      h.run(2);
      MP_CHECK(!h.proc.keyDownOnKeyboard(701, 39), "until it is let go" + which);
      MP_CHECK(h.silent(), "and nothing sounds on" + which);
    });
  }
};
TwoKeysOneNoteTest g_twoKeysOneNote;

// The keys a coupler reaches are shown beside the key played, whatever the
// transposer makes of it, as they stand on the drawn manuals.
class CoupledKeysUnderTransposerTest final : public mp::test::Test {
public:
  CoupledKeysUnderTransposerTest() : Test("functional.midi.held.coupled-keys-shown", Category::Functional) {}
  void run() override {
    onBothNetworks([](OrganNetwork::Kind network, const std::string& which) {
      SmallOrgan organ("mp-held-coupled", 2);
      Hands h(organ.odf, network, 2, [](mp::MasterpieceProcessor& p) { p.setProgramCouplers(true); });
      mp::Id coupler = 0;
      for (const auto& c : h.proc.programCouplerList()) {
        h.proc.setSwitchEngaged(c.switchId, true);
        h.host({noteOn(1, 40)});
        h.run(16);
        const bool unison = h.proc.keyCoupledOnKeyboard(702, 40);
        h.host({noteOff(1, 40)});
        h.run(16);
        h.proc.setSwitchEngaged(c.switchId, false);
        if (unison) coupler = c.switchId;
      }
      MP_CHECK(coupler != 0, "a coupler takes manual 1 to manual 2" + which);
      h.proc.setSwitchEngaged(coupler, true);
      h.proc.setTranspose(2);
      h.host({noteOn(1, 40)});
      h.run(16);
      MP_CHECK(h.proc.keyDownOnKeyboard(701, 40), "the key played is lit where it was played" + which);
      MP_CHECK(h.proc.keyCoupledOnKeyboard(702, 40), "and so is the one it reaches" + which);
      MP_CHECK(!h.proc.keyCoupledOnKeyboard(702, 42), "and no other" + which);
      h.host({noteOff(1, 40)});
      MP_CHECK(h.silent(), "it lets go" + which);
    });
  }
};
CoupledKeysUnderTransposerTest g_coupledKeysUnderTransposer;

// While an organ loads, or the sound card is closed, nothing is played: a key
// pressed and let go meanwhile does not sound afterwards, one still held does,
// and a learned button works.
class PlayedWhileStoppedTest final : public mp::test::Test {
public:
  PlayedWhileStoppedTest() : Test("functional.midi.held.while-stopped", Category::Functional) {}
  void run() override {
    onBothNetworks([](OrganNetwork::Kind network, const std::string& which) {
      SmallOrgan organ("mp-held-stopped");
      Hands h(organ.odf, network);
      const int console = h.proc.registerMidiDevice("Console A");
      setRows(h.proc, {row(701, 1, console)});
      mp::MidiBinding b;
      b.source.kind = mp::MidiSourceKind::ControlChange;
      b.source.channel = 1;
      b.source.number = 30;
      b.targetKind = mp::MidiTargetKind::Switch;
      b.targetId = 1190;
      b.trigger = mp::MidiTrigger::Toggle;
      h.proc.midiMap().bind(b);

      h.proc.releaseResources();
      for (const auto& m : {noteOn(1, 40), noteOff(1, 40), noteOn(1, 41), control(1, 30, 127), control(1, 30, 0)})
        h.proc.pushMidi(console, m);
      h.proc.prepareToPlay(48000.0, Hands::kBlock);
      h.run(2);
      MP_CHECK(h.proc.switchEngaged(1190), "the button pressed meanwhile works" + which);
      MP_CHECK(h.proc.keyDownOnKeyboard(701, 41), "the key still held plays" + which);
      MP_CHECK(h.voices() == 1, "the one let go does not: " + std::to_string(h.voices()) + which);
      h.from(console, {noteOff(1, 41)});
      MP_CHECK(h.silent(), "and nothing sounds on" + which);
    });
  }
};
PlayedWhileStoppedTest g_playedWhileStopped;

// An input switched off in Settings with its keys and its pedal down.
class InputSwitchedOffTest final : public mp::test::Test {
public:
  InputSwitchedOffTest() : Test("functional.midi.held.input-switched-off", Category::Functional) {}
  void run() override {
    onBothNetworks([](OrganNetwork::Kind network, const std::string& which) {
      SmallOrgan organ("mp-held-off");
      Hands h(organ.odf, network);
      const int console = h.proc.registerMidiDevice("Console A");
      const int other = h.proc.registerMidiDevice("Console B");
      setRows(h.proc, {row(701, 1)});
      h.proc.setSustainPedal(true);
      h.from(other, {noteOn(1, 45)});
      h.from(console, {control(1, 64, 127), noteOn(1, 40), noteOn(1, 41)});
      h.from(console, {noteOff(1, 41)});
      h.run(4);
      MP_CHECK(h.voices() == 3, "three keys sound, one of them under the pedal" + which);
      h.proc.setMidiInputEnabled("Console A", false);
      h.run(400);
      MP_CHECK(h.voices() == 1, "the input switched off lets go of its two: " + std::to_string(h.voices()) + which);
      MP_CHECK(h.proc.keyDownOnKeyboard(701, 45), "the other console keeps its key" + which);
      h.from(other, {noteOff(1, 45)});
      MP_CHECK(h.silent(), "and ends it: the pedal is up too" + which);
      h.proc.setMidiInputEnabled("Console A", true);
    });
  }
};
InputSwitchedOffTest g_inputSwitchedOff;

// All Notes Off from a console ends its own keys, not one pressed on screen.
class ScreenKeyKeepsTest final : public mp::test::Test {
public:
  ScreenKeyKeepsTest() : Test("functional.midi.held.screen-key", Category::Functional) {}
  void run() override {
    onBothNetworks([](OrganNetwork::Kind network, const std::string& which) {
      SmallOrgan organ("mp-held-screen");
      Hands h(organ.odf, network);
      const int console = h.proc.registerMidiDevice("Console A");
      h.from(console, {control(5, 20, 1)});
      h.proc.pressKeyDirect(701, 40, true);
      h.run(4);
      MP_CHECK(h.voices() == 1, "the key pressed on screen sounds" + which);
      h.from(console, {juce::MidiMessage::allNotesOff(5)});
      h.run(400);
      MP_CHECK(h.voices() == 1, "a console's All Notes Off leaves it" + which);
      h.proc.pressKeyDirect(701, 40, false);
      MP_CHECK(h.silent(), "the mouse ends it" + which);
    });
  }
};
ScreenKeyKeepsTest g_screenKeyKeeps;

}  // namespace

#endif
