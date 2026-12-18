// The organ editor: a window of Mastersynth's own beside the console. It
// lists the loaded organ's divisions and stops and voices each rank with
// sliders: level, brightness, even harmonics, harmonic count, speech time,
// chiff, wind noise, detune, release; its type, footage and breaks; the
// organ's style. Every change is saved to the organ's *.synth.organ source
// and heard on the next note: voicing at once, level, type, footage, breaks
// and style after a reload of the organ.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace mp { class MasterpieceProcessor; }

namespace mastersynth {

void openOrganEditor(juce::Component& mainEditor, mp::MasterpieceProcessor& proc);
void closeOrganEditor();

namespace detail {
// The folder of the organ sources and pipe data (MastersynthHooks.cpp).
juce::File sourcesDir();
// The live pipes voiced again from the sources: no reload.
void revoice(mp::MasterpieceProcessor& proc);
}  // namespace detail

}  // namespace mastersynth
