// Window and button styles (#1751): the look every window draws with,
// chosen in Settings > General and in the first-start setup.
//
// A window style is one of JUCE's own looks or colour schemes, or the high
// contrast scheme. A button style draws the buttons on top of it. Both come
// with the finger's sizes on a phone or a tablet, and with the list that a
// click outside closes without doing anything else (#1247).
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

#include <vector>

namespace mp::ui {

struct StyleName {
  const char* key;  // in the settings file
  juce::String name;
};

// The choices, the current look first.
std::vector<StyleName> windowStyles();
std::vector<StyleName> buttonStyles();

// Makes the style the look of every window, with `font` as the text font
// (empty for the default), and redraws every open window. Unknown keys mean
// the standard style.
void applyStyle(const juce::String& window, const juce::String& buttons, const juce::String& font);
// The background of the program's own panels: the dark one under the
// standard style, the style's window colour under the others.
juce::Colour windowBackground();
// Text on that background: kBright for titles, kSoft for text, kDim for
// notes. White, light grey and grey under the standard style.
enum TextShade { kBright, kSoft, kDim };
juce::Colour windowText(TextShade shade);
// Gives JUCE its own look back; before shutdown.
void releaseStyle();

// For looks of their own that draw buttons, such as the pistons': draws `b`
// in the button style and returns true, or returns false for the standard
// style, which the caller draws itself. `piston` gives the round styles a
// round button.
bool drawStyledButton(juce::Graphics& g, juce::Button& b, const juce::Colour& bg, bool over, bool down,
                      bool piston);
bool drawStyledButtonText(juce::Graphics& g, juce::TextButton& b, bool piston);

}  // namespace mp::ui
