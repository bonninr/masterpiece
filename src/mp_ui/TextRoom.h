// The width a control needs to show its text whole. A row laid out with these
// fits every language: a longer word takes its room from the rest of the row.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <cmath>
#include <initializer_list>
#include <utility>

namespace mp::ui {

inline int textWidth(const juce::Font& font, const juce::String& text) {
  return static_cast<int>(std::ceil(juce::GlyphArrangement::getStringWidth(font, text)));
}
// Letters drawn a tenth narrower read as well: a control grows past its usual
// width only for a text longer than that.
inline int narrowWidth(const juce::Font& font, const juce::String& text) {
  return static_cast<int>(std::ceil(juce::GlyphArrangement::getStringWidth(font, text) * 0.9f));
}

// Each gives `least`, the control's usual width, or more. The room beside the
// text is the one JUCE leaves there.
inline int roomFor(const juce::Label& l, int least) {
  int w = 0;
  for (const auto& line : juce::StringArray::fromLines(l.getText())) w = juce::jmax(w, narrowWidth(l.getFont(), line));
  return juce::jmax(least, w + l.getBorderSize().getLeftAndRight() + 1);
}
// `height` is the control's own, which its letters follow. `text` is the
// longest the button reads, where that is another than it reads now.
inline int roomFor(const juce::TextButton& b, int least, int height, const juce::String& text) {
  // JUCE asks for a button it could change, and only reads it.
  const auto font = b.getLookAndFeel().getTextButtonFont(const_cast<juce::TextButton&>(b), height);
  const int side = juce::jmin(juce::roundToInt(font.getHeight() * 0.6f), 2 + height / 4);
  return juce::jmax(least, narrowWidth(font, text) + 2 * side + 1);
}
inline int roomFor(const juce::TextButton& b, int least, int height) {
  return roomFor(b, least, height, b.getButtonText());
}
inline int roomFor(const juce::ToggleButton& b, int least, int height) {
  const float letters = juce::jmin(15.0f, static_cast<float>(height) * 0.75f);
  return juce::jmax(least, narrowWidth(juce::Font(juce::FontOptions(letters)), b.getButtonText()) +
                               juce::roundToInt(letters * 1.1f) + 13);
}
// A list, with the longest of its entries in it.
inline int roomFor(const juce::ComboBox& b, int least, int height) {
  const juce::Font font(juce::FontOptions(juce::jmin(16.0f, static_cast<float>(height) * 0.85f)));
  int w = narrowWidth(font, b.getText());
  for (int i = 0; i < b.getNumItems(); ++i) w = juce::jmax(w, narrowWidth(font, b.getItemText(i)));
  return juce::jmax(least, w + 42);
}

// A column of names, as wide as its widest between the two.
inline int columnFor(std::initializer_list<const juce::Label*> names, int least, int most) {
  int w = least;
  for (const auto* l : names) w = juce::jmax(w, roomFor(*l, least));
  return juce::jmin(w, most);
}

// The height a label takes for its text at this width, in letters of full size.
inline int linesHeight(const juce::Label& l, int width) {
  juce::AttributedString text(l.getText());
  text.setFont(l.getFont());
  juce::TextLayout lines;
  lines.createLayout(text, static_cast<float>(width - l.getBorderSize().getLeftAndRight()));
  return static_cast<int>(std::ceil(lines.getHeight())) + 1 + l.getBorderSize().getTopAndBottom();
}

// Lays controls from the left with `gap` between them, each at its width; all
// of them narrower by the same share in a row too short for them.
inline void layAcross(juce::Rectangle<int> row, int gap,
                      std::initializer_list<std::pair<juce::Component*, int>> parts) {
  int wanted = 0;
  for (const auto& p : parts) wanted += p.second;
  const int room = juce::jmax(0, row.getWidth() - gap * (static_cast<int>(parts.size()) - 1));
  const double share = wanted > room ? static_cast<double>(room) / wanted : 1.0;
  for (const auto& p : parts) {
    p.first->setBounds(row.removeFromLeft(static_cast<int>(p.second * share)));
    row.removeFromLeft(gap);
  }
}

}  // namespace mp::ui
