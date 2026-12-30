// The player as the Composite window sees it.
#pragma once

#include "Workshop.h"

namespace composite {

class Player {
 public:
  virtual ~Player() = default;
  virtual void play(const juce::File& definition) = 0;
  // Loads the voice alone and plays a few notes on it; `then` once it sounds.
  virtual void hear(const Voice& voice, std::function<void()> then) = 0;
  // The voice it holds now, ready to play; null while another organ is there.
  virtual const Voice* heard() const = 0;
  // The level, tuning and every element of the stop, of its ranks and of
  // single pipes, at once; with `original`, as they were recorded.
  virtual void trim(const Composite& c, const SourceShelf& shelf, const Stop& stop, bool original) = 0;
  virtual void key(int note, bool down) = 0;
  // The last key pressed on any keyboard, and a count that moves with each.
  virtual int lastKey() const = 0;
  virtual juce::uint32 keysPressed() const = 0;
};

}  // namespace composite
