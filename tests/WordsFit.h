// Finds the names, buttons and lists of a window whose words JUCE would cut.
#pragma once

#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include <juce_gui_basics/juce_gui_basics.h>

#include <string>

namespace mp::test {

// Adds a line to `cut` for each one-line text in `c` with too little room.
// JUCE draws a text narrower where its place is short, down to letters of 0.7
// of their width, and then cuts its end.
inline void findCutWords(juce::Component& c, juce::StringArray& cut) {
  const auto look = [&cut](const juce::Font& font, const juce::String& text, int height, int room) {
    if (static_cast<float>(height) >= 2.0f * font.getHeight()) return;  // two lines
    const float whole = juce::GlyphArrangement::getStringWidth(font, text);
    const auto narrow = font.withHorizontalScale(font.getHorizontalScale() * 0.7f);
    if (juce::GlyphArrangement::getStringWidth(narrow, text) > static_cast<float>(room))
      cut.add("\"" + text + "\" is " + juce::String(juce::roundToInt(whole)) + " px wide in " + juce::String(room));
  };
  for (auto* child : c.getChildren()) {
    if (!child->isVisible() || child->getBounds().isEmpty()) continue;
    if (auto* name = dynamic_cast<juce::Label*>(child)) {
      const auto area = name->getBorderSize().subtractedFrom(name->getLocalBounds());
      look(name->getFont(), name->getText(), area.getHeight(), area.getWidth());
    } else if (auto* tick = dynamic_cast<juce::ToggleButton*>(child)) {
      const float letters = juce::jmin(15.0f, static_cast<float>(tick->getHeight()) * 0.75f);
      look(juce::Font(juce::FontOptions(letters)), tick->getButtonText(), tick->getHeight(),
           tick->getWidth() - juce::roundToInt(letters * 1.1f) - 12);
    } else if (auto* button = dynamic_cast<juce::TextButton*>(child)) {
      const auto font = button->getLookAndFeel().getTextButtonFont(*button, button->getHeight());
      const int side = juce::jmin(juce::roundToInt(font.getHeight() * 0.6f),
                                  2 + juce::jmin(button->getWidth(), button->getHeight()) / 4);
      look(font, button->getButtonText(), button->getHeight() - 8, button->getWidth() - 2 * side);
    }
    findCutWords(*child, cut);
  }
}

}  // namespace mp::test

#endif  // MP_TEST_HAS_AUDIO
