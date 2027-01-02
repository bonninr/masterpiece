// A style in parts (#1751): the window colours, the drawing of lists, boxes
// and sliders, the buttons' shape and colours, and round pistons. The
// settings file keeps it as one line of keys, "midnight modern lit ivory 1";
// the looks read unknown keys as the standard part.
#pragma once
#include <juce_core/juce_core.h>

namespace mp::ui {

struct StyleParts {
  juce::String colours{"standard"};        // the windows' colours
  juce::String controls{"modern"};         // lists, boxes, sliders and scroll bars
  juce::String buttons{"standard"};        // the buttons' shape
  juce::String buttonColours{"standard"};  // the buttons' colours
  bool roundPistons = false;               // generals and divisionals round

  bool operator==(const StyleParts& o) const {
    return colours == o.colours && controls == o.controls && buttons == o.buttons &&
           buttonColours == o.buttonColours && roundPistons == o.roundPistons;
  }
  bool operator!=(const StyleParts& o) const { return !(*this == o); }
  bool isStandard() const { return *this == StyleParts{}; }

  // The line for the settings file; empty for the standard style.
  juce::String toString() const { return isStandard() ? juce::String() : fullString(); }
  // Its five words always, for a line that goes on after them.
  juce::String fullString() const {
    return colours + " " + controls + " " + buttons + " " + buttonColours + (roundPistons ? " 1" : " 0");
  }
  static StyleParts fromString(const juce::String& line) {
    StyleParts p;
    auto words = juce::StringArray::fromTokens(line.trim(), " ", "");
    words.removeEmptyStrings();
    if (words.size() > 0) p.colours = words[0];
    if (words.size() > 1) p.controls = words[1];
    if (words.size() > 2) p.buttons = words[2];
    if (words.size() > 3) p.buttonColours = words[3];
    p.roundPistons = words.size() > 4 && words[4] == "1";
    return p;
  }

  // The parts of a window style and a button style, as the first 0.12 dev
  // builds kept them.
  static StyleParts fromStyles(const juce::String& window, const juce::String& buttons) {
    StyleParts p;
    if (window == "v3" || window == "v2" || window == "v1") {
      p.colours = "classic";
      p.controls = window;
    } else if (window.isNotEmpty()) {
      p.colours = window;
    }
    if (buttons == "round") {
      p.buttons = "lit";
      p.roundPistons = true;
    } else if (buttons == "ivory" || buttons == "ebony" || buttons == "brass") {
      p.buttons = "soft";
      p.buttonColours = buttons;
      p.roundPistons = true;
    } else if (buttons == "amber" || buttons == "contrast") {
      p.buttons = "flat";
      p.buttonColours = buttons;
    } else if (buttons.isNotEmpty()) {
      p.buttons = buttons;
    }
    return p;
  }
};

}  // namespace mp::ui
