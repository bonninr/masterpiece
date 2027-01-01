// The pictures of the library: controls made from the master art
// (art/master), each in its own colour with its name under the glaze, at the
// size asked for, and the pieces a page is built from. The master pictures are
// linked into the program.
#pragma once

#include "Layout.h"

#include <memory>
#include <string>
#include <vector>

namespace juce {
class Image;
}

namespace mp::editor::console {

struct ArtImage {
  int width = 0, height = 0;
  std::vector<std::string> files;  // off then on; a shoe's stages from closed to open
  // How far the picture goes beyond the control on every side, for its stem
  // and shadow. A click counts on the control alone.
  int beyondX = 0, beyondY = 0;
};

class RenderedArt {
public:
  RenderedArt();
  ~RenderedArt();
  // The folder write() fills with what is asked for from here on.
  void begin(const std::string& folder);
  ArtImage control(const Control& c);
  ArtImage key(const ConsoleKey& k);
  // A piece of a page by itself: the "oak" behind it all, a "panel" for stops,
  // the "desk", the "plate" a name stands on, and what a manual or a
  // pedalboard lies in, the "keybed" and the "boards".
  static bool isPart(const std::string& name);
  ArtImage part(const std::string& name, int width, int height);
  // Makes the pictures that are not there yet, on every processor core.
  bool write(std::string& error);
  // The same without a file.
  juce::Image picture(const Control& c, bool on);
  juce::Image partImage(const std::string& name, int width, int height);

private:
  struct Shop;
  std::unique_ptr<Shop> shop_;
};

}  // namespace mp::editor::console
