// The console when the program ends, and what a right-click menu says a
// control is mapped to before its Clear.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "Lamps.h"

#include "../src/mp_audio/SplitKeyboardHost.h"
#include "../src/mp_ui/MidiEventDialog.h"

#include <string>

namespace {

using mp::OrganNetwork;
using mp::test::Category;
using mp::test::control;
using mp::test::Lit;
using mp::test::onBothNetworks;
using mp::test::SmallOrgan;
using K = mp::MidiTargetKind;
using Source = mp::MidiSourceKind;

mp::MidiBinding button(int note) {
  mp::MidiBinding b;
  b.source = {Source::Note, 1, note, 0};
  return b;
}
mp::MidiSend light(int note, int high) {
  mp::MidiSend s;
  s.kind = Source::Note;
  s.channel = 1;
  s.number = note;
  s.high = high;
  return s;
}

class LampsAtQuitTest final : public mp::test::Test {
public:
  LampsAtQuitTest() : Test("functional.midi.lamps.quit", Category::Functional) {}
  void run() override {
    const SmallOrgan organ("mp-lamps-quit", 1, 7157);
    onBothNetworks([&](OrganNetwork::Kind network, const std::string& which) {
      Lit h(organ.odf, network);
      auto& p = h.proc;
      // One of each: a light of its own, a button that shows its stop, the
      // split keyboard's, and the lamp of an organ that is ready.
      MP_CHECK(p.setReadyLampMessages("b0 15 7f", "b0 15 00"), "the ready lamp has its messages");
      p.setObjectSends(K::Switch, 1190, {light(40, 21)});
      p.setObjectBindings(K::Switch, 1191, {button(41)});
      p.setSwitchEngaged(1190, true);
      p.setSwitchEngaged(1191, true);
      const int pads = p.registerMidiDevice("Pads");
      p.splitKeyboard().learn(static_cast<int>(mp::split::Control::Toggle));
      h.run(1);
      h.from(pads, {control(1, 20, 127)});
      p.splitKeyboard().service();  // as the window's timer does
      p.splitKeyboard().setEnabled(true);
      h.run(4);
      const auto cc = Source::ControlChange;
      MP_CHECK(h.lamps.of(40) == 21 && h.lamps.of(41) == 127 && h.lamps.of(20, cc) == 127 && h.lamps.of(21, cc) == 127,
               "the console is lit:" + h.lamps.log() + which);
      h.lamps.forget();
      p.putOutLamps();
      MP_CHECK(h.lamps.of(40) == 0 && h.lamps.of(41) == 0 && h.lamps.of(20, cc) == 0 && h.lamps.of(21, cc) == 0,
               "the program ends, and it is dark:" + h.lamps.log() + which);
      MP_CHECK(h.lamps.sent(40) == 1 && h.lamps.sent(41) == 1 && h.lamps.sent(20, cc) == 1 && h.lamps.sent(21, cc) == 1,
               "each sent once:" + h.lamps.log() + which);
      h.lamps.forget();
      p.putOutLamps();
      MP_CHECK(h.lamps.log().empty(), "and nothing is left to put out:" + h.lamps.log() + which);
      p.splitKeyboard().setEnabled(false);
    });
  }
};
LampsAtQuitTest g_lampsAtQuit;

class MappingsMenuTest final : public mp::test::Test {
public:
  MappingsMenuTest() : Test("functional.ui.mappings-in-menus", Category::Functional) {}
  void run() override {
    const auto lines = [](const mp::MidiMap& map, bool& any) {
      juce::PopupMenu menu;
      any = mp::ui::MidiEventDialog::addMappings(menu, map, K::ScoreCommand, 1);
      juce::StringArray out;
      for (juce::PopupMenu::MenuItemIterator it(menu); it.next();) out.add(it.getItem().text);
      return out;
    };
    mp::MidiMap map;
    bool any = true;
    auto l = lines(map, any);
    MP_CHECK(!any && l.size() == 1 && l[0] == "Not mapped", "nothing: " + l.joinIntoString(" | ").toStdString());
    mp::KeyShortcut key;
    key.key = "F5";
    map.setShortcutsFor(K::ScoreCommand, 1, {key});
    l = lines(map, any);
    MP_CHECK(any && l.size() == 1 && l[0].contains("F5"), "a computer key alone: " + l.joinIntoString(" | ").toStdString());
    map.setSendsFor(K::ScoreCommand, 1, {light(40, 21)});
    map.setBindingsFor(K::ScoreCommand, 1, {button(41)});
    l = lines(map, any);
    MP_CHECK(any && l.size() == 3 && l[0].contains("41") && l[1].contains("40") && l[2].contains("F5"),
             "the button, its light and the key: " + l.joinIntoString(" | ").toStdString());
  }
};
MappingsMenuTest g_mappingsMenu;

}  // namespace

#endif
