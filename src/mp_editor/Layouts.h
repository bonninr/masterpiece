// Where new things stand on a page.
#pragma once

#include <juce_graphics/juce_graphics.h>

#include <optional>
#include <vector>

namespace mp::editor {

struct Rows {
  int size = 0;                      // of a knob, as wide as it is high
  std::vector<juce::Point<int>> at;  // their upper left corners
};

// So many knobs in even rows in the middle of `space`, at most `across` in a
// row: as large as all of them have room, up to `most`.
Rows inRows(int count, juce::Rectangle<int> space, int most, int across = 8);

// A page as it is.
struct Ground {
  juce::Rectangle<int> page;
  std::vector<juce::Rectangle<int>> taken;     // what can be touched, and the words
  std::vector<juce::Rectangle<int>> pictures;  // the others on it, smaller than the page
  std::vector<juce::Rectangle<int>> knobs;     // whose rows new ones join
};

// Free places for so many things of one size, one after another as they are
// read: in line with `near`, on the same panel while there is room on it.
// With no free place left they go over what is there.
std::vector<juce::Rectangle<int>> freePlaces(int count, juce::Point<int> size, std::vector<juce::Rectangle<int>> near, const Ground& on);
// Where the first of them goes on an empty panel: under its title.
std::optional<juce::Rectangle<int>> underTitle(juce::Rectangle<int> title, juce::Point<int> size, const Ground& on);

}  // namespace mp::editor
