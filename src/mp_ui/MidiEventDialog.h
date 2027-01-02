// One object's MIDI, in its own window: GrandOrgue's MIDI event dialog.
//
// Right-click a drawstop, a coupler, a piston or a swell shoe on the console
// and choose "MIDI window...". Three tabs:
//
//   Receive   every message that works it. Several are normal: a rocker
//             tab sends one note to draw a stop and another to cancel it,
//             and a stop can be worked from two consoles. Each row has its
//             own behaviour (toggle, held, draws, cancels) or, for a shoe,
//             its own range, and a Listen button that fills it from the
//             console.
//   Send      what the console is sent when the object changes: the lamp in
//             a drawstop, an LED by a piston, a motorised fader.
//   Shortcut  a key on the computer's keyboard.
//
// Manuals keep their own window (ManualDialog), which takes the Send tab
// from here: the keys played on a manual can be sent on to a sound module.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

#include "../mp_audio/MasterpieceProcessor.h"

namespace mp::ui {

class MidiEventDialog {
public:
  // `kind` is Switch, ContinuousControl, or one of the program's own buttons
  // (a player general, a cancel, the setter, the stepper: #226), which the
  // dialog treats like a switch and titles with `name`.
  static void show(MasterpieceProcessor& p, MidiTargetKind kind, Id id,
                   const juce::String& name = {});
  // A stop learned in one step (#1245): the player moves the console's tab
  // on and then off, and the switch answers both; with "Also light the
  // console's lamp" ticked, it also sends them back. The right-click menu's
  // "Learn on and off...".
  static void showLearnOnOff(MasterpieceProcessor& p, Id switchId);

  // The number a MIDI event's box gives (#1428): its item, or for a program
  // the text typed into it, "21" or "21 bank 1024". Text that names no
  // program gives `previous`, and `valid` says so.
  static int numberFrom(MidiSourceKind kind, int selectedId, const juce::String& text, int previous,
                        bool* valid = nullptr);

  // What a player calls the object (#346, #591): for a switch, the name the
  // set gives it, and where that is only a number, the stop or tremulant it
  // works, followed through the organ's switch linkages. mp::switchLabel holds
  // the rule. Shown at the top of the right-click menu and in the MIDI
  // window's title.
  static juce::String targetName(const MasterpieceProcessor& p, MidiTargetKind kind, Id id);
  static juce::String switchName(const OrganModel& m, Id switchId);
  // A mapping's message, for a MIDI menu's header: "CC 7 ch 1".
  static juce::String describeBinding(const MidiBinding& b);
  // The same, with a note named as a player reads it: "Note C2 (36) ch 2".
  static juce::String describeIncoming(const MidiBinding& b);
  // One message, several controls (#1654): asks whether a message that
  // already works `others` keeps them beside `learned`. Keep both is the
  // default answer; Escape cancels.
  // The question's title and text.
  static std::pair<juce::String, juce::String> keepBothText(const MasterpieceProcessor& p, const MidiBinding& learned,
                                                            const std::vector<MidiBinding>& others);
  static void askKeepBoth(const MasterpieceProcessor& p, const MidiBinding& learned,
                          const std::vector<MidiBinding>& others,
                          std::function<void(MasterpieceProcessor::LearnChoice)> done);
  // The rest of an object's mapping, for the same headers: each message it
  // sends ("Sends Note 36 ch 2") and each key ("Key ctrl + Q").
  static juce::StringArray sendAndKeyLines(const MidiMap& map, MidiTargetKind kind, Id id);
  // All of it as a menu's headings, "Not mapped" for none. True when there is
  // something for the menu's Clear to clear (clearObjectMapping).
  static bool addMappings(juce::PopupMenu& menu, const MidiMap& map, MidiTargetKind kind, Id id);
  // "While held" needs a release: a note off, a controller back at 0.
  // A program change or a system exclusive message has none.
  static bool heldOffered(MidiTargetKind kind, MidiSourceKind source);

  // The whole window's content, tabs and all, for the manual's pictures.
  static std::unique_ptr<juce::Component> makeContent(MasterpieceProcessor& p, MidiTargetKind kind, Id id);
  // The Send tab on its own, for the manual window.
  static std::unique_ptr<juce::Component> makeSendPanel(MasterpieceProcessor& p,
                                                        MidiTargetKind kind, Id id);
};

} // namespace mp::ui
