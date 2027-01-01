// The organ that is open as a session, and a session as an organ file.
#pragma once

#include "EditSession.h"

#include <juce_core/juce_core.h>

#include <memory>

namespace mp {
class MasterpieceProcessor;
}

namespace mp::editor {

// The organ the program has open: a changed organ with its changes, any other
// with none.
std::unique_ptr<EditSession> openSession(MasterpieceProcessor& p, std::function<std::optional<Box>(Thing)> box = {});

// The organ file that is open, to be saved in; none for any other organ, which
// is only read.
juce::File fileOf(const MasterpieceProcessor& p);

// <organs folder>/GrandOrgue/<name>/<name>.organ, beside the installed ones
// and free of another organ's.
juce::File freeFileFor(const juce::File& organsFolder, const juce::String& name);

// Names the organ and gives it a number of its own, for all the steps.
void christen(EditSession& s, const juce::String& name);

// Writes the changes over what `to` said before, or over what `from` says
// where it is another file, and takes the pictures along.
juce::Result writeOrgan(EditSession& s, const juce::File& to, const juce::File& from = {});

}  // namespace mp::editor
