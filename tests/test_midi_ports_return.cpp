// A console switched on, unplugged or plugged in again while the program runs:
// its port opens with its lamps, its keys let go as it goes, and its mappings
// answer again as it comes back.
#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_audio/MidiPorts.h"
#include "../src/mp_control/MidiDevices.h"

#include <string>
#include <vector>

namespace {

using mp::OrganNetwork;
using mp::test::Category;
using mp::test::Hands;
using mp::test::noteOff;
using mp::test::noteOn;
using mp::test::onBothNetworks;
using mp::test::SmallOrgan;

// One more console switched on while the organ plays: it lights its lamps as
// the first did when the organ loaded.
class PortOpensLateTest final : public mp::test::Test {
public:
  PortOpensLateTest() : Test("functional.midi.returns.port-with-lamps", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-returns-lamps");
    Hands h(organ.odf);
    mp::MidiSend lamp;
    lamp.targetKind = mp::MidiTargetKind::Switch;
    lamp.targetId = 1190;
    lamp.kind = mp::MidiSourceKind::Note;
    lamp.channel = 1;
    lamp.number = 36;
    lamp.low = 5;
    lamp.high = 21;
    for (const char* device : {"Pads left", "Pads right"}) {
      lamp.device = device;
      auto sends = h.proc.midiMap().sendsFor(mp::MidiTargetKind::Switch, 1190);
      sends.push_back(lamp);
      h.proc.midiMap().setSendsFor(mp::MidiTargetKind::Switch, 1190, sends);
    }
    // No port of the system is open here: the probe stands in for it.
    h.proc.outgoingProbe = [](const juce::MidiBuffer&) {};
    std::vector<std::string> lit;
    h.proc.portProbe = [&lit](const std::string& port, const juce::MidiBuffer& b) {
      for (const auto meta : b)
        if (meta.getMessage().isNoteOn() && meta.getMessage().getNoteNumber() == 36 &&
            meta.getMessage().getVelocity() == 21)
          lit.push_back(port);
    };
    h.proc.setMidiOutputPortsForTest({{"Pads left", "Pads left"}});
    h.proc.setSwitchEngaged(1190, true);
    h.run(40);
    MP_CHECK(lit == std::vector<std::string>{"Pads left"}, "the lamp of a stop drawn is lit on the pads that are there");
    lit.clear();
    h.run(40);
    MP_CHECK(lit.empty(), "once");

    h.proc.setMidiOutputPortsForTest({{"Pads left", "Pads left"}, {"Pads right", "Pads right"}});
    h.run(40);
    bool right = false;
    for (const auto& port : lit) right = right || port == "Pads right";
    MP_CHECK(right, "the pads switched on later show the stop that is drawn");
    h.proc.portProbe = nullptr;
    h.proc.outgoingProbe = nullptr;
  }
};
PortOpensLateTest g_portOpensLate;

// Two controllers of one model were chosen by their USB sockets. Today only
// one is plugged in, and the system gives it its bare name.
class TwinAloneTest final : public mp::test::Test {
public:
  TwinAloneTest() : Test("functional.midi.returns.twin-alone", Category::Functional) {}
  void run() override {
    using Info = juce::MidiDeviceInfo;
    const auto lasting = [](const Info& p) {
      return juce::String(p.identifier == "24-0"   ? "usb-0000:00:1d.0-1.2/0"
                          : p.identifier == "28-0" ? "usb-0000:00:1d.0-1.3/0"
                                                   : "");
    };
    const juce::StringArray chosen{"Launchpad Mini (USB 1.2)", "Launchpad Mini (USB 1.3)"};
    juce::Array<Info> both;
    both.add(Info("Launchpad Mini", "24-0"));
    both.add(Info("Launchpad Mini", "28-0"));
    MP_CHECK(mp::midiPortLabels(both, lasting) == chosen, "with both there each has its socket");
    MP_CHECK(mp::midiPortsForLabels(chosen, both, mp::midiPortLabels(both, lasting), lasting) ==
                 juce::Array<int>({0, 1}),
             "and each choice finds its own");

    juce::Array<Info> one;
    one.add(Info("UM-ONE", "20-0"));
    one.add(Info("Launchpad Mini", "28-0"));
    const auto labels = mp::midiPortLabels(one, lasting);
    MP_CHECK(labels[1] == "Launchpad Mini", "alone it has its bare name");
    MP_CHECK(mp::midiPortsForLabels(chosen, one, labels, lasting) == juce::Array<int>({-1, 1}),
             "and is the one of its own socket, not of the other's");
  }
};
TwinAloneTest g_twinAlone;

// A console unplugged with a key held, and then plugged in again.
class ConsoleUnpluggedTest final : public mp::test::Test {
public:
  ConsoleUnpluggedTest() : Test("functional.midi.returns.console", Category::Functional) {}
  void run() override {
    onBothNetworks([](OrganNetwork::Kind network, const std::string& which) {
      SmallOrgan organ("mp-returns-console");
      Hands h(organ.odf, network);
      h.proc.setSustainPedal(true);
      const int console = h.proc.registerMidiDevice("Virtual console");
      const int other = h.proc.registerMidiDevice("Other console");
      h.proc.editMidiMap([&](mp::MidiMap& map) {
        for (const int device : {console, other}) {
          mp::MidiMap::KeyboardBinding b;
          b.deviceId = device;
          b.channel = 1;
          b.keyboardId = 701;
          map.addKeyboardBinding(b);
        }
      });
      h.from(console, {mp::test::control(1, 64, 127), noteOn(1, 40)});
      h.from(other, {noteOn(1, 45)});
      h.run(40);
      MP_CHECK(h.voices() == 2, "two consoles hold a key each" + which);
      h.proc.midiInputGone(console);
      h.run(400);
      MP_CHECK(h.voices() == 1, "the one unplugged lets go of its key and pedal" + which);
      h.from(other, {noteOff(1, 45)});
      MP_CHECK(h.silent(), "the other's key ends with its own hand" + which);

      MP_CHECK(h.proc.registerMidiDevice("Third console") == other + 1, "a new console gets a number of its own" + which);
      MP_CHECK(h.proc.registerMidiDevice("Virtual console") == console, "back again, the first has its number" + which);
      MP_CHECK(h.proc.midiDevices().nameFor(console) == "Virtual console", "and its name" + which);
      h.from(console, {noteOn(1, 40)});
      h.run(4);
      MP_CHECK(h.voices() == 1, "and plays its manual" + which);
      h.from(console, {noteOff(1, 40)});
      MP_CHECK(h.silent(), "and lets go of it" + which);
    });
  }
};
ConsoleUnpluggedTest g_consoleUnplugged;

// Two instruments with one name at the same time are still two.
class TwoOfOneNameTest final : public mp::test::Test {
public:
  TwoOfOneNameTest() : Test("functional.midi.returns.two-of-one-name", Category::Functional) {}
  void run() override {
    mp::MidiDeviceMap devices;
    const int first = devices.claim("Keys"), second = devices.claim("Keys");
    MP_CHECK(first != second && devices.nameFor(second) == "Keys-1", "two at once are two");
    devices.leave(second);
    MP_CHECK(devices.claim("Keys") == second, "the one that left is the one that is back");
    devices.leave(first);
    devices.leave(second);
    MP_CHECK(devices.claim("Keys") == first && devices.claim("Keys") == second, "both gone, both are back in order");
    devices.leave(0);
    devices.leave(99);
    MP_CHECK(devices.claim("Keys") != first, "a number no device has is nobody's");
  }
};
TwoOfOneNameTest g_twoOfOneName;

// Keys that a manual sends on are let go on a sound module that is switched
// off in the list of outputs while they are held.
class ModuleLetsGoTest final : public mp::test::Test {
public:
  ModuleLetsGoTest() : Test("functional.midi.returns.module-lets-go", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-returns-module");
    Hands h(organ.odf);
    const int console = h.proc.registerMidiDevice("Console");
    h.proc.setKeyboardForChannel(1, 701, console, true);
    mp::MidiSend keys;
    keys.targetKind = mp::MidiTargetKind::Keyboard;
    keys.targetId = 701;
    keys.kind = mp::MidiSourceKind::Note;
    keys.channel = 5;
    h.proc.midiMap().setSendsFor(mp::MidiTargetKind::Keyboard, 701, {keys});
    int on = 0, off = 0;
    h.proc.outgoingProbe = [&](const juce::MidiBuffer& b) {
      for (const auto meta : b) {
        const auto m = meta.getMessage();
        if (m.getChannel() != 5 || m.getNoteNumber() != 40) continue;
        if (m.isNoteOn()) ++on;
        if (m.isNoteOff()) ++off;
      }
    };
    h.from(console, {noteOn(1, 40)});
    h.run(4);
    MP_CHECK(on == 1 && off == 0, "the key held is sent on: " + std::to_string(on) + " on, " + std::to_string(off) + " off");
    h.proc.midiInputGone(console);
    h.run(4);
    MP_CHECK(off == 1, "the console gone, the module's key is let go");
    h.proc.outgoingProbe = nullptr;
  }
};
ModuleLetsGoTest g_moduleLetsGo;

}  // namespace

#endif
