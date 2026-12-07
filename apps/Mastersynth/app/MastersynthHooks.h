// What Mastersynth adds to Masterpiece's program: its own data folder, the
// synthetic organ it opens by default, and the pipes' sound from the live synth
// in place of recorded samples. The generated Main.cpp (cmake/MastersynthApp.cmake)
// calls these functions and nothing else.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace mp { class MasterpieceProcessor; }

namespace mastersynth {

// First thing in the session: the data folder is Mastersynth's own, so
// Masterpiece's settings are never read or written.
void beginSession();
// Before the window goes: the reverb slider and the data watch, which hold
// the editor and a timer, are released while both still exist.
void endSession();

// The synthetic organ's definition, written on first use (and when the pipe
// data changed) into the data folder.
juce::File defaultOrgan();

// The organ to open for a name on the command line: a *.synth.organ source
// opens its playable copy, nothing opens the default. Every source is
// brought up to date first.
juce::File resolveOrgan(const juce::File& named);

// The organ a file the player opens stands for: a *.synth.organ source gives
// its playable copy, a playable copy itself; any other file, an empty one.
juce::File gateOrgan(const juce::File& chosen);
// Whether a definition names a synthetic stop: a StopType= line.
bool definesSynthStop(const juce::File& file);

// Called after every organ load: the pipes of a synthetic organ get their
// sound from the pipe model. Other organs are left as they are.
void attachSynth(mp::MasterpieceProcessor& proc);

// Once, when the window opens: the reverb (wet) slider beside the status line.
void attachUi(juce::Component& editor, mp::MasterpieceProcessor& proc);

}  // namespace mastersynth
