// Windows that stay open while the player learns elsewhere, plugs in a device
// or loads another organ: what they undo, learn and list is the organ's on
// the console, and what was changed just before a load or the end is kept.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_audio/SplitKeyboardHost.h"
#include "../src/mp_ui/CombinationsWindow.h"
#include "../src/mp_ui/ConsoleProfileWindow.h"
#include "../src/mp_ui/ConsoleProfiles.h"
#include "../src/mp_ui/ControllersWindow.h"
#include "../src/mp_ui/CouplersWindow.h"
#include "../src/mp_ui/LearnInTurnWindow.h"
#include "../src/mp_ui/Settings.h"
#include "../src/mp_ui/SplitKeyboardWindow.h"
#include "../src/mp_ui/StatisticsWindow.h"
#include "../src/mp_ui/TunerWindow.h"
#include "../src/mp_ui/Ui.h"
#include "../src/mp_ui/VirtualDisplaysWindow.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace {

using mp::test::Category;
using mp::test::control;
using mp::test::Hands;
using mp::test::noteOff;
using mp::test::noteOn;
using mp::test::SmallOrgan;
using mp::ui::ControllersPanel;
using K = mp::MidiTargetKind;

mp::MidiBinding on(mp::MidiSourceKind kind, int number, int device, mp::MidiTrigger trigger = mp::MidiTrigger::Toggle) {
  mp::MidiBinding b;
  b.source = {kind, 1, number, device};
  b.trigger = trigger;
  b.latching = trigger == mp::MidiTrigger::Toggle;
  return b;
}
mp::MidiBinding onNote(int number, int device, mp::MidiTrigger trigger = mp::MidiTrigger::Toggle) {
  return on(mp::MidiSourceKind::Note, number, device, trigger);
}
mp::MidiBinding onControl(int number, int device) { return on(mp::MidiSourceKind::ControlChange, number, device); }

mp::MidiSend light(int note, int high, const char* output) {
  mp::MidiSend s;
  s.kind = mp::MidiSourceKind::Note;
  s.channel = 1;
  s.number = note;
  s.high = high;
  s.device = output;
  return s;
}

// A control's buttons and lights, to compare them before and after.
std::string rowsOf(const mp::MasterpieceProcessor& p, K kind, mp::Id id) {
  std::string out;
  for (const auto* b : p.midiMap().bindingsFor(kind, id))
    out += std::to_string(static_cast<int>(b->source.kind)) + "/" + std::to_string(b->source.number) + " from " +
           std::to_string(b->source.deviceId) + " does " + std::to_string(static_cast<int>(b->trigger)) + ", ";
  for (const auto& s : p.midiMap().sendsFor(kind, id))
    out += "lights " + std::to_string(s.number) + " " + std::to_string(s.low) + ".." + std::to_string(s.high) + " on \"" +
           s.device + "\", ";
  return out;
}

int profileNamed(const std::vector<mp::DeviceProfile>& profiles, const std::string& name) {
  for (size_t i = 0; i < profiles.size(); ++i)
    if (profiles[i].name == name) return static_cast<int>(i);
  MP_CHECK(false, name + " has a device file");
  return -1;
}

// The APC mini: 64 pads on the notes 0 to 63, note 0 at the bottom left, and
// nine faders on the controllers 48 to 56.
struct ApcMini {
  std::vector<mp::DeviceProfile> profiles = ControllersPanel::loadProfiles();
  int index = profileNamed(profiles, "APC mini");
  const mp::DeviceProfile& profile = profiles[static_cast<size_t>(index)];
  size_t padOf(int note) const {
    for (size_t i = 0; i < profile.pads.size(); ++i)
      if (profile.pads[i].number == note) return i;
    return profile.pads.size();
  }
  const mp::DevicePad& pad(int note) const { return profile.pads[padOf(note)]; }
};

template <typename T>
void gather(juce::Component& c, std::vector<T*>& out) {
  for (auto* child : c.getChildren()) {
    if (auto* found = dynamic_cast<T*>(child)) out.push_back(found);
    gather(*child, out);
  }
}
template <typename T>
std::vector<T*> allIn(juce::Component& c) {
  std::vector<T*> out;
  gather(c, out);
  return out;
}

juce::TextButton* buttonNamed(juce::Component& c, const juce::String& text) {
  for (auto* b : allIn<juce::TextButton>(c))
    if (b->isVisible() && b->getButtonText() == text) return b;
  return nullptr;
}
void press(juce::Component& in, const juce::String& text) {
  auto* b = buttonNamed(in, text);
  MP_CHECK(b != nullptr && b->isEnabled(), "the button " + text.toStdString() + " is there");
  b->onClick();
}

// The windows' timers, until `done` says so: false after `ms`.
bool until(const std::function<bool()>& done, int ms = 5000) {
  for (int waited = 0; waited < ms; waited += 50) {
    juce::Thread::sleep(50);
    juce::Timer::callPendingTimersSynchronously();
    if (done()) return true;
  }
  return false;
}

class UndoOwnChangesTest final : public mp::test::Test {
public:
  UndoOwnChangesTest() : Test("functional.controllers.undo-own-changes", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan organ("mp-undo-own", 1, 7120);
    Hands h(organ.odf);
    auto& p = h.proc;
    const ApcMini apc;
    p.registerMidiDevice("APC mini");
    const int other = p.registerMidiDevice("Pedalboard");

    // The pad draws one stop and holds another, and lights red for both.
    // Another console sends the same note and has a light of its own on it, and
    // a manual sends its keys as they are.
    p.setObjectBindings(K::Switch, 1190, {onNote(0, 0, mp::MidiTrigger::EngageOnly)});
    p.setObjectBindings(K::Switch, 1191, {onNote(0, 0, mp::MidiTrigger::Momentary)});
    p.setObjectBindings(K::Switch, 1192, {onNote(0, other)});
    p.setObjectSends(K::Switch, 1190, {light(0, 3, "")});
    p.setObjectSends(K::Switch, 1191, {light(0, 3, "")});
    p.setObjectSends(K::Switch, 1192, {light(0, 127, "Pedalboard")});
    p.setObjectSends(K::Keyboard, 701, {light(0, 127, "Module")});
    const auto all = [&p] {
      std::string out;
      for (const mp::Id sw : {1190, 1191, 1192}) out += std::to_string(sw) + ": " + rowsOf(p, K::Switch, sw);
      return out + "manual: " + rowsOf(p, K::Keyboard, 701);
    };
    const auto before = all();

    ControllersPanel panel(p);
    panel.chooseProfile(apc.index);
    panel.selectPads({apc.padOf(0)});
    panel.assignSelected({K::PlayerGeneral, 1});
    MP_CHECK(apc.profile.targetOf(p.midiMap(), apc.pad(0)) == (mp::PadTarget{K::PlayerGeneral, 1}) && panel.canUndo(),
             "the pad works a general now");
    p.setObjectBindings(K::Switch, 1193, {onControl(20, 0)});
    panel.undo();
    MP_CHECK(rowsOf(p, K::PlayerGeneral, 1).empty(), "Undo takes it back");
    MP_CHECK(all() == before, "the pad works and lights what it did, and so do the others: " + all() + " against " + before);
    MP_CHECK(p.midiMap().bindingsFor(K::Switch, 1193).size() == 1, "a button learned in another window since stays");
    MP_CHECK(!panel.canUndo(), "and there is nothing more to undo");
  }
};
UndoOwnChangesTest g_undoOwnChanges;

class UndoNextOrganTest final : public mp::test::Test {
public:
  UndoNextOrganTest() : Test("functional.controllers.undo-next-organ", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan first("mp-undo-first", 1, 7121), second("mp-undo-second", 1, 7122);
    Hands h(first.odf);
    auto& p = h.proc;
    const ApcMini apc;
    ControllersPanel panel(p);
    panel.chooseProfile(apc.index);
    panel.selectPads({apc.padOf(0)});
    panel.assignSelected({K::Switch, 1190});
    MP_CHECK(panel.canUndo(), "a pad changed on the first organ");
    h.load(second.odf);
    p.setObjectBindings(K::Switch, 1101, {onControl(30, 0)});
    MP_CHECK(until([&] { return !panel.canUndo(); }, 2000), "nothing of it is left to undo on the next organ");
    panel.undo();
    MP_CHECK(p.midiMap().bindingsFor(K::Switch, 1101).size() == 1, "which keeps its own buttons");
    MP_CHECK(p.midiMap().bindingsFor(K::Switch, 1190).empty(), "and none of the first one's");
  }
};
UndoNextOrganTest g_undoNextOrgan;

class UndoFromOpeningTest final : public mp::test::Test {
public:
  UndoFromOpeningTest() : Test("functional.controllers.undo-from-opening", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan organ("mp-undo-opening", 1, 7123);
    Hands h(organ.odf);
    const ApcMini apc;
    mp::ui::ControllersWindow window(h.proc);
    window.setVisible(true);
    const auto panels = allIn<ControllersPanel>(window);
    MP_CHECK(panels.size() == 1, "the window has its page");
    auto& panel = *panels.front();
    panel.chooseProfile(apc.index);
    panel.selectPads({apc.padOf(0)});
    panel.assignSelected({K::Switch, 1190});
    MP_CHECK(panel.canUndo(), "a pad changed");
    window.setVisible(false);
    window.setVisible(true);
    MP_CHECK(!panel.canUndo(), "the window opened again begins anew");
    panel.selectPads({apc.padOf(1)});
    panel.assignSelected({K::Switch, 1191});
    panel.undo();
    MP_CHECK(h.proc.midiMap().bindingsFor(K::Switch, 1191).empty(), "its Undo takes back what came after");
    MP_CHECK(h.proc.midiMap().bindingsFor(K::Switch, 1190).size() == 1, "and keeps what came before");
  }
};
UndoFromOpeningTest g_undoFromOpening;

class ColoursKeepStopsTest final : public mp::test::Test {
public:
  ColoursKeepStopsTest() : Test("functional.controllers.colours-keep-stops", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan organ("mp-pad-colours", 1, 7124);
    Hands h(organ.odf);
    auto& p = h.proc;
    const ApcMini apc;
    p.setObjectBindings(K::Switch, 1190, {onNote(0, 0, mp::MidiTrigger::EngageOnly)});
    p.setObjectBindings(K::Switch, 1191, {onNote(0, 0, mp::MidiTrigger::Momentary)});
    p.setObjectBindings(K::Switch, 1192, {onNote(1, 0, mp::MidiTrigger::DisengageOnly)});
    p.setObjectSends(K::Switch, 1190, {light(0, 1, "")});
    p.setObjectSends(K::Switch, 1191, {light(0, 1, "")});
    p.setObjectSends(K::Switch, 1192, {light(1, 1, "")});

    ControllersPanel panel(p);
    panel.chooseProfile(apc.index);
    const auto swatches = allIn<mp::ui::ColourSwatches>(panel);
    MP_CHECK(swatches.size() == 2, "a colour for on and one for off");
    const auto does = [&p](mp::Id sw, mp::MidiTrigger trigger) {
      const auto rows = p.midiMap().bindingsFor(K::Switch, sw);
      return rows.size() == 1 && rows.front()->trigger == trigger;
    };
    const auto shows = [&p](mp::Id sw, int low, int high) {
      const auto rows = p.midiMap().sendsFor(K::Switch, sw);
      return rows.size() == 1 && rows.front().low == low && rows.front().high == high;
    };
    const auto all = [&p] {
      return rowsOf(p, K::Switch, 1190) + "| " + rowsOf(p, K::Switch, 1191) + "| " + rowsOf(p, K::Switch, 1192);
    };

    panel.selectPads({apc.padOf(0)});
    swatches[0]->onPick(5);
    swatches[1]->onPick(3);
    MP_CHECK(does(1190, mp::MidiTrigger::EngageOnly) && does(1191, mp::MidiTrigger::Momentary),
             "a new colour leaves the pad's two stops as they are: " + all());
    MP_CHECK(shows(1190, 3, 5) && shows(1191, 3, 5), "and both light in it: " + all());

    press(panel, "Copy colours");
    panel.selectPads({apc.padOf(1)});
    press(panel, "Paste colours");
    MP_CHECK(does(1192, mp::MidiTrigger::DisengageOnly) && shows(1192, 3, 5), "so do colours pasted on a pad: " + all());
  }
};
ColoursKeepStopsTest g_coloursKeepStops;

class FaderLearnedElsewhereTest final : public mp::test::Test {
public:
  FaderLearnedElsewhereTest() : Test("functional.controllers.fader-learned-elsewhere", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const auto shoe = [](int id, const char* name) {
      return "<ContinuousControl><ControlID>" + juce::String(id) + "</ControlID><Name>" + name +
             "</Name></ContinuousControl>";
    };
    const SmallOrgan organ("mp-fader-learned", 1, 7125, false, {},
                           "<ObjectList ObjectType=\"ContinuousControl\">" + shoe(9, "Swell shoe") +
                               shoe(10, "Choir shoe") + "</ObjectList>");
    Hands h(organ.odf);
    auto& p = h.proc;
    const ApcMini apc;
    const auto& fader = apc.profile.faders.front();
    const int device = p.registerMidiDevice("APC mini"), other = p.registerMidiDevice("Pedalboard");
    const auto works = [&] { return apc.profile.controlOf(p.midiMap(), fader); };
    const auto rows = [&p](mp::Id control) { return p.midiMap().bindingsFor(K::ContinuousControl, control).size(); };

    p.setObjectBindings(K::ContinuousControl, 10, {onControl(fader.number, other)});
    MP_CHECK(works() == 0, "another console's shoe is not the fader's");
    p.setObjectBindings(K::ContinuousControl, 9, {onControl(fader.number, device)});
    MP_CHECK(works() == 9, "a fader learned in another window shows what it works");
    ControllersPanel panel(p);
    panel.chooseProfile(apc.index);
    panel.selectFader(0);
    press(panel, "Clear");
    MP_CHECK(works() == 0 && rows(9) == 0, "and Clear frees it");
    MP_CHECK(rows(10) == 1, "the other console's shoe stays");

    p.setObjectBindings(K::ContinuousControl, 9, {onControl(fader.number, device)});
    p.assignDeviceFader(apc.profile, fader, 10, {});
    MP_CHECK(works() == 10 && rows(9) == 0, "another control takes its place");
  }
};
FaderLearnedElsewhereTest g_faderLearnedElsewhere;

class FindOnDeviceTest final : public mp::test::Test {
public:
  FindOnDeviceTest() : Test("functional.controllers.find", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan first("mp-find-first", 1, 7126), second("mp-find-second", 1, 7127);
    Hands h(first.odf);
    auto& p = h.proc;
    const ApcMini apc;
    const int device = p.registerMidiDevice("APC mini"), other = p.registerMidiDevice("Pedalboard");
    ControllersPanel panel(p);
    panel.chooseProfile(apc.index);
    panel.setVisible(true);
    panel.addToDesktop(0);
    auto* find = buttonNamed(panel, "Find on device");
    auto* assign = buttonNamed(panel, "Assign...");
    MP_CHECK(find != nullptr && assign != nullptr && panel.isShowing(), "the window is open");
    const auto found = [&] { return assign->isEnabled(); };
    const auto waits = [&] { return p.midiListening(); };
    const auto ended = [&] { return find->getButtonText() == "Find on device" && !p.midiListening(); };

    find->onClick();
    MP_CHECK(waits() && !found(), "Find waits for a pad");
    h.from(other, {noteOn(1, 1), noteOff(1, 1)});
    MP_CHECK(!until(found, 700), "a key of another console selects none");
    MP_CHECK(until(waits), "and the wait goes on");
    h.from(device, {control(1, 100, 5)});
    MP_CHECK(!until(found, 700) && until(waits), "so it does after a knob that is not on the drawing");
    h.from(device, {noteOn(1, 1), noteOff(1, 1)});
    MP_CHECK(until(found), "a pad of the device is selected");
    MP_CHECK(until(ended), "which ends the wait");

    panel.selectPads({});
    find->onClick();
    MP_CHECK(waits(), "Find waits again");
    h.load(second.odf);
    MP_CHECK(until(ended), "the next organ ends the wait, and the button says so");

    find->onClick();
    panel.setVisible(false);
    MP_CHECK(until(ended), "and so does a window put away");
  }
};
FindOnDeviceTest g_findOnDevice;

class DevicesAppearTest final : public mp::test::Test {
public:
  DevicesAppearTest() : Test("functional.controllers.devices-appear", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan organ("mp-devices-appear", 1, 7128);
    Hands h(organ.odf);
    auto& p = h.proc;
    ControllersPanel panel(p);
    panel.setVisible(true);
    panel.addToDesktop(0);
    const auto boxes = allIn<juce::ComboBox>(panel);
    MP_CHECK(boxes.size() == 2 && panel.isShowing(), "the window has its two lists");
    auto &device = *boxes[0], &output = *boxes[1];
    const auto lists = [](const juce::ComboBox& box, const juce::String& text) {
      for (int i = 0; i < box.getNumItems(); ++i)
        if (box.getItemText(i) == text) return true;
      return false;
    };
    MP_CHECK(!lists(output, "APC mini"), "no device yet");
    p.setMidiOutputPortsForTest({{"APC mini", "APC mini"}, {"Synth", "Synth"}});
    MP_CHECK(until([&] { return lists(output, "APC mini") && lists(device, "APC mini  (APC mini)"); }),
             "a device plugged in while the window is open is listed");
    MP_CHECK(device.getText() == "APC mini  (APC mini)" && output.getText() == "APC mini",
             "and shown, as nothing was chosen: " + device.getText().toStdString() + " on " + output.getText().toStdString());

    for (int i = 0; i < output.getNumItems(); ++i)
      if (output.getItemText(i) == "Synth") output.setSelectedItemIndex(i, juce::sendNotificationSync);
    p.setMidiOutputPortsForTest({{"APC mini", "APC mini"}, {"Module", "Module"}});
    MP_CHECK(until([&] { return lists(output, "Module"); }), "the lists follow");
    MP_CHECK(output.getText() == "Synth", "an output the player chose stays chosen while it is unplugged: " +
                                              output.getText().toStdString());
  }
};
DevicesAppearTest g_devicesAppear;

class TwoListenersTest final : public mp::test::Test {
public:
  TwoListenersTest() : Test("functional.midi.two-listeners", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan organ("mp-two-listeners", 1, 7129);
    Hands h(organ.odf);
    auto& p = h.proc;
    ControllersPanel panel(p);
    auto* find = buttonNamed(panel, "Find on device");
    MP_CHECK(find != nullptr, "the window finds pads");
    find->onClick();
    MP_CHECK(p.midiListening(), "it waits for one");
    p.beginMidiListen();
    find->onClick();
    MP_CHECK(p.midiListening(), "a window that asked after it still waits when it gives up");
    p.cancelMidiListen();
    MP_CHECK(!p.midiListening(), "until its own wait ends");
  }
};
TwoListenersTest g_twoListeners;

class PedalLearnEndsTest final : public mp::test::Test {
public:
  PedalLearnEndsTest() : Test("functional.midi.pedal-learn-ends-with-settings", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    p.setSimpleMode(false, false);
    juce::AudioDeviceManager devices;
    {
      mp::ui::SettingsWindow window(p, &devices);
      window.setSize(960, 600);
      window.showTab("Pedals");
      press(window, "Learn");
      MP_CHECK(p.midiListening(), "Learn waits for the pedal");
    }
    MP_CHECK(!p.midiListening(), "and not once the window is closed");
  }
};
PedalLearnEndsTest g_pedalLearnEnds;

// Learn MIDI in turn: a tab that waits has given up its mapping.
class LearnInTurnNextOrganTest final : public mp::test::Test {
public:
  LearnInTurnNextOrganTest() : Test("functional.ui.learn-in-turn-next-organ", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan first("mp-turn-first", 2, 7130), second("mp-turn-second", 2, 7131);
    Hands h(first.odf);
    auto& p = h.proc;
    const int console = p.registerMidiDevice("Console");
    const auto file = p.midiMapFileFor(first.odf);
    mp::ui::LearnInTurnPanel panel(p);
    MP_CHECK(panel.rowCount() >= 2, "the organ's stops: " + std::to_string(panel.rowCount()));
    const mp::Id tab = panel.row(0).switchId;
    const auto rows = [&] { return p.midiMap().bindingsFor(K::Switch, tab).size(); };
    const auto saved = [&] { return file.loadFileAsString().contains("cc 1 30 switch"); };

    p.setObjectBindings(K::Switch, tab, {onControl(30, console)});
    p.saveMidiMap();
    MP_CHECK(rows() == 1 && saved(), "the first tab has a mapping");
    panel.start(0);
    MP_CHECK(rows() == 0, "it waits without one");
    p.saveMidiMap();
    panel.stop();
    MP_CHECK(rows() == 1, "Stop gives it back");
    MP_CHECK(saved(), "and the organ's file has it, whatever was saved meanwhile");

    panel.start(0);
    h.load(second.odf);
    panel.rebuild();
    MP_CHECK(rows() == 0, "a tab that waited while another organ loaded gives its mapping to no tab of that one");
    MP_CHECK(panel.currentRow() == -1 && !p.midiMap().learning(), "and the run is over");
  }
};
LearnInTurnNextOrganTest g_learnInTurnNextOrgan;

class LearnInTurnQuestionTest final : public mp::test::Test {
public:
  LearnInTurnQuestionTest() : Test("functional.ui.learn-in-turn-question", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan organ("mp-turn-question", 2, 7132);
    Hands h(organ.odf);
    auto& p = h.proc;
    const int console = p.registerMidiDevice("Console");
    p.setAskOnLearnConflict(true);
    for (const int n : {1, 2}) p.setObjectBindings(K::PlayerGeneral, n, {onControl(39 + n, console)});
    mp::ui::LearnInTurnPanel panel(p);
    MP_CHECK(panel.rowCount() >= 2, "the organ's stops: " + std::to_string(panel.rowCount()));
    const auto rows = [&](int row) { return p.midiMap().bindingsFor(K::Switch, panel.row(row).switchId).size(); };
    const auto pressed = [&](int number) {
      h.from(console, {control(1, number, 127), control(1, number, 0)});
      p.serviceMidiRequests();
      panel.poll();
    };
    using Choice = mp::MasterpieceProcessor::LearnChoice;

    panel.start(0);
    pressed(40);
    MP_CHECK(p.learnConflict() != nullptr, "the program asks about a button that works a general");
    MP_CHECK(panel.currentRow() == 0, "the tab waits for the answer");
    p.resolveLearnConflict(Choice::KeepBoth);
    panel.poll();
    MP_CHECK(panel.currentRow() == 1 && rows(0) == 1, "Keep both, and the next tab has its turn");
    MP_CHECK(p.midiMap().bindingsFor(K::PlayerGeneral, 1).size() == 1, "the general keeps the button too");

    pressed(41);
    MP_CHECK(p.learnConflict() != nullptr && panel.currentRow() == 1, "asked again");
    p.resolveLearnConflict(Choice::Cancel);
    panel.poll();
    MP_CHECK(panel.currentRow() == -1 && rows(1) == 0, "Cancel ends the run");
    p.setAskOnLearnConflict(false);
  }
};
LearnInTurnQuestionTest g_learnInTurnQuestion;

class MatchesNextOrganTest final : public mp::test::Test {
public:
  MatchesNextOrganTest() : Test("functional.ui.matches-next-organ", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan first("mp-matches-first", 1, 7133), second("mp-matches-second", 1, 7134);
    const auto name = [](const SmallOrgan& organ, const char* stop) {
      organ.odf.replaceWithText(
          organ.odf.loadFileAsString().replace("<Name>S901</Name>", "<Name>" + juce::String(stop) + "</Name>"));
    };
    name(first, "Gedackt 8");
    name(second, "Viola 8");
    // A console with one tab, near to both by sound: each asks before it is
    // mapped.
    mp::ConsoleProfile profile;
    profile.name = "My console";
    mp::ConsoleTab tab;
    tab.label = "Diapason 8";
    profile.tabs = {tab};
    auto row = onControl(20, profile.messages.devices().claim("Console"));
    row.targetKind = K::Switch;
    row.targetId = mp::ConsoleProfile::targetOf(0);
    profile.messages.bind(row);
    const auto file = mp::ui::newConsoleProfileFile("My console");
    MP_CHECK(mp::ui::saveConsoleProfile(file, profile), "the profile is saved");
    mp::ui::setActiveConsoleProfile(file);

    Hands h(first.odf);
    mp::ui::MasterpieceEditor editor(h.proc);
    editor.setSize(1000, 700);
    const auto offered = [] {
      for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i)
        if (auto* w = dynamic_cast<mp::ui::ProfileMatchWindow*>(juce::TopLevelWindow::getTopLevelWindow(i))) {
          juce::String out;
          for (int m = 0; m < w->panel().matchCount(); ++m) out << w->panel().controlText(m) << "|";
          return out;
        }
      return juce::String("no window");
    };
    editor.organLoadedForTest();
    MP_CHECK(offered().contains("Gedackt"), "the first organ's stop is offered: " + offered().toStdString());
    h.load(second.odf);
    editor.organLoadedForTest();
    MP_CHECK(offered().contains("Viola"), "then the second one's: " + offered().toStdString());
    h.load(first.odf);
    editor.organLoadedForTest();
    MP_CHECK(offered().contains("Gedackt") && !offered().contains("Viola"),
             "and back on the first organ its own again: " + offered().toStdString());
  }
};
MatchesNextOrganTest g_matchesNextOrgan;

// What the main window's timer had not written yet when the next organ was
// asked for, or the program closed.
class SavedBeforeLoadTest final : public mp::test::Test {
public:
  SavedBeforeLoadTest() : Test("functional.settings.saved-before-load", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan first("mp-saved-first", 1, 7135), second("mp-saved-second", 1, 7136);
    Hands h(first.odf);
    auto& p = h.proc;
    const int console = p.registerMidiDevice("Console");
    const auto general = [&p](const juce::File& odf, int n) {
      return p.combinationFileFor(odf).loadFileAsString().contains("player general " + juce::String(n) + " s901");
    };
    const auto split = [&p](const juce::File& odf) { return p.organFile(odf, "split", ".mpsplit"); };
    const auto store = [&p](int n) {
      p.setCaptureMode(true);
      p.pressGeneral(n);
      p.setCaptureMode(false);
    };
    // A button of the console steps the split keyboard through its layouts.
    auto& host = p.splitKeyboard();
    host.setEnabled(true);
    host.learn(static_cast<int>(mp::split::Control::Next));
    h.from(console, {control(1, 90, 127), control(1, 90, 0)});
    host.service();

    auto editor = std::make_unique<mp::ui::MasterpieceEditor>(p);
    editor->setSize(1000, 700);
    editor->organLoadedForTest();
    split(first.odf).deleteFile();
    split(second.odf).deleteFile();
    store(1);
    h.from(console, {control(1, 90, 127), control(1, 90, 0)});
    MP_CHECK(!general(first.odf, 1) && !split(first.odf).existsAsFile(), "a general and a layout not written yet");
    const int loads = p.organLoads();
    editor->loadOrgan(second.odf);
    for (int i = 0; i < 12000 && (p.organLoads() == loads || p.organLoading()); ++i) juce::Thread::sleep(10);
    MP_CHECK(p.loadedOrganFile() == second.odf, "the next organ loads");
    MP_CHECK(general(first.odf, 1), "the general is in the file of the organ it was stored on");
    MP_CHECK(split(first.odf).existsAsFile(), "and so is the layout");
    editor->organLoadedForTest();
    editor->tickForTest();
    MP_CHECK(!split(second.odf).existsAsFile(), "which the next organ does not take over");

    for (const auto& s : p.stopList()) p.setStopEngaged(s.stopId, true);
    store(2);
    MP_CHECK(!general(second.odf, 2), "a general stored in the last moment");
    editor.reset();
    MP_CHECK(general(second.odf, 2), "is written as the program closes");
  }
};
SavedBeforeLoadTest g_savedBeforeLoad;

// Two organs loaded in turn while every window that stays open over a load
// shows the one before, its timers running and its pictures drawn. The
// checkers of memory and threads look here.
class WindowsWhileLoadingTest final : public mp::test::Test {
public:
  WindowsWhileLoadingTest() : Test("functional.ui.windows-while-loading", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan first("mp-open-first", 3, 7137), second("mp-open-second", 2, 7138);
    Hands h(first.odf);
    auto& p = h.proc;
    p.setVirtualDisplays(true);
    mp::ui::MasterpieceEditor editor(p);
    editor.setSize(1000, 700);
    editor.organLoadedForTest();
    mp::ui::CombinationsWindow combinations(p);
    mp::ui::CouplersWindow couplers(p);
    mp::ui::ControllersWindow controllers(p);
    mp::ui::LearnInTurnWindow learn(p);
    mp::ui::TunerWindow tuner(p);
    mp::ui::StatisticsWindow statistics(p);
    mp::ui::SplitKeyboardWindow split(p);
    mp::ui::VirtualDisplaysWindow displays(p);
    const std::vector<juce::DocumentWindow*> windows{&combinations, &couplers,   &controllers, &learn,
                                                     &tuner,        &statistics, &split,       &displays};
    for (auto* w : windows) w->setVisible(true);
    const auto look = [&] {
      juce::Timer::callPendingTimersSynchronously();
      for (auto* w : windows) (void)w->createComponentSnapshot(w->getLocalBounds());
    };
    for (int round = 0; round < 6; ++round) {
      learn.panel().start(0);
      const auto& next = round % 2 == 0 ? second : first;
      const int loads = p.organLoads();
      editor.loadOrgan(next.odf);
      const auto end = juce::Time::getMillisecondCounter() + 120000u;
      while ((p.organLoads() == loads || p.organLoading()) && juce::Time::getMillisecondCounter() < end) look();
      MP_CHECK(p.loadedOrganFile() == next.odf, "the next organ loads under the open windows");
      editor.organLoadedForTest();
      combinations.panel().rebuild();
      couplers.panel().rebuild();
      learn.panel().rebuild();
      h.run(8);
      look();
    }
  }
};
WindowsWhileLoadingTest g_windowsWhileLoading;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
