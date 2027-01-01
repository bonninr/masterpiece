// What the editor puts together from the library's pictures: a knob for a
// stop, and a new organ with its console.
#pragma once

#include "EditSession.h"
#include "Library.h"

#include "../mp_audio/OrganExtension.h"

#include <juce_core/juce_core.h>
#include <juce_graphics/juce_graphics.h>

#include <string>
#include <utility>
#include <vector>

namespace mp::editor {

// A picture of the library's in a file's list of them, and on a page with the
// part that is touched at `at`.
EditRef imageOf(EditSession& s, Library& library, const Art& art);
Id addArt(EditSession& s, Library& library, Id page, const Art& art, juce::Point<int> at);
// A new stop with a knob of the library's that bears its name.
Id addKnob(EditSession& s, Library& library, const NewStop& stop, Id page, Art art, juce::Point<int> at);

struct NewOrgan {
  static constexpr int kMostManuals = 5;
  juce::String name;
  std::string kind;  // whose ready stops it starts with, one of kindsOf(); empty: knobs without a stop
  int manuals = 2, keys = 61;
  int pedalKeys = 32;  // 0: no pedal
};

// The kinds of organ the ready panels make, each with its manuals.
std::vector<std::pair<std::string, int>> kindsOf(const std::vector<ReadyPanel>& panels);

// Writes the organ and its pictures: a pedal and manuals with couplers,
// pistons, a tremulant for each and a swell box for the highest.
juce::Result makeOrgan(const NewOrgan& what, const std::vector<ReadyPanel>& panels, Library& library, const juce::File& to);

}  // namespace mp::editor
