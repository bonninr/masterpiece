// What a piston holds and what it moves: a registration that holds another
// piston, the sequencer's First and Last with Set on, sets of registrations,
// registrations brought from another program, and the computer's keys.
#include "MpTest.h"

#include "../src/mp_control/Combinations.h"

#include <map>

using mp::test::Category;

namespace {

// What a recall would move, by switch.
std::map<mp::Id, bool> moved(const mp::CombinationSystem& cs, mp::Id combination) {
  std::vector<mp::CombinationSystem::Change> out;
  cs.recall(combination, out);
  std::map<mp::Id, bool> m;
  for (const auto& c : out) m[c.switchId] = c.engage;
  return m;
}

// An organ's own general with three switches on its list takes a registration
// from a GrandOrgue settings file: one of the three drawn, and two switches the
// organ does not list for it, one drawn and one retired. It is the same after
// the next start.
class BroughtRegistrationTest final : public mp::test::Test {
public:
  BroughtRegistrationTest() : Test("functional.combinations.brought", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    for (mp::Id s = 1; s <= 7; ++s) m.switches[s].switchId = s;
    auto& general = m.combinations[10];
    general.combinationId = 10;
    for (mp::Id s = 1; s <= 3; ++s) {
      mp::CombinationElement el;
      el.controlledSwitchId = s;
      el.storedEngaged = true;
      general.elements.push_back(el);
    }
    mp::CombinationSystem cs;
    cs.reset(m);
    MP_CHECK(cs.store(10, {{1, true}, {5, true}, {6, false}}), "the registration is taken");
    const std::map<mp::Id, bool> brought{{1, true}, {5, true}, {6, false}};
    MP_CHECK(moved(cs, 10) == brought, "it moves what it names, and nothing else");

    mp::CombinationSystem next;
    next.reset(m);
    MP_CHECK(next.fromText(cs.toText()), "its file reads back");
    MP_CHECK(moved(next, 10) == brought, "and it moves the same after the next start");

    // Set, then the general: everything it can move as it is drawn now.
    const auto drawn = [](mp::Id s) { return s == 2 || s == 6; };
    const std::map<mp::Id, bool> stored{{1, false}, {2, true}, {3, false}, {5, false}, {6, true}};
    MP_CHECK(next.capture(10, drawn) && moved(next, 10) == stored, "stored again, it holds all of them as drawn");
    mp::CombinationSystem last;
    last.reset(m);
    MP_CHECK(last.fromText(next.toText()) && moved(last, 10) == stored, "and after one more start");

    // A switch the organ no longer lists for it stays out, as it did.
    MP_CHECK(!last.fromText("10 1 1\n10 7 1\n") && moved(last, 10) == (std::map<mp::Id, bool>{{1, true}, {2, false}, {3, false}}),
             "a line for a switch off its list is passed over");
  }
};
BroughtRegistrationTest g_broughtRegistration;

}  // namespace

#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include <atomic>
#include <thread>

namespace {

using mp::Id;
using mp::MidiTargetKind;
using mp::OrganNetwork;
using mp::test::Hands;
using mp::test::onBothNetworks;
using mp::test::SmallOrgan;

juce::String button(int id, const char* name, int code = 0, bool latching = false) {
  juce::String s;
  s << "<Switch><SwitchID>" << id << "</SwitchID><Name>" << name << "</Name><Latching>" << (latching ? "Y" : "N")
    << "</Latching><Clickable>Y</Clickable>";
  if (code != 0) s << "<DefaultInputOutputSwitchAsgnCode>" << code << "</DefaultInputOutputSwitchAsgnCode>";
  return s + "</Switch>";
}

// The organ's own piston on a button, every switch on its list drawn.
struct OwnPistons {
  juce::String combinations, elements;
  int rows = 0;
  void add(int id, int onButton, const std::vector<int>& list) {
    combinations << "<Combination><CombinationID>" << id << "</CombinationID><Name>P" << id
                 << "</Name><CombinationTypeCode>2</CombinationTypeCode><ActivatingSwitchID>" << onButton
                 << "</ActivatingSwitchID><AllowsCapture>Y</AllowsCapture></Combination>";
    for (const int s : list)
      elements << "<CombinationElement><CombinationElementID>" << ++rows << "</CombinationElementID><CombinationID>" << id
               << "</CombinationID><ControlledSwitchID>" << s << "</ControlledSwitchID><CapturedSwitchID>" << s
               << "</CapturedSwitchID><InitialStoredStateIsEngaged>Y</InitialStoredStateIsEngaged></CombinationElement>";
  }
  juce::String lists() const {
    return "<ObjectList ObjectType=\"Combination\">" + combinations +
           "</ObjectList><ObjectList ObjectType=\"CombinationElement\">" + elements + "</ObjectList>";
  }
};

// A Tutti that holds five switches and, second on its list, another piston of
// forty. All forty-five are drawn.
class PistonInPistonTest final : public mp::test::Test {
public:
  PistonInPistonTest() : Test("functional.combinations.piston-in-piston", Category::Functional) {}
  void run() override {
    juce::String switches = button(1301, "Tutti") + button(1302, "Reeds");
    std::vector<int> reeds;
    for (int s = 1501; s <= 1540; ++s) {
      switches << button(s, "Reed", 0, true);
      reeds.push_back(s);
    }
    OwnPistons pistons;
    pistons.add(1401, 1301, {1190, 1302, 1191, 1192, 1193, 1194});
    pistons.add(1402, 1302, reeds);
    SmallOrgan organ("mp-piston-in-piston", 1, 7201, false, switches, pistons.lists());
    onBothNetworks([&](OrganNetwork::Kind kind, const std::string& which) {
      Hands h(organ.odf, kind);
      h.proc.setSwitchEngaged(1301, true);
      for (Id s = 1190; s <= 1194; ++s)
        MP_CHECK(h.proc.switchEngaged(s), "the Tutti draws switch " + std::to_string(s) + which);
      int drawn = 0;
      for (const int s : reeds) drawn += h.proc.switchEngaged(s) ? 1 : 0;
      MP_CHECK(drawn == 40, "and the piston it holds draws its forty: " + std::to_string(drawn) + which);
    });
  }
};
PistonInPistonTest g_pistonInPiston;

// A stop wired to the organ's own Next: a general that draws it steps the
// sequencer from inside its own recall, and goes on with the rest.
class StopStepsSequencerTest final : public mp::test::Test {
public:
  StopStepsSequencerTest() : Test("functional.combinations.stop-steps-sequencer", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-stop-steps", 3, 7202, false, button(1304, "Next", 900366),
                     "<ObjectList ObjectType=\"SwitchLinkage\"><SwitchLinkage><SourceSwitchID>1102</SourceSwitchID>"
                     "<DestSwitchID>1304</DestSwitchID></SwitchLinkage></ObjectList>");
    onBothNetworks([&](OrganNetwork::Kind kind, const std::string& which) {
      Hands h(organ.odf, kind);
      auto& p = h.proc;
      const auto draw = [&p](bool first, bool second, bool third) {
        p.setStopEngaged(901, first);
        p.setStopEngaged(902, second);
        p.setStopEngaged(903, third);
      };
      const auto store = [&p](const std::function<void()>& piston) {
        p.setCaptureMode(true);
        piston();
        p.setCaptureMode(false);
      };
      draw(true, true, false);
      store([&p] { p.stepperGoto(2); });
      draw(false, true, true);
      store([&p] { p.pressGeneral(1); });
      draw(false, false, false);
      p.stepperGoto(1);
      MP_CHECK(p.playerCombinations().frame() == 1 && !p.stopEngaged(901), "before the first step" + which);
      p.pressGeneral(1);
      MP_CHECK(p.playerCombinations().frame() == 2, "the stop steps the sequencer" + which);
      MP_CHECK(p.stopEngaged(901) && p.stopEngaged(902), "the step draws its stops" + which);
      MP_CHECK(p.stopEngaged(903), "and the general goes on to its last stop" + which);
    });
  }
};
StopStepsSequencerTest g_stopStepsSequencer;

// With Set on, First and Last store into the frame the sequencer stands on
// already, as its digit does.
class FirstLastStoreTest final : public mp::test::Test {
public:
  FirstLastStoreTest() : Test("functional.combinations.first-last-store", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-first-last", 2, 7203);
    Hands h(organ.odf);
    auto& p = h.proc;
    const auto draw = [&p](bool first, bool second) {
      p.setStopEngaged(901, first);
      p.setStopEngaged(902, second);
    };
    const auto holds = [&p, &draw](int frame, bool first, bool second) {
      p.setCaptureMode(false);
      draw(!first, !second);
      p.stepperGoto(frame);
      return p.stopEngaged(901) == first && p.stopEngaged(902) == second;
    };
    p.setCaptureMode(true);
    draw(true, false);
    p.stepperGoto(1);
    p.stepperGoto(2);
    p.stepperGoto(3);
    MP_CHECK(holds(1, true, false), "the first frame is stored");
    p.pressGeneralCancel();
    MP_CHECK(p.stepperFirst() && p.stopEngaged(901) && !p.stopEngaged(902),
             "with Set off, First on the first frame recalls it after a cancel");
    p.setCaptureMode(true);
    draw(false, true);
    MP_CHECK(p.stepperFirst() && holds(1, false, true), "with Set on it stores what is drawn now");

    MP_CHECK(holds(3, true, false), "the last frame is stored");
    p.pressGeneralCancel();
    MP_CHECK(p.stepperLast() && p.stopEngaged(901) && !p.stopEngaged(902), "Last on it, with Set off, recalls it too");
    p.setCaptureMode(true);
    draw(false, true);
    MP_CHECK(p.stepperLast() && holds(3, false, true), "and with Set on");
    MP_CHECK(holds(2, true, false), "the frame between is as it was");
  }
};
FirstLastStoreTest g_firstLastStore;

// The sets of registrations an organ has.
class CombinationSetsTest final : public mp::test::Test {
public:
  CombinationSetsTest() : Test("functional.combinations.sets", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-sets", 2, 7204, false, button(12, "Set", 12, true));
    Hands h(organ.odf);
    auto& p = h.proc;
    const auto draw = [&p](bool first, bool second) {
      p.setStopEngaged(901, first);
      p.setStopEngaged(902, second);
    };
    const auto storeGeneral = [&p, &draw](bool first, bool second) {
      draw(first, second);
      p.setCaptureMode(true);
      p.pressGeneral(1);
      p.setCaptureMode(false);
    };
    const auto generalDraws = [&p, &draw](bool first, bool second) {
      draw(!first, !second);
      p.pressGeneral(1);
      return p.stopEngaged(901) == first && p.stopEngaged(902) == second;
    };
    storeGeneral(true, false);
    MP_CHECK(p.saveCombinations(), "the registrations are saved");
    const auto file = p.combinationFileFor(organ.odf);

    p.copyCombinationSetTo("Advent");
    p.switchCombinationSet("Advent");
    storeGeneral(false, true);
    p.saveCombinations();
    MP_CHECK(generalDraws(false, true), "the general of the new set");

    // Set is drawn, on the window and on the organ's console, as the set is
    // changed: the next press recalls.
    p.setCaptureMode(true);
    MP_CHECK(p.switchEngaged(12), "the organ's own Set is drawn with it");
    p.switchCombinationSet("");
    MP_CHECK(!p.captureMode() && !p.switchEngaged(12), "Set lets go as the set changes, the organ's own too");
    MP_CHECK(generalDraws(true, false), "the general of the first set, as it was stored");

    // Another organ of the same name, with a longer number.
    const auto key = file.getFileNameWithoutExtension();
    file.getSiblingFile(key + "2.mpcomb").replaceWithText("player general 1 s901\n");
    file.getSiblingFile(key + "2.Lent.mpcomb").replaceWithText("player general 1 s901\n");
    MP_CHECK(p.combinationSets() == (std::vector<std::string>{"", "Advent"}), "another organ's sets are not listed");

    // A name of dots and spaces is none: the file without a name is the first
    // set's.
    const auto before = file.loadFileAsString();
    p.switchCombinationSet("Advent");
    for (const char* name : {"", " ", "...", ". ."}) {
      MP_CHECK(!p.copyCombinationSetTo(name), "no copy under the name '" + std::string(name) + "'");
      MP_CHECK(file.loadFileAsString() == before, "the first set is as it was");
    }
  }
};
CombinationSetsTest g_combinationSets;

// The sets changed in the window while a console presses the generals: every
// press finds a whole set, the one before or the one after.
class SetsWhilePlayingTest final : public mp::test::Test {
public:
  SetsWhilePlayingTest() : Test("functional.combinations.sets-while-playing", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-sets-playing", 2, 7205);
    Hands h(organ.odf);
    auto& p = h.proc;
    const auto storeAll = [&p](bool first) {
      p.setStopEngaged(901, first);
      p.setStopEngaged(902, !first);
      p.setCaptureMode(true);
      for (int n = 1; n <= 10; ++n) p.pressGeneral(n);
      p.setCaptureMode(false);
    };
    storeAll(true);
    p.copyCombinationSetTo("Other");
    p.switchCombinationSet("Other");
    storeAll(false);
    for (int n = 1; n <= 10; ++n) {
      mp::MidiBinding b;
      b.source = {mp::MidiSourceKind::Note, 9, 40 + n};
      b.targetKind = MidiTargetKind::PlayerGeneral;
      b.targetId = n;
      b.trigger = mp::MidiTrigger::Momentary;
      p.midiMap().bind(b);
    }
    std::atomic<bool> stop{false}, whole{true};
    std::atomic<int> blocks{0};
    std::thread audio([&] {
      juce::AudioBuffer<float> out(2, Hands::kBlock);
      for (int i = 0; !stop.load(); ++i) {
        juce::MidiBuffer m;
        m.addEvent(mp::test::noteOn(9, 41 + i % 10), 0);
        m.addEvent(mp::test::noteOff(9, 41 + i % 10), 100);
        const juce::ScopedLock lock(p.getCallbackLock());
        p.processBlock(out, m);
        if (p.stopEngaged(901) == p.stopEngaged(902)) whole = false;
        ++blocks;
      }
    });
    for (int i = 0; i < 300; ++i) {
      p.switchCombinationSet(i % 2 == 0 ? "" : "Other");
      const int seen = blocks.load();
      while (blocks.load() < seen + 1) std::this_thread::yield();
    }
    stop = true;
    audio.join();
    MP_CHECK(whole.load(), "every general draws one set's stops");
    MP_CHECK(p.combinationSetName() == "Other" && p.playerCombinations().generalSet(10), "and the last set is there");
  }
};
SetsWhilePlayingTest g_setsWhilePlaying;

// A key of the computer's keyboard on every button whose MIDI window offers
// one: it does what the button does.
class KeysOnButtonsTest final : public mp::test::Test {
public:
  KeysOnButtonsTest() : Test("functional.midi.shortcut.buttons", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-keys-buttons", 2, 7206);
    Hands h(organ.odf);
    auto& p = h.proc;
    const auto press = [&p](MidiTargetKind kind, Id id = 0) {
      p.setObjectShortcuts(kind, id, {{kind, id, "F8", 0}});
      const bool taken = p.applyKeyShortcut("F8");
      p.setObjectShortcuts(kind, id, {});
      return taken;
    };
    for (const auto kind : {MidiTargetKind::ConsoleNextPage, MidiTargetKind::ConsolePrevPage,
                            MidiTargetKind::ConsoleNextLayout, MidiTargetKind::ConsoleToggleStopList,
                            MidiTargetKind::ConsoleToggleKeyboard, MidiTargetKind::ConsoleToggleCombinations}) {
      MP_CHECK(press(kind) && p.takeConsoleAction() == kind,
               "a button of the window, kind " + std::to_string(static_cast<int>(kind)));
    }
    MP_CHECK(press(MidiTargetKind::VoicingEqPresetNext) && p.takeVoicingEqPresetRequest() == -1, "the next EQ preset");
    MP_CHECK(press(MidiTargetKind::VoicingEqPresetPrev) && p.takeVoicingEqPresetRequest() == -2, "the one before");
    MP_CHECK(press(MidiTargetKind::VoicingEqPreset, 3) && p.takeVoicingEqPresetRequest() == 3, "one of them");
    MP_CHECK(press(MidiTargetKind::RecorderRecord) && p.takeRecorderRequest() == 1, "Record");
    MP_CHECK(press(MidiTargetKind::RecorderPlay) && p.takeRecorderRequest() == 2, "Play");
    MP_CHECK(press(MidiTargetKind::ScorePageForward) && p.takeScoreCommand(mp::ScoreCommandId::PageForward) == 1,
             "the score's next page");
    MP_CHECK(press(MidiTargetKind::ScorePageBack) && p.takeScoreCommand(mp::ScoreCommandId::PageBack) == 1,
             "and the one before");
    const auto play = mp::ScoreCommandId::PlayStop;
    MP_CHECK(press(MidiTargetKind::ScoreCommand, static_cast<Id>(play)) && p.takeScoreCommand(play) == 1, "its Play");
    MP_CHECK(press(MidiTargetKind::VoicingLevelUp) && p.takeVoicingStep() == MidiTargetKind::VoicingLevelUp,
             "a voicing step");
    const bool coupled = p.pedalCombinationsCoupled();
    MP_CHECK(press(MidiTargetKind::PedalCombinationsCoupled) && p.pedalCombinationsCoupled() != coupled, "Pedal with");
    press(MidiTargetKind::PedalCombinationsCoupled);
    const Id first = mp::stripTarget(static_cast<int>(mp::LiveLevels::Strip::Rank), 201);
    MP_CHECK(press(MidiTargetKind::StripMute, first) && p.liveMuted(mp::LiveLevels::Strip::Rank, 0), "a rank's Mute");
    press(MidiTargetKind::StripMute, first);

    // Nothing on the computer's keyboard quits the program.
    bool asked = false;
    p.onPowerRequest = [&asked](bool) { asked = true; };
    h.run(static_cast<int>(mp::MasterpieceProcessor::kPowerArmSeconds * 48000.0 / Hands::kBlock) + 10);
    press(MidiTargetKind::QuitProgram);
    press(MidiTargetKind::QuitProgram);
    h.run(2);
    p.serviceMidiRequests();
    MP_CHECK(!asked, "no key quits the program");
  }
};
KeysOnButtonsTest g_keysOnButtons;

// A stop whose wiring leads to no knob is worked by the one drawn with its
// name. A name drawn twice means the knob with the lowest number, in whatever
// order the definition lists them and on whatever system.
class KnobOfNameTest final : public mp::test::Test {
public:
  KnobOfNameTest() : Test("functional.combinations.knob-of-name", Category::Functional) {}
  void run() override {
    const auto knob = [](int id) {
      return "<Switch><SwitchID>" + juce::String(id) +
             "</SwitchID><Name>01. S901</Name><Latching>Y</Latching><Clickable>Y</Clickable>"
             "<Disp_ImageSetInstanceID>5</Disp_ImageSetInstanceID></Switch>";
    };
    for (const bool up : {true, false}) {
      SmallOrgan organ("mp-knob-of-name", 1, 7211, false, up ? knob(2101) + knob(3101) : knob(3101) + knob(2101));
      Hands h(organ.odf);
      MP_CHECK(h.proc.stopKnobFor(901) == 2101, "the lowest number, listed " + std::string(up ? "first" : "last") + ": " +
                                                    std::to_string(h.proc.stopKnobFor(901)));
    }
  }
};
KnobOfNameTest g_knobOfName;

}  // namespace

#endif
