// The program's own pictures for a console: knobs, tabs, pistons and shoes,
// made with the name of what they work on them, the pieces a page is built
// from, and wood.
#pragma once

#include "../mp_core/OrganEdits.h"

#include <juce_graphics/juce_graphics.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace mp::editor::console {
class RenderedArt;
struct ConsoleKey;
}

namespace mp::editor {

// What a picture is made from. The organ file keeps it beside the picture.
struct Art {
  static constexpr int kWood = 0x4a2c1c;  // the ring when no colour is said: dark turned wood
  std::string style;          // one of Library::styles()
  int width = 0, height = 0;  // of the thing itself; its picture may go beyond
  std::optional<int> colour;  // 0xRRGGBB, of its ring or its tint
  std::optional<std::string> text;  // in place of the name of what it works
  std::string name;           // of what it works

  static std::optional<Art> of(const std::map<std::string, std::string>& keys);
  std::map<std::string, std::string> keys() const;
};

class Library {
public:
  enum class For { Switch, Control, Plain };
  struct Style {
    std::string id;
    juce::String name;
    For what = For::Switch;
    int width = 72, height = 72;  // when nothing says another size
    bool coloured = false;        // it takes a colour
    bool lettered = false;        // the name of what it works is on it
    bool sized = true;            // made for its size; wood is laid out again and again instead
  };
  // Those for one kind of thing, or all.
  static std::vector<Style> styles();
  static std::vector<Style> styles(For what);
  static const Style* style(const std::string& id);

  Library();
  ~Library();
  // The picture as a section of the organ file; its files are not there yet.
  OrganEdits::Image image(const Art& art);
  // Of the whole picture, what the thing is.
  static juce::Rectangle<int> touchOf(const OrganEdits::Image& image) {
    return {image.touch.x.value_or(0), image.touch.y.value_or(0), image.touch.width.value_or(0), image.touch.height.value_or(0)};
  }
  // How large the picture of `art` is, all of it.
  static juce::Point<int> sizeOf(const Art& art);
  // One for a picture of this size, all of it.
  static Art sizedTo(Art art, int width, int height);
  // The files of these pictures, but for those already in the folder.
  juce::Result write(const std::vector<Art>& all, const juce::File& folder);
  // The same for the keys of keyboards: the pictures of each, up and down.
  juce::Result write(const std::vector<console::ConsoleKey>& keys, const juce::File& folder, std::vector<std::vector<std::string>>& files);
  // A picture to choose from.
  juce::Image preview(const Art& art, bool on);

private:
  std::unique_ptr<console::RenderedArt> art_;
};

}  // namespace mp::editor
