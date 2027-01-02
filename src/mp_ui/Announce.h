// Spoken word of what changed on the console, for a player who cannot see it.
//
// JUCE's announcement on Windows speaks the text itself, with the system
// voice, whenever any UI Automation client listens: a password manager, the
// touch keyboard or a vendor tool is enough. Players without a screen reader
// heard every stop that moved read out aloud. The words go out only while a
// screen reader is on.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace mp::ui {

// Whether a screen reader runs: Narrator, NVDA and JAWS say so to Windows.
// On macOS, iOS and Linux the announcement reaches the screen reader alone.
bool screenReaderRunning();

// Reads `text` to the screen reader, if one runs.
void announce(const juce::String& text);

// For tests: the probe asked in place of the system, and the sink the words
// go to in place of the screen reader. Empty restores each.
void setAnnounceProbeForTest(std::function<bool()> probe, std::function<void(const juce::String&)> sink);

}  // namespace mp::ui
