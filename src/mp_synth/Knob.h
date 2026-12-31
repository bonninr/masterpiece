// The knobs of a panel's console page: a plastic cap in a ring, with a lamp
// behind the cap that shines while the stop is drawn. Drawn at any size, so a
// page fills a large screen with sharp pictures.
#pragma once

#include <juce_graphics/juce_graphics.h>

namespace mp::synth {

// A white cap on brass, or a red one on wood for a reed. `size` pixels square,
// and clear around the knob.
juce::Image knobPicture(bool reed, bool lit, int size);

}  // namespace mp::synth
