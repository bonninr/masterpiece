// The organ worked from other screens: a key plays its own manual, every type
// of value can be followed, pistons added later are listed, and a button
// pressed on a page that goes away is let go.
#ifdef MP_TEST_HAS_API
#include "SmallOrgan.h"

#include "../src/mp_api/ConsolePages.h"
#include "../src/mp_api/ControlModel.h"
#include "../src/mp_api/OscTransport.h"
#include "../src/mp_api/SysexCodec.h"
#include "../src/mp_api/SysexTransport.h"
#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_ui/Ui.h"

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

namespace {

using mp::test::Category;
using namespace mp::api;

mp::MidiMap::KeyboardBinding row(mp::Id keyboard, int channel, int device) {
  mp::MidiMap::KeyboardBinding b;
  b.deviceId = device;
  b.channel = channel;
  b.keyboardId = keyboard;
  return b;
}

void setRows(mp::MasterpieceProcessor& proc, const std::vector<mp::MidiMap::KeyboardBinding>& rows) {
  proc.editMidiMap([&](mp::MidiMap& map) {
    map.clearKeyboardBindings();
    for (const auto& r : rows) map.addKeyboardBinding(r);
  });
}

// Two consoles on channel 1, each playing a manual of its own: a message with
// no console on that channel plays neither.
void twoConsoles(mp::MasterpieceProcessor& proc) {
  setRows(proc, {row(701, 1, proc.registerMidiDevice("Lower console")), row(702, 1, proc.registerMidiDevice("Upper console"))});
}

// One console without a pedal, on the channel the organ gives its first
// manual: no channel is left for that one.
void noChannelForTheFirst(mp::MasterpieceProcessor& proc) { setRows(proc, {row(702, 1, mp::MidiDeviceMap::kAnyDevice)}); }

class KeyOnItsManualTest final : public mp::test::Test {
public:
  KeyOnItsManualTest() : Test("functional.api.changes.key-on-its-manual", Category::Functional) {}
  void run() override {
    const mp::test::SmallOrgan organ("mp-network-keys", 2, 7110);
    mp::test::Hands h(organ.odf);
    ControlModel m(h.proc);
    const auto press = [&](int keyboard, int note, int value) {
      int v = value;
      MP_CHECK(m.set(Type::Note, keyboard * 128 + note, v) == Error::None, "the key is taken");
      h.run(2);
    };
    const auto plays = [&](const std::string& with) {
      for (const int keyboard : {0, 1}) {
        const std::string which = "manual " + std::to_string(keyboard + 1) + with;
        press(keyboard, 45, 1);
        MP_CHECK(h.proc.keyDownOnKeyboard(701 + keyboard, 45), "a key plays " + which);
        MP_CHECK(!h.proc.keyDownOnKeyboard(702 - keyboard, 45), "and the other one stays still, " + which);
        press(keyboard, 45, 0);
        MP_CHECK(!h.proc.keyDownOnKeyboard(701 + keyboard, 45) && h.silent(), "and is let go, " + which);
      }
    };
    plays(" as the organ has it");
    twoConsoles(h.proc);
    plays(" with two consoles on one channel");
    noChannelForTheFirst(h.proc);
    plays(" with one channel for the second alone");

    // The channels change under a key held: it is let go where it went down.
    setRows(h.proc, {});
    press(1, 50, 1);
    MP_CHECK(h.proc.keyDownOnKeyboard(702, 50), "a key is held");
    setRows(h.proc, {row(702, 9, mp::MidiDeviceMap::kAnyDevice)});
    press(1, 50, 0);
    MP_CHECK(h.silent(), "its release ends it after its manual was moved, voices: " + std::to_string(h.voices()));
  }
};
KeyOnItsManualTest g_keyOnItsManual;

class KeyStripTest final : public mp::test::Test {
public:
  KeyStripTest() : Test("functional.ui.key-strip-manual", Category::Functional) {}
  void run() override {
    const juce::ScopedJuceInitialiser_GUI gui;
    const mp::test::SmallOrgan organ("mp-key-strip", 2, 7111);
    mp::test::Hands h(organ.odf);
    mp::ui::MasterpieceEditor editor(h.proc);
    editor.setVisible(true);
    editor.organLoadedForTest();

    juce::MidiKeyboardComponent* strip = nullptr;
    juce::ComboBox* manuals = nullptr;
    for (auto* c : editor.getChildren()) {
      if (auto* keys = dynamic_cast<juce::MidiKeyboardComponent*>(c)) strip = keys;
      if (auto* box = dynamic_cast<juce::ComboBox*>(c); box != nullptr && box->indexOfItemId(701) >= 0) manuals = box;
    }
    MP_CHECK(strip != nullptr && manuals != nullptr, "the strip of keys and its manuals are there");

    // A key of the strip, as the mouse plays it: a window that is on no screen
    // finds no key under the pointer.
    const auto mouse = [&] {
      const juce::Point<float> p;
      const auto now = juce::Time::getCurrentTime();
      return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p,
                              juce::ModifierKeys::leftButtonModifier, juce::MouseInputSource::defaultPressure, 0.0f,
                              0.0f, 0.0f, 0.0f, strip, strip, now, p, now, 1, false);
    };
    const auto press = [&] {
      if (strip->mouseDownOnKey(45, mouse())) h.proc.keyboardState().noteOn(strip->getMidiChannel(), 45, 0.8f);
    };
    const auto letGo = [&] {
      strip->mouseUp(mouse());
      h.proc.keyboardState().noteOff(strip->getMidiChannel(), 45, 0.0f);
    };
    const auto plays = [&](const std::string& with) {
      for (const int keyboard : {701, 702}) {
        const std::string which = "manual " + std::to_string(keyboard - 700) + with;
        manuals->setSelectedId(keyboard, juce::sendNotificationSync);
        editor.tickForTest();
        press();
        h.run(2);
        MP_CHECK(h.proc.keyDownOnKeyboard(keyboard, 45), "the strip plays " + which);
        MP_CHECK(!h.proc.keyDownOnKeyboard(1403 - keyboard, 45), "and not the other one, " + which);
        letGo();
        h.run(2);
        MP_CHECK(!h.proc.keyDownOnKeyboard(keyboard, 45) && h.silent(), "and lets it go, " + which);
      }
    };
    plays(" as the organ has it");
    twoConsoles(h.proc);
    plays(" with two consoles on one channel");
    noChannelForTheFirst(h.proc);
    plays(" with one channel for the second alone");
  }
};
KeyStripTest g_keyStrip;

class EveryTypeFollowedTest final : public mp::test::Test {
public:
  EveryTypeFollowedTest() : Test("functional.api.changes.every-type", Category::Functional) {}
  void run() override {
    const mp::test::SmallOrgan organ("mp-network-types", 1, 7112);
    mp::test::Hands h(organ.odf);
    ControlModel m(h.proc);
    const auto move = [&](int value) {
      int v = value;
      MP_CHECK(m.set(Type::Pan, 0, v) == Error::None && v == value, "the rank's pan moves");
      v = value > 0 ? 1 : 0;
      MP_CHECK(m.set(Type::Mute, 0, v) == Error::None, "and its mute button");
    };

    // OSC: a subscription that names no type is for every type.
    OscTransport osc(h.proc);
    std::vector<juce::String> heard;
    osc.onSend = [&](const juce::OSCMessage& msg) { heard.push_back(msg.getAddressPattern().toString()); };
    osc.pollNow();
    osc.handle(juce::OSCMessage(juce::OSCAddressPattern("/mp/subscribe")));
    osc.pollNow();
    heard.clear();
    move(40);
    osc.pollNow();
    const auto has = [&](const char* address) { return std::count(heard.begin(), heard.end(), juce::String(address)) == 1; };
    MP_CHECK(has("/mp/pans/0"), "OSC tells of the pan");
    MP_CHECK(has("/mp/mutes/0"), "and of the mute button");

    // SysEx: three bytes reach the first 21 types, a fourth the others.
    std::vector<sysex::Message> sent;
    SysexTransport sys(h.proc, [&](const juce::MidiMessage& msg) {
      sysex::Message r;
      if (sysex::parse(msg.getRawData(), static_cast<size_t>(msg.getRawDataSize()), r)) sent.push_back(r);
    });
    const auto ask = [&](Op op, std::vector<uint8_t> payload) {
      sysex::Message q;
      q.op = op;
      q.sequence = 1;
      q.payload = std::move(payload);
      const auto bytes = sysex::build(q);
      sent.clear();
      sys.handle(juce::MidiMessage(bytes.data(), static_cast<int>(bytes.size())));
      return sent.empty() ? std::vector<uint8_t>{} : sent.back().payload;
    };
    sys.pollNow();
    const std::vector<uint8_t> first{0x7F, 0x7F, 0x7F}, every{0x7F, 0x7F, 0x7F, 0x7F};
    MP_CHECK(ask(Op::Subscribe, first) == first, "a mask of three bytes is answered as before");
    MP_CHECK(ask(Op::Subscribe, every) == every, "a mask of four bytes reaches every type");
    sys.pollNow();
    sent.clear();
    move(-30);
    sys.pollNow();
    const bool pan = std::any_of(sent.begin(), sent.end(), [](const sysex::Message& s) {
      return s.op == Op::Event && s.payload.size() == 6 && s.payload[0] == static_cast<uint8_t>(Type::Pan) &&
             sysex::getValue(&s.payload[3]) == -30;
    });
    MP_CHECK(pan, "SysEx tells of the pan");
  }
};
EveryTypeFollowedTest g_everyTypeFollowed;

class MoreDivisionalsTest final : public mp::test::Test {
public:
  MoreDivisionalsTest() : Test("functional.api.changes.more-divisionals", Category::Functional) {}
  void run() override {
    const mp::test::SmallOrgan organ("mp-network-divisionals", 2, 7113);
    mp::test::Hands h(organ.odf);
    ControlModel m(h.proc);
    h.proc.setPlayerPistonCounts(10, 5);
    Error e = Error::None;
    const int before = m.count(Type::Divisional);
    MP_CHECK(before > 0 && before % 5 == 0, "five pistons a division, got " + std::to_string(before));
    const auto name = [&](int index) { return m.describe(Type::Divisional, index, e)["name"].toString(); };
    const juce::String first = name(0), last = name(before - 1);

    h.proc.setPlayerPistonCounts(10, 8);
    MP_CHECK(m.count(Type::Divisional) == before / 5 * 8,
             "the pistons added are listed, got " + std::to_string(m.count(Type::Divisional)));
    MP_CHECK(name(0) == first && name(before - 1) == last, "those there before keep their places");
    MP_CHECK(name(before).endsWith(" 6"), "the sixth comes after them, got " + name(before).toStdString());
    int v = 0;
    MP_CHECK(m.get(Type::Divisional, before, v, e) && m.press(Type::Divisional, before) == Error::None,
             "and it can be read and pressed");
  }
};
MoreDivisionalsTest g_moreDivisionals;

// An organ with a momentary button drawn on the first of five pages.
class FivePages {
public:
  FivePages() : organ("mp-network-pages", 1, 7114, false, buttonRow(), lists()) {
    const auto pkg = organ.root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    for (const char* name : {"in.png", "out.png", "back.png"}) {
      const juce::Image img(juce::Image::RGB, 40, 60, true);
      juce::FileOutputStream out(pkg.getChildFile(name));
      juce::PNGImageFormat().writeImageToStream(img, out);
    }
  }
  mp::test::SmallOrgan organ;

private:
  static juce::String buttonRow() {
    return "<Switch><SwitchID>1200</SwitchID><Name>Bell</Name><Latching>N</Latching><Clickable>Y</Clickable>"
           "<Disp_ImageSetInstanceID>20</Disp_ImageSetInstanceID><Disp_ImageSetIndexEngaged>2</Disp_ImageSetIndexEngaged>"
           "<Disp_ImageSetIndexDisengaged>1</Disp_ImageSetIndexDisengaged></Switch>";
  }
  static juce::String lists() {
    juce::String pages, instances;
    const auto instance = [&](int id, int set, int page, int layer) {
      instances << "<ImageSetInstance><ImageSetInstanceID>" << id << "</ImageSetInstanceID><Name>I" << id
                << "</Name><ImageSetID>" << set << "</ImageSetID><DefaultImageIndexWithinSet>1</DefaultImageIndexWithinSet>"
                << "<DisplayPageID>" << page << "</DisplayPageID><ScreenLayerNumber>" << layer << "</ScreenLayerNumber>"
                << "<LeftXPosPixels>0</LeftXPosPixels><TopYPosPixels>0</TopYPosPixels></ImageSetInstance>";
    };
    for (int p = 1; p <= 5; ++p) {
      pages << "<DisplayPage><PageID>" << p << "</PageID><Name>Page " << p << "</Name></DisplayPage>";
      instance(20 + p, 11, p, 1);
    }
    instance(20, 10, 1, 5);
    const auto set = [](int id, const char* name) {
      return "<ImageSet><ImageSetID>" + juce::String(id) + "</ImageSetID><Name>" + name +
             "</Name><InstallationPackageID>1</InstallationPackageID><ImageWidthPixels>40</ImageWidthPixels>"
             "<ImageHeightPixels>60</ImageHeightPixels></ImageSet>";
    };
    const auto element = [](int id, int index, const char* file) {
      return "<ImageSetElement><ImageSetID>" + juce::String(id) + "</ImageSetID><ImageIndexWithinSet>" + juce::String(index) +
             "</ImageIndexWithinSet><BitmapFilename>" + file + "</BitmapFilename></ImageSetElement>";
    };
    return "<ObjectList ObjectType=\"DisplayPage\">" + pages + "</ObjectList><ObjectList ObjectType=\"ImageSet\">" +
           set(10, "Knob") + set(11, "Back") + "</ObjectList><ObjectList ObjectType=\"ImageSetElement\">" +
           element(10, 1, "in.png") + element(10, 2, "out.png") + element(11, 1, "back.png") +
           "</ObjectList><ObjectList ObjectType=\"ImageSetInstance\">" + instances + "</ObjectList>";
  }
};

class PressLeftTest final : public mp::test::Test {
public:
  PressLeftTest() : Test("functional.api.changes.press-left", Category::Functional) {}
  void run() override {
    const juce::ScopedJuceInitialiser_GUI gui;
    const FivePages set;
    mp::test::Hands h(set.organ.odf);
    ConsolePages pages(h.proc);
    Error e = Error::None;
    MP_CHECK(pages.list(e)["pages"].size() == 5, "the organ has five pages");
    MP_CHECK(pages.pointer(0, 0, ConsolePages::Phase::Down, {20, 30}) == Error::None, "the button is pressed");
    h.run(1);
    MP_CHECK(h.proc.switchEngaged(1200), "and is down");

    // The screen that pressed it goes away. Others look at the other pages.
    int64_t serial = 0;
    for (int page = 1; page < 5; ++page) pages.picture(page, 0, {}, serial, e);
    h.run(1);
    MP_CHECK(!h.proc.switchEngaged(1200), "the page that makes room lets go of its button");
  }
};
PressLeftTest g_pressLeft;

// The closed settings lock holds over the network what it holds in the
// program's own windows, and leaves playing free.
class LockOverNetworkTest final : public mp::test::Test {
public:
  LockOverNetworkTest() : Test("functional.api.changes.lock-holds-the-setup", Category::Functional) {}
  void run() override {
    const juce::ScopedJuceInitialiser_GUI gui;
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-network-lock");
    folder.deleteRecursively();
    folder.createDirectory();
    const auto previous = mp::dataFolder();
    mp::setDataFolder(folder);
    locked();
    mp::setDataFolder(previous);
    folder.deleteRecursively();
  }

private:
  void locked() {
    const FivePages set;
    mp::test::Hands h(set.organ.odf);
    ControlModel m(h.proc);
    ConsolePages pages(h.proc);
    Error e = Error::None;
    pages.list(e);
    auto& lock = h.proc.settingsLock();
    const auto change = [&m](Type type, int value) { return m.set(type, 0, value); };
    const std::vector<std::pair<Type, int>> setup{{Type::Rank, -60},      {Type::Pipe, -30}, {Type::Brightness, 10},
                                                  {Type::Bass, 10},       {Type::Pan, 20},   {Type::Width, 50}};
    const std::vector<std::pair<ProgramProp, int>> properties{
        {ProgramProp::EqOn, 1},   {ProgramProp::Polyphony, 2048},  {ProgramProp::RealtimeThreads, 1},
        {ProgramProp::RoomOn, 0}, {ProgramProp::RoomWet, 40},      {ProgramProp::SparseLoading, 1},
        {ProgramProp::AttackDb, 0}, {ProgramProp::AttackMs, 20}};
    const auto learns = [&] {
      juce::String name;
      const bool byNumber = m.learn(Type::Switch, 0) == Error::None;
      h.proc.cancelLearn();
      const bool byFinger = pages.learnAt(0, 0, {20, 30}, name) == Error::None;
      h.proc.cancelLearn();
      return std::make_pair(byNumber, byFinger);
    };
    const auto expect = [&](Error wanted, const std::string& when) {
      for (const auto& [type, value] : setup) {
        const Error got = change(type, value);
        MP_CHECK(got == wanted, "type " + std::to_string(static_cast<int>(type)) + when + ": " + std::to_string(static_cast<int>(got)));
      }
      for (const auto& [prop, value] : properties) {
        const Error got = m.setProgram(prop, value);
        MP_CHECK(got == wanted, "property " + std::to_string(static_cast<int>(prop)) + when + ": " + std::to_string(static_cast<int>(got)));
      }
    };
    expect(Error::None, " with no lock");
    MP_CHECK(learns() == std::make_pair(true, true), "a button can be learned");

    lock.set("1234");
    lock.close();
    MP_CHECK(lock.closed(), "the lock is closed");
    const float gain = h.proc.voicing().live().rank(201).gainDb;
    expect(Error::NotAllowed, " with the lock closed");
    MP_CHECK(h.proc.voicing().live().rank(201).gainDb == gain, "the voicing stays");
    MP_CHECK(learns() == std::make_pair(false, false), "nothing is learned");
    // Playing.
    MP_CHECK(change(Type::Switch, 1) == Error::None && change(Type::Note, 1) == Error::None, "stops and keys are free");
    MP_CHECK(change(Type::Note, 0) == Error::None && change(Type::General, 1) == Error::None, "so are pistons");
    MP_CHECK(m.setProgram(ProgramProp::Transpose, 1) == Error::None &&
                 m.setProgram(ProgramProp::MasterGain, -60) == Error::None &&
                 m.setProgram(ProgramProp::Temperament, 0) == Error::None,
             "and the volume, the transposer and the temperament");
    MP_CHECK(m.setProgram(ProgramProp::Setter, 1) == Error::None && m.setProgram(ProgramProp::Setter, 0) == Error::None,
             "Set is free while the lock leaves the combinations out");
    lock.open("1234");
    lock.coverCombinations(true);
    lock.close();
    MP_CHECK(m.setProgram(ProgramProp::Setter, 1) == Error::NotAllowed && !h.proc.captureMode(), "and held once it covers them");
    lock.open("1234");
    expect(Error::None, " with the lock open again");
    lock.remove();
  }
};
LockOverNetworkTest g_lockOverNetwork;

}  // namespace

#endif  // MP_TEST_HAS_API
