// MIDI mapping: what a console's controls do to this organ.
//
// A player's hardware is not the organ's. Their drawstop sends note 36 on
// channel 3, their swell shoe sends CC 11, their pistons send program changes;
// none of that is in the ODF, and every player's rig differs. So the mapping
// lives OUTSIDE the organ model, is edited by learning rather than typing, and
// is saved per organ so it survives a reload.
//
// Deliberately JUCE-free so the fast loop tests it: this is lookup and state,
// not audio.
#pragma once
#include <istream>
#include "../mp_core/OrganModel.h"
#include "MidiDevices.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <functional>
#include <map>
#include <unordered_map>
#include <vector>

namespace mp {

// What a MIDI message is aimed at.
enum class MidiTargetKind {
  None,
  Switch,            // a drawstop, coupler or tremulant: on/off
  ContinuousControl, // a shoe or wheel: 0..127
  Keyboard,          // a manual: notes play through it
  // The registration sequencer. Not in the organ file — the program provides
  // it and the player maps it — so it is a target with no id: the two thumb
  // pistons an organist actually uses.
  StepperNext,
  StepperPrev,

  // Console actions. Also not in the organ file, and for the same reason a
  // real console has thumb pistons that change nothing about the instrument:
  // a player whose hands are on the keys cannot reach for a mouse to turn a
  // page. These carry no id either — there is one of each.
  ConsoleNextPage,
  ConsolePrevPage,
  ConsoleNextLayout,
  ConsoleToggleStopList,
  ConsoleToggleKeyboard,
  ConsoleToggleCombinations,
  // Tuning: the transposer a semitone either way, and the temperament to the
  // next or previous in the list.
  TransposeUp,
  TransposeDown,
  TemperamentNext,
  TemperamentPrev,

  // The player's own pistons (PlayerCombinations): the same on every organ,
  // so they are targets of their own rather than switches in the file.
  //   PlayerGeneral            id = piston number, 1-based
  //   PlayerDivisional         id = division * 100 + piston number
  //   PlayerDivisionalCancel   id = division
  //   Setter                   held or toggled like a switch: while it is on,
  //                            every piston stores instead of recalling
  PlayerGeneral,
  PlayerGeneralCancel,
  PlayerDivisional,
  PlayerDivisionalCancel,
  Setter,
  // A piston that makes one MIDI channel play one manual: how a console with
  // one or two keyboards plays an organ with three or four (#90, "virtual
  // keyboards"). id = routeKeyboardTarget(manual, channel).
  RouteKeyboard,
  // The sequencer's longer moves (#298): to its first frame and its last, and
  // ten frames either way. Added at the end; a map file names targets by
  // word, so the order here is free.
  StepperFirst,
  StepperLast,
  StepperForward10,
  StepperBack10,
  // The voicing EQ's presets (VoicingEqPresets): one by its id, and the next
  // or the one before, round the list.
  VoicingEqPreset,
  VoicingEqPresetNext,
  VoicingEqPresetPrev,
  // A console with no screen: quit the program, or shut the computer down.
  // Armed only once the program has run two minutes, and only for a press
  // held three seconds (or, from a message with no release, two presses
  // within two seconds): a noisy input learned for one cannot turn a console
  // off at every start.
  QuitProgram,
  PowerOffComputer,
  // One temperament, chosen directly: id = temperamentTarget(its name).
  Temperament,
  // A page turn for a score app on another device or program: a piston
  // learned for one sends the message ScorePageMessage names on the MIDI
  // output, where the app has learned it in turn.
  ScorePageForward,
  ScorePageBack,
  // "Pedal combinations coupled" (PedalCoupling.h): held or toggled like the
  // setter, under its own id.
  PedalCombinationsCoupled,
  // The recorder's buttons on a console: Record starts a take, or stops the
  // one being made; Play plays the take, or stops it.
  RecorderRecord,
  RecorderPlay,
  // Live levels (LiveLevels.h), driven like a shoe: a rank by its id, a
  // division by its id, an output pair by its number from 1, a perspective
  // or windchest group by its place from 1 in the organ's list.
  RankLevel,
  DivisionLevel,
  PairLevel,
  GroupLevel,
  // The sequencer's digit buttons: id = the digit, 0 to 9, where 0 is the
  // tenth frame. With Set on, a digit stores into its frame, the one shown
  // too.
  StepperDigit,
  // Voicing from the console: a step down or up in level or tuning, for the
  // rank or the pipe chosen on Organ settings > Voicing.
  VoicingLevelDown,
  VoicingLevelUp,
  VoicingTuneDown,
  VoicingTuneUp,
  // The reverb's wet level (Organ settings > Reverb), driven like a shoe: a
  // knob or a pedal across the whole of its range.
  ReverbWet,
  // A mixer strip's mute and solo buttons, toggled on the press: id =
  // stripTarget(strip, the id its level target has).
  StripMute,
  StripSolo,
  // GrandOrgue's own panel, as a console learned for it sends it (#1012):
  // the master volume, driven like a shoe; the metronome on and off, its
  // tempo a step (id = beats per minute, +1, -1, +10 or -10) and its beats in
  // a bar a step (id = +1 or -1); the organ's pitch a step (id = cents);
  // every key let go.
  MasterVolume,
  MetronomeOn,
  MetronomeTempo,
  MetronomeBeats,
  PitchStep,
  Panic,
  // A console display that shows the program's state as text, sent again
  // whenever the text changes: id = a ConsoleText.
  ConsoleDisplay,
  // The divisionals' own level a step up or down (#1640), with Own level on
  // in the Combinations window.
  DivisionalLevelUp,
  DivisionalLevelDown,
  // The sequencer's current frame recalled again, GrandOrgue's Current.
  StepperCurrent,
  // A mix's live level (LiveLevels.h), driven like a shoe: id = the mix's
  // number from 1.
  MixLevel,
  // The score panel's buttons on a console (#1012): id = a ScoreCommand.
  ScoreCommand,
  // A reversible piston of the player's own (#1329): id = its number from 1.
  PlayerReversible,
  // The player's crescendo a stage on or back, as the crescendo window's >
  // and < (#1371).
  CrescendoUp,
  CrescendoDown,
  // One general of a level on its own button (#1408): id = the frame, from
  // 1, called whatever level is shown.
  StepperFrame,
  // A scoped piston (D#1653): id = its number from 1.
  PlayerScoped,
  // Show scope and Set scope, held or toggled as the setter is.
  ScopeShow,
  ScopeSet,
  // The master volume a step up or down on a button (#1810).
  VolumeUp,
  VolumeDown,
  // No frame: the place before the first, with every stop left as it is (#1818).
  StepperOff,
  // Two digits of a frame on one button (#1795): id = 0 to 99, the frame of
  // the hundred shown whose number ends in them; and a hundred frames on or
  // back.
  StepperHundred,
  StepperForward100,
  StepperBack100,
};

// What a ScoreCommand target does, by its id.
enum class ScoreCommandId : int {
  PlayStop = 1,
  Back = 2,          // a measure back
  Forward = 3,       // a measure on
  JumpPrevious = 4,  // the jump mark before
  JumpNext = 5,      // the next jump mark
  PageBack = 6,
  PageForward = 7,
};
inline constexpr int kScoreCommandCount = 7;

// The sequencer's buttons: a display sent from one of them shows the frame
// number (#1369).
inline bool showsFrame(MidiTargetKind k) {
  return k == MidiTargetKind::StepperNext || k == MidiTargetKind::StepperPrev || k == MidiTargetKind::StepperFirst ||
         k == MidiTargetKind::StepperLast || k == MidiTargetKind::StepperForward10 ||
         k == MidiTargetKind::StepperBack10 || k == MidiTargetKind::StepperCurrent || k == MidiTargetKind::StepperOff ||
         k == MidiTargetKind::StepperForward100 || k == MidiTargetKind::StepperBack100;
}

// What a ConsoleDisplay shows.
enum ConsoleText : int {
  kTextOrganName = 1,
  kTextTemperament = 2,
  kTextPitch = 3,
  kTextTranspose = 4,
  kTextFrame = 5,
  kTextMetronomeTempo = 6,
  kTextMetronomeBeats = 7,
};

// A mute or solo target's id: the strip's kind (0 rank, 1 division, 2 group,
// 3 output pair, as LiveLevels::Strip) and the id that strip's level target
// has -- a rank's or division's id, a group's or pair's place from 1.
// A mix (4) came later and has two bits no more: its targets stand in a
// range of their own, above every id the four kinds reach.
constexpr int kStripMix = 4;
constexpr Id kStripMixBase = 1 << 29;
inline Id stripTarget(int strip, Id levelId) {
  return strip == kStripMix ? kStripMixBase + levelId : levelId * 4 + strip;
}
inline int stripTargetStrip(Id target) {
  return target >= kStripMixBase ? kStripMix : static_cast<int>(((target % 4) + 4) % 4);
}
inline Id stripTargetLevelId(Id target) {
  return target >= kStripMixBase ? target - kStripMixBase : (target - stripTargetStrip(target)) / 4;
}

// A temperament's MIDI target id: 0 for the organ's own, else a hash of the
// library name, so a mapping survives entries added to the library.
inline Id temperamentTarget(const std::string& name) {
  if (name.empty()) return 0;
  uint32_t h = 2166136261u;
  for (unsigned char c : name) {
    h ^= c;
    h *= 16777619u;
  }
  return static_cast<Id>(h & 0x7fffffffu) + 1;
}

inline Id routeKeyboardTarget(Id keyboardId, int channel) { return keyboardId * 32 + channel; }
inline Id routedKeyboard(Id target) { return target / 32; }
inline int routedChannel(Id target) { return static_cast<int>(target % 32); }

// The setter's id: one no switch can have, so its latch never shares a slot
// with a drawstop's.
constexpr Id kSetterTarget = -1;
// The same for the Pedal combinations coupler's latch.
constexpr Id kPedalCouplerTarget = -2;
// And the metronome's on button (#1012).
constexpr Id kMetronomeTarget = -3;

// PlayerDivisional's id, both ways.
inline Id playerDivisionalTarget(Id divisionId, int piston) {
  return divisionId * 100 + piston;
}
inline Id playerDivisionalDivision(Id target) { return target / 100; }
inline int playerDivisionalPiston(Id target) { return static_cast<int>(target % 100); }
// The same two by the console's manual (#1259), 0 the Pedal and 1 the first:
// below zero, where no division is.
inline Id divisionalOnManual(int manual, int piston) { return -(1 + manual * 100 + piston); }
inline Id divisionalCancelOnManual(int manual) { return -(1 + manual); }

// The kind of message, reduced to what a mapping needs to match on.
// Rpn and Nrpn are received only (#921): a parameter chosen with controllers
// 101/100 or 99/98 and set with Data Entry, its number 0..16383 and the data
// as its value. A send sets them through its own parameter field.
enum class MidiSourceKind { None, Note, ControlChange, ProgramChange, SysEx, Rpn, Nrpn };

// A system exclusive message, identified by all of its bytes. Consoles send
// their pistons this way (Johannus: F0 00 4A 4F 48 41 53 00 10 nn F7, #138);
// each distinct message is one button. FNV-1a over the bytes, kept positive
// so it travels as a MidiSource number.
inline int sysExId(const uint8_t* data, int size) {
  uint32_t h = 2166136261u;
  for (int i = 0; i < size; ++i) {
    h ^= data[i];
    h *= 16777619u;
  }
  return static_cast<int>(h & 0x7fffffffu);
}

// A note source's number that matches every note on its channel (#199): a
// swell set from the velocity of whatever note a sequencer plays there.
constexpr int kAnyNote = -1;
// A program change source's number that matches every program on its channel
// (#925): the programs from the binding's low to its high value move a shoe
// or a crescendo across its travel, one program a step.
constexpr int kProgramRange = -1;

// A program change after a bank select (#1012): the bank's two controllers
// above the program, as GrandOrgue counts them, msb << 14 | lsb << 7 |
// program. Bank 0 is the program alone, so a console that sends no bank, or
// bank 0, gives the numbers it always has.
inline int bankedProgram(int msb, int lsb, int program) {
  return (msb & 127) << 14 | (lsb & 127) << 7 | (program & 127);
}
inline int programPart(int number) { return number & 127; }
inline int bankMsbPart(int number) { return (number >> 14) & 127; }
inline int bankLsbPart(int number) { return (number >> 7) & 127; }
// The bank as one number, 0 to 16383: MSB times 128 plus LSB (#1395).
inline int programBank(int number) { return bankMsbPart(number) * 128 + bankLsbPart(number); }
// "21", or "21 bank 1024" for a program in a bank: counted from 1, as a
// console's manual counts them.
std::string programText(int number);
// The other way: "21" or "21 bank 1024" typed into the program box; -1 for
// text that reads as no program.
int parseProgramText(const std::string& text);

// Whether a manual mapped from now on ignores velocity (#1426): Settings >
// MIDI, for every organ. On unless the player turns it off.
bool newKeyboardsIgnoreVelocity();
void setNewKeyboardsIgnoreVelocity(bool on);

struct MidiSource {
  MidiSourceKind kind = MidiSourceKind::None;
  int channel = 0;  // 1..16; 0 = any channel, which is what most rigs want
  int number = 0;   // note number, CC number, or program number
  // Which physical console it came from; 0 means any. A rig with two manuals
  // plugged in sends the same note on the same channel from both, and without
  // this they cannot be told apart. See MidiDevices.h.
  int deviceId = 0;

  bool operator==(const MidiSource& o) const {
    return kind == o.kind && channel == o.channel && number == o.number &&
           deviceId == o.deviceId;
  }
};

struct MidiSourceHash {
  size_t operator()(const MidiSource& s) const {
    return ((static_cast<size_t>(s.kind) * 131u +
             static_cast<size_t>(s.channel)) *
                257u +
            static_cast<size_t>(s.number)) *
               521u +
           static_cast<size_t>(s.deviceId);
  }
};

// What one message does to a switch. Every physical console does this
// differently — a drawstop that sends one note to go out and another to come
// in, a piston that only ever engages, a rocker that sends on and off on the
// same note — so it belongs to the player's mapping and not to the organ.
//
// The set of behaviours is GrandOrgue's, which documents them properly:
// ON/OFF/ON_OFF variants of note and controller messages. Hauptwerk detects
// most of this for you and offers no equivalent list to copy.
enum class MidiTrigger {
  Toggle,          // one press flips it; the release is ignored
  Momentary,       // held is on, released is off
  EngageOnly,      // this message only ever draws it
  DisengageOnly,   // and this one only ever pushes it back
  // Its on value flips it, and so does its off value (#1012): GrandOrgue's
  // on-off events, for a tab that sends one message going down and another
  // coming up, each a change.
  ToggleBoth,
  // An endless encoder (D#1653): 1 to 63 turns a control up by that many
  // steps, 65 to 127 down by 128 minus the value.
  Relative,
};

struct MidiBinding {
  MidiSource source;
  MidiTargetKind targetKind = MidiTargetKind::None;
  Id targetId = 0;
  MidiTrigger trigger = MidiTrigger::Toggle;
  // Kept in step with `trigger` for the older text form; Toggle is latching.
  bool latching = true;
  // A shoe wired backwards is common enough to deserve a flag rather than a
  // rewiring.
  bool invert = false;
  // The window of values this binding responds to, and the range it maps onto.
  // A console whose shoe only travels 20..100 still has to reach both ends of
  // the swell, and a button that sends 64 rather than 127 still has to count
  // as pressed. 0..127 is the whole range and the usual case.
  int lowValue = 0;
  int highValue = 127;
  // A press that comes within this many milliseconds of the last one this
  // binding took is contact chatter, and is dropped (#926). GrandOrgue's
  // debounce time: it applies to presses that toggle, draw, cancel or fire,
  // and never to a release, so a held piston always lets go. 0 is off.
  int debounceMs = 0;
  // A switch worked by one value of its message (#923), GrandOrgue's fixed
  // value events: highValue works it, lowValue lets a held one go, and every
  // other value is for another switch. A console that sends controller 20
  // with values 1 to 40 for its forty tabs is forty rows on one controller.
  bool exactValues = false;
  // A switch carried by one bit of its controller (#924), GrandOrgue's
  // bitfield event: a console that reports a group of tabs as one value,
  // bit 0 for the first tab. The switch follows its bit on every message.
  // -1 is not a bitfield.
  int bit = -1;
  // Learned with Keep both (#1654): the message keeps the controls of other
  // kinds it already works, on every load. Saved as the option `also`.
  bool alongside = false;

  // A source value, normalised to 0..127 across this binding's own window.
  int scale(int raw) const {
    const int lo = std::min(lowValue, highValue);
    const int hi = std::max(lowValue, highValue);
    if (hi <= lo) return raw;
    const int clamped = raw < lo ? lo : (raw > hi ? hi : raw);
    return ((clamped - lo) * 127) / (hi - lo);
  }
  // Whether a raw value counts as "pressed" for a switch. Half-way up its own
  // window, so a console that sends 64 for a press still registers. For a
  // switch the window is its off value and its on value (#922), and a button
  // that sends the higher value for off is read the other way round, as
  // GrandOrgue's on/off events do. A key with no window of its own is pressed
  // at any velocity.
  bool isOn(int raw) const {
    if (source.kind == MidiSourceKind::Note && lowValue == 0 && highValue == 127) return raw > 0;
    const int lo = std::min(lowValue, highValue);
    const int hi = std::max(lowValue, highValue);
    const bool high = raw > lo + (hi - lo) / 2;
    return lowValue > highValue ? !high : high;
  }
  // Whether it works a control that acts once a press: a piston, a page turn.
  // On values the player set, as for a switch: a button that sends 1 for on
  // and 2 for off fired at both. On the whole range any value above 0 does, so
  // a button that sends 20 works it too.
  bool fires(int raw) const {
    const bool ranged = source.kind == MidiSourceKind::Note || source.kind == MidiSourceKind::ControlChange ||
                        source.kind == MidiSourceKind::Rpn || source.kind == MidiSourceKind::Nrpn;
    return ranged && (lowValue != 0 || highValue != 127) ? isOn(raw) : raw > 0;
  }
};

// What a matched message wants done. The engine applies these; the map itself
// never touches audio state, which keeps it testable without one.
struct MidiAction {
  MidiTargetKind kind = MidiTargetKind::None;
  Id targetId = 0;
  bool engage = false;  // for Switch
  // A press on a binding that toggles: the switch flips from where it is
  // now, which the map cannot know -- a cancel or the mouse may have moved
  // it since this button last did.
  bool toggled = false;
  int value = 0;        // for ContinuousControl, 0..127
  // An encoder's turn: the control moves by `delta` from where it is.
  bool relative = false;
  int delta = 0;
  // Further continuous controls the same controller drives -- one pedal for
  // two swell boxes -- each with its own window; further manuals one control
  // steps a keyboard through; or further switches one button works (#551),
  // each with its own trigger: ask switchAction() what each one does.
  // Null when there are none.
  const std::vector<MidiBinding>* alsoDrives = nullptr;
  // A switch whose own binding has nothing to do with this message -- a
  // toggle's release -- while the other switches on the same message may:
  // the action carries them, and its own target is left alone.
  bool idle = false;
  // A mapping has this message and asks nothing of it now: a press too soft
  // for its values, a pedal still on its way. No keyboard plays it then.
  bool taken = false;
  // Contact chatter: the controls beside this one pass it over too.
  bool chatter = false;
  bool valid() const { return kind != MidiTargetKind::None; }
};

// A controller send that names a parameter: CC 101/100 (registered) or 99/98
// (non-registered) carry `number`, 0..16383, and data entry (CC 6) the value.
// GrandOrgue's RPN and NRPN sends.
enum class MidiParameter { None, Registered, NonRegistered };
// A console display a send writes text to (#928).
enum class MidiDisplay { None, Lcd, Text };

// A message sent when something on the console changes: the lamp in a
// drawstop, the LED by a piston, a motorised fader following its swell box.
// GrandOrgue's Send tab. Kept apart from the bindings, because a console very
// often listens on one number and lights its lamp on another.
struct MidiSend {
  MidiTargetKind targetKind = MidiTargetKind::None;
  Id targetId = 0;
  MidiSourceKind kind = MidiSourceKind::Note;
  int channel = 1;  // 1..16
  // The note, controller, program or parameter. For a manual, how far the
  // keys played on it are moved before they are sent: they go out as notes.
  int number = 0;
  // A switch sends `high` when it comes on and `low` when it goes off; a
  // negative `low` sends nothing when it goes off. A control is sent across
  // low..high, so a fader that wants 0..100 gets 0..100. A manual sends its
  // keys at velocity `low`, or as played when it is 0.
  int low = 0;
  int high = 127;
  // A note's "off" as a Note Off message (8n) in place of a Note On (9n) at
  // the off velocity: some consoles' lamps go out only on a Note Off.
  bool noteOff = false;
  // A controller send that names a parameter, sent by number and data entry.
  MidiParameter parameter = MidiParameter::None;
  // A switch's hex send: the whole MIDI messages it sends when it comes on
  // and when it goes off, one or several, system exclusive or any other.
  // Empty sends nothing. Like every send, it goes out again after each load,
  // so a controller's mode message (a pad grid's programmer layout) reaches
  // it every time.
  std::vector<uint8_t> sysExOn, sysExOff;
  // A switch's program change sends `number` when it comes on, and this
  // program when it goes off; negative sends nothing when it goes off.
  int offProgram = -1;
  // Text for a console display (#928), as GrandOrgue sends it: the object's
  // name, or a control's value as a percentage. Lcd is the 32-character
  // panel, F0 7D 01 <id high> <id low> <colour> <text> F7, its id in
  // `number` and its colour in `low`; Text the 16-character string, F0 7D 19
  // <id> <text> F7. `high` is 1 for the value, 0 for the name. Kind SysEx.
  MidiDisplay display = MidiDisplay::None;
  // Where on the display's line the text goes, as GrandOrgue's
  // MIDISendStart and MIDISendLength (#1012): the text, cut or padded to
  // `length` characters, is written from character `start` of one line kept
  // for that display, and the whole line is sent, so several objects share
  // one display. 0 and 0: the text fills the line from its start.
  int start = 0;
  int length = 0;
  bool placed() const { return start > 0 || length > 0; }
  // The MIDI output it goes to, by its label in Settings > MIDI output
  // (outputForSend); empty for every output (#1001).
  std::string device;

  bool operator==(const MidiSend& o) const {
    return targetKind == o.targetKind && targetId == o.targetId && kind == o.kind &&
           channel == o.channel && number == o.number && low == o.low && high == o.high &&
           sysExOn == o.sysExOn && sysExOff == o.sysExOff && offProgram == o.offProgram &&
           noteOff == o.noteOff && parameter == o.parameter && display == o.display &&
           start == o.start && length == o.length && device == o.device;
  }
  bool showsValue() const { return display != MidiDisplay::None && high == 1; }
};

// Whole MIDI messages from hex bytes: "F0 7D 01 F7, B0 07 7F", spaces and
// commas between bytes or none. A system exclusive message runs from F0 to
// F7; a note, controller, pressure or pitch bend takes two data bytes, a
// program change or channel pressure one. An empty text is no message.
// False for anything else, a message cut short among them.
bool parseMidiText(const std::string& text, std::vector<uint8_t>& out);
// The bytes as "F0 7D 01 F7, B0 07 7F", one message after another.
std::string midiText(const std::vector<uint8_t>& bytes);
// The length of the whole message that starts at bytes[at]; 0 when none does.
size_t midiMessageLength(const std::vector<uint8_t>& bytes, size_t at);

// One MIDI message of up to three bytes, built without JUCE.
struct RawMidi {
  uint8_t bytes[3] = {0, 0, 0};
  int size = 0;
};

// What a page turn sends to a score app: a note, a controller or a program
// change on one channel, with one number for forward and one for back. Score
// apps learn whatever message arrives, so any is fine; the default is two
// notes at the top of channel 16, where no keyboard plays.
struct ScorePageMessage {
  enum Kind { Note = 0, Controller = 1, Program = 2 };
  int kind = Note;
  int channel = 16;  // 1..16
  int forward = 127;
  int back = 126;
  bool operator==(const ScorePageMessage& o) const {
    return kind == o.kind && channel == o.channel && forward == o.forward && back == o.back;
  }
};

// The bytes of one page turn: a note is struck and let go, a controller goes
// to 127 and back to 0, as a button sends them. Returns how many messages.
inline int scorePageTurn(const ScorePageMessage& m, bool forward, RawMidi out[2]) {
  const auto ch = static_cast<uint8_t>((m.channel < 1 || m.channel > 16 ? 16 : m.channel) - 1);
  const auto n = static_cast<uint8_t>((forward ? m.forward : m.back) & 0x7F);
  if (m.kind == ScorePageMessage::Program) {
    out[0] = {{static_cast<uint8_t>(0xC0 | ch), n, 0}, 2};
    return 1;
  }
  const uint8_t status = m.kind == ScorePageMessage::Controller ? 0xB0 : 0x90;
  out[0] = {{static_cast<uint8_t>(status | ch), n, 127}, 3};
  out[1] = m.kind == ScorePageMessage::Controller ? RawMidi{{static_cast<uint8_t>(0xB0 | ch), n, 0}, 3}
                                                  : RawMidi{{static_cast<uint8_t>(0x80 | ch), n, 0}, 3};
  return 2;
}

// A key on the computer's keyboard. A switch toggles with it; a control moves
// by `step` each press, so a swell box has one key to open and one to close.
struct KeyShortcut {
  MidiTargetKind targetKind = MidiTargetKind::None;
  Id targetId = 0;
  std::string key;  // the key as the UI describes it, "ctrl + Q"
  int step = 0;

  bool operator==(const KeyShortcut& o) const {
    return targetKind == o.targetKind && targetId == o.targetId && key == o.key &&
           step == o.step;
  }
};

class MidiMap {
public:
  // Room for the rows a button adds as it moves a manual: they never move in
  // memory under a window that reads them.
  MidiMap() { keyboardBindings_.reserve(64); }
  void clear();
  void bind(const MidiBinding& binding);
  // A binding from another map, its device named again in this map's own
  // numbering: each map numbers its devices itself, and a binding copied with
  // the other map's number names whichever device this map gave it (#217).
  void bindFrom(const MidiMap& other, MidiBinding binding);
  // Whether the binding rides beside its message's first one (#1654).
  bool isCross(const MidiBinding& binding) const;
  // Only this target's binding on this source: another switch the same
  // message works keeps it.
  void unbindOne(const MidiSource& source, MidiTargetKind kind, Id targetId);
  void unbindTarget(MidiTargetKind kind, Id targetId);

  // Look up what a message should do. `value` is velocity for a note, the
  // controller value for a CC. A note-off arrives as value 0. `timeMs` is when
  // the message arrived, for a binding's debounce; negative leaves it out.
  // `from` is the value the same controller comes from while it is on its way,
  // a pedal going down: past its press it is pressed still. Negative for a
  // message that stands alone.
  MidiAction actionFor(const MidiSource& source, int value, double timeMs = -1.0, int from = -1) const;
  // What one switch binding does with a message: engage, disengage, toggle,
  // or nothing (an invalid action). actionFor() uses it for the binding it
  // finds; the engine uses it for each further switch the message works.
  // `chatter` is the one actionFor() found for the message.
  MidiAction switchAction(const MidiBinding& b, int value, int from = -1, bool chatter = false) const;
  // Whether the message moves a control across its range, as a shoe does.
  bool movesControl(const MidiSource& source) const;

  const std::vector<MidiBinding>& bindings() const { return ordered_; }
  size_t size() const { return ordered_.size(); }
  // A number for the rows and the sends as they stand: another one after
  // every change, the same in a copy.
  uint32_t changes() const { return changes_; }
  const MidiBinding* bindingFor(MidiTargetKind kind, Id targetId) const;
  // Replace the binding with this source and target, keeping its place: how a
  // learned pedal's window is changed afterwards.
  bool replace(const MidiBinding& binding);
  // Drop every binding the predicate picks, the extra targets of a pedal too.
  void removeBindings(const std::function<bool(const MidiBinding&)>& pick);
  // Keep both (#1654): a message learned for a control of another kind keeps
  // what it already works, so one console button presses a general cancel, a
  // crescendo step and a stepper frame together. bind() moves the message.
  void bindAlongside(const MidiBinding& binding);
  // What bind() would take from other controls: the bindings on this
  // binding's message it does not join. Empty when nothing is lost.
  std::vector<MidiBinding> displacedBy(const MidiBinding& binding) const;
  // Two controls on one message. On a controller with a value for each (#923)
  // they are on the same only where the value is the same.
  static bool sameMessage(const MidiBinding& a, const MidiBinding& b);
  // The controls of other kinds a message works beside the one actionFor()
  // gives, as actions, at most `max` of them into `out`. `from` as above, and
  // `chatter` as actionFor() found it.
  static constexpr int kMaxCross = 8;
  // The most one message works at once: a controller has 128 values, and each
  // can be a control of its own.
  static constexpr int kMaxCrossActions = 128;
  int crossActions(const MidiSource& source, int value, MidiAction* out, int max, int from = -1,
                   bool chatter = false) const;
  // Targets that belong to the program, not the organ: the stepper, the
  // player's generals, the setter, page and tuning buttons. They mean the same
  // on every organ, so they are kept for all of them, and a console can have
  // several buttons for each (two + and two - thumb pistons).
  static bool isConsoleTarget(MidiTargetKind k) {
    switch (k) {
      case MidiTargetKind::StepperNext:
      case MidiTargetKind::StepperPrev:
      case MidiTargetKind::StepperFirst:
      case MidiTargetKind::StepperOff:
      case MidiTargetKind::StepperLast:
      case MidiTargetKind::StepperForward10:
      case MidiTargetKind::StepperBack10:
      case MidiTargetKind::StepperDigit:
      case MidiTargetKind::StepperHundred:
      case MidiTargetKind::StepperForward100:
      case MidiTargetKind::StepperBack100:
      case MidiTargetKind::StepperCurrent:
      case MidiTargetKind::StepperFrame:
      case MidiTargetKind::DivisionalLevelUp:
      case MidiTargetKind::DivisionalLevelDown:
      case MidiTargetKind::ConsoleNextPage:
      case MidiTargetKind::ConsolePrevPage:
      case MidiTargetKind::ConsoleNextLayout:
      case MidiTargetKind::ConsoleToggleStopList:
      case MidiTargetKind::ConsoleToggleKeyboard:
      case MidiTargetKind::ConsoleToggleCombinations:
      case MidiTargetKind::TransposeUp:
      case MidiTargetKind::TransposeDown:
      case MidiTargetKind::TemperamentNext:
      case MidiTargetKind::TemperamentPrev:
      case MidiTargetKind::PlayerGeneral:
      case MidiTargetKind::PlayerGeneralCancel:
      case MidiTargetKind::PlayerReversible:
      case MidiTargetKind::PlayerScoped:
      case MidiTargetKind::ScopeShow:
      case MidiTargetKind::ScopeSet:
      case MidiTargetKind::Setter:
      case MidiTargetKind::PedalCombinationsCoupled:
      case MidiTargetKind::VoicingEqPreset:
      case MidiTargetKind::VoicingEqPresetNext:
      case MidiTargetKind::VoicingEqPresetPrev:
      case MidiTargetKind::QuitProgram:
      case MidiTargetKind::PowerOffComputer:
      case MidiTargetKind::Temperament:
      case MidiTargetKind::ScorePageForward:
      case MidiTargetKind::ScorePageBack:
      case MidiTargetKind::ScoreCommand:
      case MidiTargetKind::RecorderRecord:
      case MidiTargetKind::RecorderPlay:
      case MidiTargetKind::PairLevel:
      case MidiTargetKind::VoicingLevelDown:
      case MidiTargetKind::VoicingLevelUp:
      case MidiTargetKind::VoicingTuneDown:
      case MidiTargetKind::VoicingTuneUp:
      case MidiTargetKind::ReverbWet:
      case MidiTargetKind::MasterVolume:
      case MidiTargetKind::MetronomeOn:
      case MidiTargetKind::MetronomeTempo:
      case MidiTargetKind::MetronomeBeats:
      case MidiTargetKind::PitchStep:
      case MidiTargetKind::Panic:
      case MidiTargetKind::VolumeUp:
      case MidiTargetKind::VolumeDown:
      case MidiTargetKind::ConsoleDisplay:
        return true;
      default:
        return false;
    }
  }
  // The combination buttons (Settings > MIDI > Combination buttons), which an
  // organ can have a copy of its own of.
  static bool isCombinationTarget(MidiTargetKind k) {
    switch (k) {
      case MidiTargetKind::StepperHundred:
      case MidiTargetKind::StepperForward100:
      case MidiTargetKind::StepperBack100:
      case MidiTargetKind::StepperNext:
      case MidiTargetKind::StepperPrev:
      case MidiTargetKind::StepperFirst:
      case MidiTargetKind::StepperOff:
      case MidiTargetKind::StepperLast:
      case MidiTargetKind::StepperForward10:
      case MidiTargetKind::StepperBack10:
      case MidiTargetKind::StepperDigit:
      case MidiTargetKind::StepperCurrent:
      case MidiTargetKind::StepperFrame:
      case MidiTargetKind::DivisionalLevelUp:
      case MidiTargetKind::DivisionalLevelDown:
      case MidiTargetKind::PlayerGeneral:
      case MidiTargetKind::PlayerGeneralCancel:
      case MidiTargetKind::PlayerDivisional:
      case MidiTargetKind::PlayerDivisionalCancel:
      case MidiTargetKind::PlayerReversible:
      case MidiTargetKind::PlayerScoped:
      case MidiTargetKind::ScopeShow:
      case MidiTargetKind::ScopeSet:
      case MidiTargetKind::Setter:
      case MidiTargetKind::PedalCombinationsCoupled: return true;
      default: return false;
    }
  }
  // Targets moved across a range, as a shoe is: a learned controller sets
  // them from its value, and one controller can drive several.
  static bool isContinuousTarget(MidiTargetKind k) {
    return k == MidiTargetKind::ContinuousControl || k == MidiTargetKind::RankLevel ||
           k == MidiTargetKind::DivisionLevel || k == MidiTargetKind::PairLevel || k == MidiTargetKind::GroupLevel ||
           k == MidiTargetKind::MixLevel ||
           k == MidiTargetKind::ReverbWet || k == MidiTargetKind::MasterVolume;
  }
  // The pistons a controller can work a value each, as a notation program
  // sends one controller with a value per registration: value 1 the first
  // general, value 2 the second. Fired on their own value, and on no other.
  static bool isDivisionalPiston(MidiTargetKind k) {
    return k == MidiTargetKind::PlayerDivisional || k == MidiTargetKind::PlayerDivisionalCancel;
  }
  // The sequencer's frame with no number of its own: each program change goes
  // to the frame of its number (D#1214).
  static constexpr int kLastShownFrame = 998;
  static bool isFrameByProgram(MidiTargetKind k, Id targetId) {
    return k == MidiTargetKind::StepperFrame && targetId == 0;
  }
  // Learned from one program, it answers every one on that channel and device.
  static void takeEveryProgram(MidiBinding& b) {
    if (!isFrameByProgram(b.targetKind, b.targetId)) return;
    b.source.number = kProgramRange;
    b.lowValue = 0;
    b.highValue = kLastShownFrame;
  }
  static bool isValuePiston(MidiTargetKind k) {
    return k == MidiTargetKind::PlayerGeneral || k == MidiTargetKind::PlayerGeneralCancel ||
           k == MidiTargetKind::PlayerReversible || k == MidiTargetKind::PlayerScoped ||
           k == MidiTargetKind::PlayerDivisional || k == MidiTargetKind::PlayerDivisionalCancel ||
           k == MidiTargetKind::StepperNext || k == MidiTargetKind::StepperPrev ||
           k == MidiTargetKind::StepperFirst || k == MidiTargetKind::StepperLast ||
           k == MidiTargetKind::StepperForward10 || k == MidiTargetKind::StepperBack10 ||
           k == MidiTargetKind::StepperOff || k == MidiTargetKind::StepperForward100 ||
           k == MidiTargetKind::StepperBack100;
  }
  // A raw controller value through a binding's window and sense, 0..127.
  static int controlValue(const MidiBinding& b, int raw) {
    const int v = b.scale(raw);
    return b.invert ? 127 - v : v;
  }
  // The same for the message that arrived. A program range reads the program
  // number, and a program outside the range gives -1: the control stays where
  // it is, and that program is free for a piston.
  static int controlValue(const MidiBinding& b, const MidiSource& s, int raw) {
    if (b.source.kind == MidiSourceKind::ProgramChange && b.source.number == kProgramRange) {
      // A range of plain programs takes a program in any bank by its number,
      // as it did before banks were read.
      const int n = std::max(b.lowValue, b.highValue) <= 127 ? programPart(s.number) : s.number;
      if (n < std::min(b.lowValue, b.highValue) || n > std::max(b.lowValue, b.highValue)) return -1;
      // Across the range, whatever its width: a range of banked programs is
      // wider than a controller's 0..127.
      const int lo = std::min(b.lowValue, b.highValue), hi = std::max(b.lowValue, b.highValue);
      const int v = hi > lo ? ((n - lo) * 127) / (hi - lo) : n;
      return b.invert ? 127 - v : v;
    }
    return controlValue(b, raw);
  }
  // A tab moved on and then off, as the MIDI window heard it (#927), made
  // into the rows that work a switch. One message at two values is one row
  // that follows the tab; two messages are a row that draws it and a row that
  // cancels it. `base` carries the switch's own settings.
  static std::vector<MidiBinding> bindingsForOnOff(const MidiBinding& base, const MidiSource& on,
                                                   int onValue, const MidiSource& off, int offValue);
  // A momentary button that works a latching switch (#1640): a lit tab that
  // sends a message going down and another coming up, the program keeping
  // its lamp. Each press flips the switch; the release does nothing.
  static std::vector<MidiBinding> bindingsForButton(const MidiBinding& base, const MidiSource& press);
  // The send that gives a console back what it sent for that tab (#1245):
  // its lamp or magnet follows the switch with the same messages. One
  // message at two values is sent at those values; two messages go out as a
  // hex send, each whole.
  static MidiSend sendForOnOff(MidiTargetKind kind, Id targetId, const MidiSource& on, int onValue,
                               const MidiSource& off, int offValue);

  // --- learn -------------------------------------------------------------
  // Arm a target, then feed it the next message that arrives. This is how a
  // player maps a console: touch the thing on screen, then move the control.
  void beginLearn(MidiTargetKind kind, Id targetId, bool latching = true);
  // Learn with an explicit behaviour, which is what the console's right-click
  // menu offers.
  void beginLearnAs(MidiTargetKind kind, Id targetId, MidiTrigger trigger);
  // Every binding aimed at this target, so the console can say what a drawstop
  // is currently mapped to. A stop can have two: one to draw it, one to cancel.
  std::vector<const MidiBinding*> bindingsFor(MidiTargetKind kind,
                                              Id targetId) const;
  // Every binding a target has, replaced at once: what the MIDI window does
  // when a row is edited. A row whose source is not set yet is skipped.
  void setBindingsFor(MidiTargetKind kind, Id targetId,
                      const std::vector<MidiBinding>& bindings);
  // What setBindingsFor() would take from other controls of other kinds
  // (#1654): rows new to their message, not marked to keep the others.
  std::vector<MidiBinding> conflictsFor(MidiTargetKind kind, Id targetId,
                                        const std::vector<MidiBinding>& bindings) const;

  // --- send ----------------------------------------------------------------
  const std::vector<MidiSend>& sends() const { return sends_; }
  std::vector<MidiSend> sendsFor(MidiTargetKind kind, Id targetId) const;
  void setSendsFor(MidiTargetKind kind, Id targetId, const std::vector<MidiSend>& sends);
  bool hasSends(MidiTargetKind kind, Id targetId) const;
  // The message a switch's send makes when it comes on or goes off. False
  // when there is nothing to send: a program change going off, or a negative
  // off value.
  static bool switchMessage(const MidiSend& s, bool on, RawMidi& out);
  // The message a control's send makes for a value 0..127.
  static bool controlMessage(const MidiSend& s, int value, RawMidi& out);
  // A key played on a manual, sent on as a note.
  static bool keyMessage(const MidiSend& s, int note, int velocity, bool on, RawMidi& out);
  // Every byte a send puts out for `state`: 0 or 1 for a target that is on or
  // off, 0..127 for a control. Whole messages, one after another: a parameter
  // send is three controllers, a hex send whatever it holds. Empty when the
  // state sends nothing.
  static std::vector<uint8_t> sendBytes(const MidiSend& s, int state);
  // A display send's message with its text (#928): ASCII, accented letters
  // without their accents, cut or padded with spaces to the display's width.
  static std::vector<uint8_t> displayBytes(const MidiSend& s, const std::string& utf8);
  // A placed send's text written into the display's line (as wide as the
  // display, spaces when new): from `start`, cut or padded to `length`, or to
  // the line's end when `length` is 0. Returns the whole line.
  static std::string placeOnLine(const MidiSend& s, const std::string& utf8, std::string& line);
  // The text a display send shows: the object's name, or a control's value
  // 0..127 as a percentage.
  static std::string displayText(const MidiSend& s, const std::string& name, int value);
  // The targets a send follows as on or off: a stop's switch, and the
  // program's buttons that light, a general or the setter among them.
  static bool sendsOnOff(MidiTargetKind k);
  // Whether a target has a state for a send to follow at all: the on/off ones,
  // a control and a manual. A button that only acts, a page turn, has none;
  // a sequencer button has the frame number, for a display (#1369).
  static bool hasSendState(MidiTargetKind k) {
    return sendsOnOff(k) || k == MidiTargetKind::ContinuousControl || k == MidiTargetKind::Keyboard ||
           showsFrame(k);
  }

  // --- computer keyboard ----------------------------------------------------
  const std::vector<KeyShortcut>& shortcuts() const { return shortcuts_; }
  std::vector<KeyShortcut> shortcutsFor(MidiTargetKind kind, Id targetId) const;
  void setShortcutsFor(MidiTargetKind kind, Id targetId,
                       const std::vector<KeyShortcut>& shortcuts);
  // Every shortcut on this key. One key can work several things -- a key that
  // draws a whole chorus is a GrandOrgue habit.
  std::vector<KeyShortcut> shortcutsForKey(const std::string& key) const;
  // Drop what belongs to an organ, keeping only the program's own targets:
  // how the console-wide file is cut from the whole map.
  void keepOnlyConsoleSendsAndShortcuts();

  void cancelLearn();
  bool learning() const { return learnKind_ != MidiTargetKind::None; }
  MidiTargetKind learningKind() const { return learnKind_; }
  MidiTrigger learningTrigger() const { return learnTrigger_; }
  // The controls of other kinds that learning this message would take (#1654).
  std::vector<MidiBinding> learnDisplaces(const MidiSource& source) const;
  Id learningTarget() const { return learnTarget_; }
  // Whether the learn waiting takes this message: a shoe or a level learns a
  // controller, anything else any press. Changes nothing, so the audio
  // thread can ask it.
  bool learnTakes(const MidiSource& source) const;
  // Returns true when the message completed a binding.
  // `alongside` keeps what the message already works (#1654).
  bool learnFrom(const MidiSource& source, bool alongside = false);

  // --- persistence -------------------------------------------------------
  // A flat text form, one binding per line. Deliberately not the organ file:
  // the mapping belongs to the player's hardware, and must never be written
  // back into a licensed sample set.
  std::string toText() const;
  // A saved line's device: its name, and the identifier after it if any.
  std::string deviceIdentifierField(int deviceId) const;
  int readDevice(const std::string& name, std::istream& rest);
  bool fromText(const std::string& text);
  // The lines the last fromText could not read and skipped, by their number
  // from 1, so the loader can name them in the log (#1012).
  struct UnreadLine {
    int number = 0;
    std::string text;
  };
  const std::vector<UnreadLine>& unreadLines() const { return unread_; }

  // Which keyboard each MIDI channel plays. Not a binding — a binding turns one
  // message into one action, and this decides where a whole channel's keys go —
  // but it belongs in the same file, because it is the same kind of thing: the
  // player's own console wiring, which is theirs and not the organ's.
  // --- keyboards -----------------------------------------------------------
  // What reaches a manual, and how. A channel number alone is nowhere near
  // enough for a real rig, so this follows GrandOrgue's manual receiver, which
  // is the one place any of this is written down.
  //
  // Every field earns its place on a console someone actually owns:
  //
  //   deviceId/channel  Two keyboards both send note 60 on channel 1.
  //   lowKey/highKey    Splitting ONE physical keyboard across two manuals, or
  //                     taking the bottom octave of a 61-note board as a pedal.
  //   transpose         The same split again, moved back into range — and an
  //                     organ whose compass starts somewhere other than the
  //                     keyboard's.
  //   velocity window   A console whose keys bottom out at 100, or one that
  //                     sends a fixed 64. An INVERTED window (low > high)
  //                     flips the sense, which is how a normally-closed
  //                     contact is handled.
  //   ignoreVelocity    Tracker action: the key is down or it is not, and a
  //                     velocity-sensitive sample would be wrong. A new
  //                     binding takes the player's choice for every organ,
  //                     on unless turned off (#1426): a pipe speaks the same
  //                     however the key is struck. A saved binding keeps what
  //                     it was saved with.
  //   shortOctave       Historic keyboards whose bottom octave omits the
  //                     accidentals and puts other notes on those keys.
  //   debounceMs        Old contacts chatter. Without this one key press
  //                     retriggers the pipe several times.
  struct KeyboardBinding {
    int deviceId = 0;  // 0 = any console
    int channel = 0;   // 0 = any channel
    int lowKey = 0, highKey = 127;
    int transpose = 0;
    int lowVelocity = 1, highVelocity = 127;
    bool ignoreVelocity = newKeyboardsIgnoreVelocity();
    bool shortOctave = false;
    int debounceMs = 0;
    Id keyboardId = 0;

    bool operator==(const KeyboardBinding&) const = default;
  };

  // One key press, after a binding has had its say.
  struct KeyHit {
    Id keyboardId = 0;
    int midiNote = 60;
    int velocity = 64;
    bool on = true;
    // Played through a short-octave binding: the binding has already moved
    // the note, so the organ's own key map is not applied on top.
    bool shortOctave = false;
  };

  // Every manual this key press reaches. More than one is legitimate: a split
  // keyboard sends the same note to two manuals, and so does a coupled rig.
  // Appends to `out` and returns how many it added.
  int matchKeyboards(int deviceId, int channel, int note, int velocity,
                     double timeMs, std::vector<KeyHit>& out) const;

  // True when any manual binding could answer for this console and channel:
  // a binding names a device (or any) and a channel (or any). A note on a
  // channel NO binding claims keeps the organ's own default assignment
  // rather than going silent, so a partially mapped rig still plays every
  // manual — and so do the on-screen keys, which arrive with no device and
  // match no device-specific binding.
  bool hasChannelBinding(int deviceId, int channel) const;

  void addKeyboardBinding(const KeyboardBinding& b);
  // The channel a keyboard added by hand starts on: any while no manual has a
  // keyboard, else one no manual has, `preferred` when it is free. A row on
  // any channel beside others played its manual from their keys too: the
  // pedal from the low keys of every manual (D#1757). Any when all 16 are had.
  int channelForAddedKeyboard(int preferred) const;
  // The longest Debounce among the rows that take this key, in milliseconds.
  int keyDebounce(int deviceId, int channel, int note) const;
  // What a channel plays, moved to this manual: each console keeps one row on
  // the channel, with its own values. A keyboard split between manuals plays
  // the one manual over its whole range, each key its own note. A channel
  // with no row gets one for every console.
  void moveChannel(int channel, Id keyboardId);
  // A keyboard's `row`th binding, counted in the order keyboardBindings()
  // lists that keyboard's, or null. Replaced in place, so nothing allocates.
  const KeyboardBinding* keyboardBindingAt(Id keyboardId, int row) const;
  bool replaceKeyboardBinding(Id keyboardId, int row, const KeyboardBinding& b);
  // Gives one keyboard's bindings to another, each in its place in the list.
  int moveKeyboardBindings(Id from, Id to);
  void removeKeyboardBindingsFor(Id keyboardId);  // Drop every claim on this channel from a DIFFERENT keyboard, for the same
  // console. Two manuals on one channel make one of them unreachable, and
  // nothing on screen says which, so an assignment takes the channel rather
  // than sharing it. `deviceId` 0 (any console) collides with everything.
  void releaseChannel(int channel, int deviceId, Id keepKeyboardId);
  // The player's file is theirs: nothing here rewrites it (#1640).
  //   - A binding listed twice over, identical in every field, would play
  //     every note twice: the copies are dropped from memory only.
  //   - A binding for a keyboard this organ does not have (a file written for
  //     another set) does nothing. It is kept and counted, so the player can
  //     be told.
  //
  // Manuals sharing a channel are NOT a fault. One keyboard playing two
  // divisions is a coupler a player can build for themselves, and a rig with
  // more manuals than keyboards has no other way to reach them. Up to 0.5.3
  // every binding in such a collision was dropped, which made the mapping
  // impossible to keep.
  int dropRepeatedKeyboardBindings();
  int unknownKeyboardBindings(const std::vector<Id>& organKeyboards) const;
  // An input only the mappings that name it may take: the split keyboard's
  // (#358). Its notes are the player's keys already routed, on channels of its
  // own, and a mapping made for any input would take them a second time.
  void setExclusiveDevice(int deviceId) { exclusiveDevice_ = deviceId; }
  // A plugin hears only its host, whose messages name no device: a mapping
  // learned on a named device in the program answers them too (#1600).
  void setHostOnly(bool on) { hostOnly_ = on; }
  bool hostOnly() const { return hostOnly_; }
  int exclusiveDevice() const { return exclusiveDevice_; }

  const std::vector<KeyboardBinding>& keyboardBindings() const {
    return keyboardBindings_;
  }
  void clearKeyboardBindings() { keyboardBindings_.clear(); }
  // True when nothing is mapped, in which case the caller falls back to the
  // organ's own default assignment rather than going silent.
  bool keyboardBindingsEmpty() const { return keyboardBindings_.empty(); }

  // The consoles this map knows about, by name. Owned here because a saved
  // mapping refers to them by name and has to resolve them on load.
  MidiDeviceMap& devices() { return devices_; }
  const MidiDeviceMap& devices() const { return devices_; }

private:
  MidiDeviceMap devices_;
  std::vector<KeyboardBinding> keyboardBindings_;
  int exclusiveDevice_ = 0;
  bool hostOnly_ = false;
  // Whether a binding's device stops a message from this device reaching it.
  bool deviceMisses(int bindingDevice, int deviceId) const {
    return bindingDevice != MidiDeviceMap::kAnyDevice && bindingDevice != deviceId &&
           !(hostOnly_ && deviceId == MidiDeviceMap::kAnyDevice);
  }
  // Last time each (binding, note) fired, for debouncing. Mutable because
  // matching is const from the caller's point of view — it asks a question —
  // but debouncing is inherently stateful.
  mutable std::unordered_map<int64_t, double> keyLastMs_;
  // The same for a stop's or a piston's message, and for the value when the
  // controller has one for each control.
  struct PressClock {
    MidiSource source;
    int value = -1;
    double lastMs = 0.0;
  };
  mutable std::array<PressClock, 32> pressClocks_{};
  // Whether this message is a press that comes too soon after the last.
  bool chatters(const MidiSource& key, const MidiBinding& first, int value, double timeMs) const;
  std::unordered_map<MidiSource, MidiBinding, MidiSourceHash> bySource_;
  using SourceIt = std::unordered_map<MidiSource, MidiBinding, MidiSourceHash>::const_iterator;
  // The binding a message answers to, most specific first; bySource_.end()
  // for none.
  SourceIt findBinding(const MidiSource& source) const;
  // What one binding does with a message that `key` matched. `primary`: the
  // message's first binding, which carries the further ones of its kind.
  MidiAction bindingAction(const MidiSource& key, const MidiBinding& b, const MidiSource& source, int value,
                           bool primary, int from, bool chatter) const;
  // Each binding that names a device, by its message with no device: what a
  // host's message finds in a plugin.
  std::unordered_map<MidiSource, MidiSource, MidiSourceHash> byAnyDevice_;
  // A controller learned for a second continuous control keeps the first: one
  // expression pedal commonly works two swell boxes (#90).
  std::unordered_map<MidiSource, std::vector<MidiBinding>, MidiSourceHash> alsoDrives_;
  // Controls of other kinds the same message works, kept by Keep both (#1654).
  std::unordered_map<MidiSource, std::vector<MidiBinding>, MidiSourceHash> crossDrives_;
  // Per controller and value, the divisional pistons beyond the first that
  // answer it: what a value piston's action carries as alsoDrives.
  std::unordered_map<MidiSource, std::map<int, std::vector<MidiBinding>>, MidiSourceHash> valueShares_;
  std::vector<MidiBinding> ordered_; // stable order for the UI and for saving
  std::vector<UnreadLine> unread_;
  std::vector<MidiSend> sends_;
  std::vector<KeyShortcut> shortcuts_;
  uint32_t changes_ = 0;
  void changed();
  // Latching switches remember their own state: the console sends "button
  // pressed", not "stop is now on".
  mutable std::unordered_map<Id, bool> latchState_;

  MidiTargetKind learnKind_ = MidiTargetKind::None;
  Id learnTarget_ = 0;
  bool learnLatching_ = true;
  MidiTrigger learnTrigger_ = MidiTrigger::Toggle;

  void rebuildOrdered();
  // bind() for one row of several: the same control on another value of the
  // controller is a second button for it.
  void addRow(const MidiBinding& binding);
  // A message's first binding gone: the first of its other kinds takes its place.
  void promoteCross(const MidiSource& source);
  static bool joinsKind(MidiTargetKind k);
};

// A stop drawn on two pages is two switches on a Hauptwerk console: the stop
// itself, and a copy on the other page that the organ marks as taking no MIDI
// (AccessibleForInput N), each following the other through a plain linkage.
// The copy's MIDI is the stop's: one set of events, learned and shown from
// either page (#870). Maps each such copy to its stop; a switch with no
// single stop to follow is left out and keeps its own.
std::unordered_map<Id, Id> switchMidiOwners(const OrganModel& model);

// The switches that always move together: each follows the other through a
// plain linkage, straight or by way of a third. Caen draws a coupler on three
// pages and lets every copy take MIDI, so none is another's copy above. Maps
// each to one of its group, the lowest that latches; a switch on its own is
// left out.
std::unordered_map<Id, Id> switchesTogether(const OrganModel& model);

// Moves whatever a saved map holds for a copy onto its stop: the events it
// answers, what it sends, its computer keys. A stop that already has its own
// keeps them, beside the copy's. Returns how many rows moved.
int moveSwitchMidiToOwners(MidiMap& map, const std::unordered_map<Id, Id>& owners);

// What was learned on a manual's picture joins the manual that moves it: its
// keys, what it sends and the controls that bring it to a keyboard. Returns
// how many moved.
int moveKeyboardMidi(MidiMap& map, Id picture, Id manual);

} // namespace mp
