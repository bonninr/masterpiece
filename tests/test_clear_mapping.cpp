// Clear takes the messages a control receives, the lights it sends and its
// computer keys together, wherever it stands.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_ui/SettingsPages.h"

#include <string>

namespace {

using mp::test::Category;
using mp::test::control;
using mp::test::Hands;
using mp::test::SmallOrgan;
using mp::ui::MidiListPanel;
using K = mp::MidiTargetKind;

mp::MidiSource at(mp::MidiSourceKind kind, int number) { return {kind, 1, number, 0}; }

// A button, a light and a computer key for this control.
void map(mp::MasterpieceProcessor& p, K kind, mp::Id id, int note, const char* key) {
  mp::MidiBinding b;
  b.source = at(mp::MidiSourceKind::Note, note);
  mp::MidiSend s;
  s.kind = mp::MidiSourceKind::Note;
  s.channel = 1;
  s.number = note;
  s.high = 21;
  mp::KeyShortcut k;
  k.key = key;
  p.setObjectBindings(kind, id, {b});
  p.setObjectSends(kind, id, {s});
  p.setObjectShortcuts(kind, id, {k});
}

// How many of each it has: "1 1 1" mapped, "0 0 0" cleared.
std::string mapped(const mp::MasterpieceProcessor& p, K kind, mp::Id id) {
  const auto& m = p.midiMap();
  return std::to_string(m.bindingsFor(kind, id).size()) + " " + std::to_string(m.sendsFor(kind, id).size()) + " " +
         std::to_string(m.shortcutsFor(kind, id).size());
}

class ClearOrganMappingsTest final : public mp::test::Test {
public:
  ClearOrganMappingsTest() : Test("functional.midi.clear.organ", Category::Functional) {}
  void run() override {
    const SmallOrgan organ("mp-clear-organ", 1, 7153);
    Hands h(organ.odf);
    auto& p = h.proc;
    map(p, K::Switch, 1190, 40, "F5");
    map(p, K::PlayerGeneral, 1, 41, "F6");
    MP_CHECK(mapped(p, K::Switch, 1190) == "1 1 1" && mapped(p, K::PlayerGeneral, 1) == "1 1 1", "a stop and a general are mapped");
    p.clearOrganMidi();
    MP_CHECK(mapped(p, K::Switch, 1190) == "0 0 0", "the organ's own goes whole: " + mapped(p, K::Switch, 1190));
    MP_CHECK(mapped(p, K::PlayerGeneral, 1) == "1 1 1", "the console's stays: " + mapped(p, K::PlayerGeneral, 1));
    h.load(organ.odf);
    MP_CHECK(mapped(p, K::Switch, 1190) == "0 0 0" && mapped(p, K::PlayerGeneral, 1) == "1 1 1",
             "after a load too: " + mapped(p, K::Switch, 1190) + " and " + mapped(p, K::PlayerGeneral, 1));
  }
};
ClearOrganMappingsTest g_clearOrganMappings;

class DeletedPresetTest final : public mp::test::Test {
public:
  DeletedPresetTest() : Test("functional.midi.clear.eq-preset", Category::Functional) {}
  void run() override {
    const SmallOrgan organ("mp-clear-preset", 1, 7154);
    Hands h(organ.odf);
    auto& p = h.proc;
    const int preset = p.saveVoicingEqPreset("Mine");
    MP_CHECK(preset > 0, "a preset is saved");
    map(p, K::VoicingEqPreset, preset, 40, "F5");
    MP_CHECK(p.deleteVoicingEqPreset(preset), "and deleted");
    MP_CHECK(mapped(p, K::VoicingEqPreset, preset) == "0 0 0",
             "its button, its light and its key go with it: " + mapped(p, K::VoicingEqPreset, preset));
  }
};
DeletedPresetTest g_deletedPreset;

class ClearedSwellPedalTest final : public mp::test::Test {
public:
  ClearedSwellPedalTest() : Test("functional.midi.clear.swell-pedal", Category::Functional) {}
  void run() override {
    const SmallOrgan organ(
        "mp-clear-swell", 1, 7155, false, {},
        "<ObjectList ObjectType=\"Enclosure\"><Enclosure><EnclosureID>1</EnclosureID><Name>Box</Name>"
        "<ShutterPositionContinuousControlID>9</ShutterPositionContinuousControlID></Enclosure></ObjectList>"
        "<ObjectList ObjectType=\"ContinuousControl\"><ContinuousControl><ControlID>9</ControlID><Name>Shoe</Name>"
        "<DefaultValue>127</DefaultValue></ContinuousControl></ObjectList>");
    Hands h(organ.odf);
    auto& p = h.proc;
    const auto moves = [&] {
      p.setContinuousControl(9, 100);
      h.host({control(1, 21, 100)});
      h.host({control(1, 21, 30)});
      return p.continuousControlValue(9) != 100;
    };
    p.setConsolePedal(1, at(mp::MidiSourceKind::ControlChange, 21));
    MP_CHECK(p.consolePedalOn(9) == 1 && moves(), "the console's first pedal moves the box");
    p.clearObjectMapping(K::ContinuousControl, 9);
    MP_CHECK(p.consolePedalOn(9) == 0 && !moves(), "cleared on the drawn shoe, it stands still");
    h.load(organ.odf);
    MP_CHECK(p.consolePedalOn(9) == 0 && !moves(), "after a load too");
    MP_CHECK(p.consolePedal(1).has_value(), "and the console keeps its pedal for other organs");
  }
};
ClearedSwellPedalTest g_clearedSwellPedal;

class ClearInListsTest final : public mp::test::Test {
public:
  ClearInListsTest() : Test("functional.midi.clear.lists", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan organ("mp-clear-lists", 1, 7156);
    Hands h(organ.odf);
    auto& p = h.proc;
    p.setSimpleMode(false, false);
    const auto rowOf = [](const MidiListPanel& list, K kind, mp::Id id) {
      for (size_t i = 0; i < list.rows().size(); ++i)
        if (list.rows()[i].kind == kind && list.rows()[i].id == id) return static_cast<int>(i);
      MP_CHECK(false, "the list has the control");
      return -1;
    };
    MidiListPanel stops(p, MidiListPanel::Of::OrganControls), buttons(p, MidiListPanel::Of::CombinationButtons);
    stops.setSize(700, 500);
    buttons.setSize(700, 500);

    map(p, K::Switch, 1101, 40, "F5");
    map(p, K::PlayerGeneral, 1, 41, "F6");
    stops.clear(rowOf(stops, K::Switch, 1101));
    buttons.clear(rowOf(buttons, K::PlayerGeneral, 1));
    MP_CHECK(mapped(p, K::Switch, 1101) == "0 0 0" && mapped(p, K::PlayerGeneral, 1) == "0 0 0",
             "Clear: " + mapped(p, K::Switch, 1101) + " and " + mapped(p, K::PlayerGeneral, 1));

    map(p, K::Switch, 1101, 40, "F5");
    map(p, K::PlayerGeneral, 1, 41, "F6");
    stops.clearAll();
    MP_CHECK(mapped(p, K::Switch, 1101) == "0 0 0" && mapped(p, K::PlayerGeneral, 1) == "1 1 1",
             "Clear all, of the organ's controls: " + mapped(p, K::Switch, 1101) + " and " + mapped(p, K::PlayerGeneral, 1));
    buttons.clearAll();
    MP_CHECK(mapped(p, K::PlayerGeneral, 1) == "0 0 0", "and of the combination buttons: " + mapped(p, K::PlayerGeneral, 1));
  }
};
ClearInListsTest g_clearInLists;

}  // namespace

#endif
