// The rendered console: controls made from the master art (art/master), each
// in its division's colour with its name under the glaze, at the size the
// page gives it. The master pictures are linked into the program.
#pragma once

#include "ConsoleArt.h"

#include <memory>

namespace juce {
class Image;
}

namespace composite {

class RenderedArt : public ConsoleArt {
 public:
  RenderedArt();
  ~RenderedArt() override;
  void begin(const std::string& folder, int package) override;
  ArtImage control(const Control& c) override;
  ArtImage key(const ConsoleKey& k) override;
  ArtImage background(const ConsoleLayout& page) override;
  bool lettered() const override { return true; }
  // Makes the pictures that are not there yet, on every processor core, and
  // removes the ones no control uses any more.
  bool finish(std::string& error) override;
  // The first half of it: what was in the folder stays.
  bool write(std::string& error);
  // A control's picture by itself, on or off, without a file.
  juce::Image picture(const Control& c, bool on);

  // The page as the player will show it, everything off or on: for the
  // program's Console tab. A second picture of a page little changed is quick.
  juce::Image pageImage(const ConsoleLayout& page, bool on);
  // One key by itself, up or down, for the Voice tab's keyboard.
  juce::Image keyImage(const ConsoleKey& k, bool on);
  // A piece of a page by itself: the "oak" behind it all, a "panel" for stops,
  // the "desk", the "plate" a name stands on, and what a manual or a
  // pedalboard lies in, the "keybed" and the "boards".
  static bool isPart(const std::string& name);
  juce::Image partImage(const std::string& name, int width, int height);
  ArtImage part(const std::string& name, int width, int height);
  bool drawPage(const ConsoleLayout& page, bool on, const std::string& pngFile);

 private:
  struct Shop;
  std::unique_ptr<Shop> shop_;
};

// The art a composite's style asks for: "stock" or the rendered set.
std::unique_ptr<ConsoleArt> artFor(const std::string& style);

}  // namespace composite
