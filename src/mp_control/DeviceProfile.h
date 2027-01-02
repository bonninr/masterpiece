// Device profiles for pad grids and similar controllers (#1652).
//
// A profile says how a controller is laid out and how its lights answer:
// which port names it shows up under, its grid of pads with the note or
// controller each pad sends, the values that light a pad and put it out, and
// the messages that put it in a mode where the program owns its lights (a
// Launchpad's programmer layout). Assigning a pad to a stop writes ordinary
// MIDI map entries: a receive binding on the pad's message and a send that
// lights it, so everything else (saving, the MIDI window, lamps after a load)
// works as for any console.
//
// A profile is a small text file, one setting per line, so a player who owns
// a device can write one and share it:
//
//   name Launchpad Mini MK3
//   port launchpad mini
//   grid 8 8
//   pads note 1 81 -10 1      kind, channel, top-left number, row step, column step
//   pad 0 8 cc 1 91           one pad outside the pattern: row, column, kind, channel, number
//   lamp 21 0                 the value that lights a pad, the value that puts it out
//   colours green 21 red 5 amber 9 blue 45
//   init F0 00 20 29 02 0D 0E 01 F7
//
// Lines starting with # are comments.
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "MidiMap.h"

namespace mp {

// How a pad looks on the device, so the screen draws it alike. The keys of a
// small keyboard (D#1726) sit in two rows: the white keys below, the black
// keys above, each black key drawn half a key right of its column, between
// the white key of its column and the next.
enum class PadShape { Square, Round, Logo, WhiteKey, BlackKey };
// Whether a pad takes stops in an automatic layout: the square pads of a
// grid and the keys of a keyboard.
inline bool takesStops(PadShape s) {
  return s == PadShape::Square || s == PadShape::WhiteKey || s == PadShape::BlackKey;
}

struct DevicePad {
  int row = 0, col = 0;
  MidiSourceKind kind = MidiSourceKind::Note;
  int channel = 1;
  int number = 0;
  PadShape shape = PadShape::Square;
  // The channel its lamp is sent on, when not its own: an APC mini mk2 lights
  // its pads at full brightness on channel 7. 0 for its own.
  int lampChannel = 0;
  int lampChannelOr() const { return lampChannel > 0 ? lampChannel : channel; }
  // What is printed on or beside it ("Session", an arrow), for the drawing.
  std::string label;
  // The console its messages must come from, 0 for any. A small keyboard
  // sends the notes the manuals send: its keys work stops only from itself.
  int deviceId = 0;
};

// A continuous control on the device, drawn as what it is where it is: a
// linear fader, a potentiometer, or an endless encoder (relative steps).
enum class ControlShape { Fader, Knob, Encoder };

struct DeviceFader {
  int column = 0;
  MidiSourceKind kind = MidiSourceKind::ControlChange;
  int channel = 1;
  int number = 0;
  ControlShape shape = ControlShape::Fader;
  // Its place on the device's grid: the cell it starts in, and for a fader
  // how many cells it runs over, down a column or along a row.
  int row = 0;
  int length = 1;
  bool horizontal = false;
  // Whether it shows a value sent to it (a lit column, an LED ring, a motor).
  bool feedback = true;
};

// A stop's family from its name, for colours by family (D#1653):
// Principal, Flute, String, Reed or Mixture; Other when the name says none.
// Woodwind and Mutation come after Other: a device file without their colour
// names keeps the colours it had.
enum class PadFamily { Principal, Flute, String, Reed, Mixture, Other, Woodwind, Mutation };
PadFamily padFamily(const std::string& name);
// The colour name a family lights in by default: Blue, Green, Yellow, Red,
// Violet, White, Orange (woodwinds), Violet (mutations, as mixtures).
const char* familyColourName(PadFamily f);

// What a pad works: an organ switch, or one of the program's buttons (a
// general, a divisional, Set, General cancel, a sequencer step).
struct PadTarget {
  MidiTargetKind kind = MidiTargetKind::None;
  Id id = 0;
  bool valid() const { return kind != MidiTargetKind::None; }
  bool operator==(const PadTarget& o) const { return kind == o.kind && id == o.id; }
};

struct DeviceProfile {
  std::string name;
  // Lower-case pieces of the port name; any one matches.
  std::vector<std::string> ports;
  int rows = 0, cols = 0;
  std::vector<DevicePad> pads;
  int lampOn = 127, lampOff = 0;
  // Named lamp values a player picks from, such as green 21.
  std::vector<std::pair<std::string, int>> colours;
  std::vector<uint8_t> init;
  // What hands the lights back to the device when the program lets it go.
  std::vector<uint8_t> release;
  // A matrix controller's colour for each lamp value, 0xRRGGBB, from its
  // palette; empty when the profile names none.
  std::vector<uint32_t> palette;
  // The channels on which a lamp value flashes or pulses; 0 when none.
  int flashChannel = 0, pulseChannel = 0;
  // False for a device without lamps (a small keyboard): a pad it works
  // gets no send.
  bool lights = true;
  // True for a device whose notes the manuals also send (type="keyboard"):
  // its pads answer only to messages from the device itself.
  bool ownDevice = false;
  // The device's faders: the port they come on when it differs (a DAW
  // port), the messages that show them and put them away.
  std::vector<DeviceFader> faders;
  std::string faderPort;
  std::vector<uint8_t> faderSetup, faderRelease;

  // The pad at a grid place, or null.
  const DevicePad* padAt(int row, int col) const;
  // The pad a message comes from, or null: a note or controller on its channel.
  const DevicePad* padFor(MidiSourceKind kind, int channel, int number) const;
  bool matchesPort(const std::string& portName) const;
  // One of the device's ports, the one its faders come on included.
  bool isPort(const std::string& portName) const;
  // Each pad answers only to messages from the console `deviceId` (0 for
  // any), for a profile with ownDevice; others keep answering to any.
  void bindTo(int deviceId);
  // The profile as text, read back the same by parse().
  std::string toText() const;

  // A profile from text; false with `why` set when a line cannot be read or
  // the profile names no pads.
  static bool parse(const std::string& text, DeviceProfile& out, std::string* why = nullptr);
  // A matrix controller described in XML, the form of the device files that
  // come with the program (resources/controllers) and of a player's own:
  //
  //   <controller name="Launchpad X" type="matrix">
  //     <port match="lpx midi"/>
  //     <grid rows="9" columns="9"/>
  //     <pads kind="note" channel="1" row="1" column="0" rows="8" columns="8"
  //           first="81" rowStep="-10" columnStep="1" shape="square"/>
  //     <pad kind="cc" channel="1" row="0" column="8" number="99" shape="logo"/>
  //     <lamp on="21" off="0" flashChannel="2" pulseChannel="3"/>
  //     <colour name="Green" value="21"/>
  //     <palette>#000000 #1c1c1c ...</palette>     colours for values 0, 1, ...
  //     <setup>F0 00 20 29 02 0C 0E 01 F7</setup>
  //     <release>F0 00 20 29 02 0C 0E 00 F7</release>
  //     <faders port="lpx daw" setup="..." release="...">
  //       <fader column="0" kind="cc" channel="5" number="21"/>
  //     </faders>
  //   </controller>
  //
  // A small keyboard is type="keyboard" with lights="none", its keys pads of
  // shape "white" and "black".
  //
  // False with `why` set when the text is not such a file.
  static bool parseXml(const std::string& text, DeviceProfile& out, std::string* why = nullptr);
  // The pad colour for a lamp value from the palette, or 0 when unknown.
  uint32_t paletteColour(int value) const;
  // An automatic layout: each group (a division's stops, in order) starts on
  // a new row of square pads, top row first, left to right, and runs on into
  // the next row when it is longer than one. Returns pad index and switch,
  // as many as fit.
  std::vector<std::pair<size_t, Id>> autoLayout(const std::vector<std::vector<Id>>& groups) const;
  // The profiles that come with the program.
  static const std::vector<DeviceProfile>& builtIn();
  // The profile in `profiles` whose port piece matches the port most
  // closely (the longest piece), or -1.
  static int forPort(const std::vector<DeviceProfile>& profiles, const std::string& portName);
  // The devices among a computer's MIDI ports. One device often shows two
  // or more ports (a Launchpad's MIDI and DAW ports): ports whose names are
  // the same once the profile's pieces are taken out make one device, and a
  // fader port joins its device's pads. Two of a model make two devices.
  static std::vector<struct DeviceUnit> units(const std::vector<DeviceProfile>& profiles,
                                              const std::vector<std::string>& portNames);

  // What a pad works, as MIDI map entries: the pad's message toggles the
  // switch, and the switch lights the pad on the given output. `lamp` is the
  // value that lights it, `lampOff` when negative. Any earlier binding of the
  // pad's message moves to this switch.
  // `off` is the value it shows when the switch is off, the profile's
  // `lampOff` when negative.
  void assign(MidiMap& map, const DevicePad& pad, Id switchId, const std::string& output, int lamp = -1,
              int off = -1) const;
  // The same for any target: a program button (a general, Set, General
  // cancel, a sequencer step) fires on the press and lights the pad while
  // it is the one in use (#1763).
  void assign(MidiMap& map, const DevicePad& pad, PadTarget target, const std::string& output, int lamp = -1,
              int off = -1) const;
  // The value a pad shows while its switch is off, from its send, or -1.
  int offOf(const MidiMap& map, const DevicePad& pad) const;
  // The value that lights the pad, from its target's send, or -1.
  int lampOf(const MidiMap& map, const DevicePad& pad) const;
  // The colours a pad lights in, on and off; what it works stays. A pad that
  // works nothing has none.
  void setColours(MidiMap& map, const DevicePad& pad, const std::string& output, int lamp, int off) const;
  // Takes the pad's message and its light off every target.
  void clear(MidiMap& map, const DevicePad& pad) const;
  // Puts everything its pads and faders work, and their lights, back as
  // `before` has it; the rest of the map stays as it is. `outputs` are where
  // its lights were sent when a port's name does not tell.
  void putBack(MidiMap& map, const MidiMap& before, const std::vector<std::string>& outputs) const;
  // Adds only the lamp: the target's send that lights the pad with it, kept
  // beside the target's other sends. False when one lights the pad already.
  bool addLamp(MidiMap& map, const DevicePad& pad, Id switchId, const std::string& output, int lamp = -1) const;
  bool addLamp(MidiMap& map, const DevicePad& pad, PadTarget target, const std::string& output, int lamp = -1) const;
  // A fader works a continuous control (a swell shoe, the crescendo), and
  // the control's position goes back to the fader on the given output so
  // the device shows it. 0 clears the fader. What another window learned for
  // the fader counts as its own, as with a pad.
  void assignFader(MidiMap& map, const DeviceFader& fader, Id controlId, const std::string& output) const;
  // The control a fader works in the map, or 0.
  Id controlOf(const MidiMap& map, const DeviceFader& fader) const;
  // The switch a pad works in the map, or 0.
  Id switchOf(const MidiMap& map, const DevicePad& pad) const;
  // What a pad works in the map, whichever window bound it: a binding on
  // the pad's message, on its channel or any, from this device's input or
  // any (#1763). None when the pad is free.
  PadTarget targetOf(const MidiMap& map, const DevicePad& pad) const;
  // Whether a binding's message is the pad's, or the fader's.
  bool answers(const MidiMap& map, const MidiSource& source, const DevicePad& pad) const;
  bool answers(const MidiMap& map, const MidiSource& source, const DeviceFader& fader) const;
};

// One device found on the computer's ports.
struct DeviceUnit {
  int profile = -1;
  std::string padPort;   // the port its pads and lamps use
  std::string faderPort; // the port its faders send on, when it has one
};

}  // namespace mp
