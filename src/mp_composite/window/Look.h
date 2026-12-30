// The program's colours and small parts, in the player's dark manner.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace composite::look {

inline const juce::Colour kBack{0xff15171c}, kPane{0xff1b1e25}, kRow{0xff232730}, kLine{0xff343945}, kText{0xffe4e6eb}, kDim{0xff9aa0ac},
    kAccent{0xfff2c94c}, kChosen{0xff34506e}, kBad{0xffe26d5c};

inline juce::Font font(float height, bool bold = false) {
  auto o = juce::FontOptions(height);
  return juce::Font(bold ? o.withStyle("Bold") : o);
}

inline juce::Colour colourOf(const std::string& hex) {
  return hex.size() == 7 ? juce::Colour(0xff000000u | static_cast<juce::uint32>(juce::String(hex.substr(1)).getHexValue32())) : kDim;
}

inline void title(juce::Graphics& g, juce::Rectangle<int> r, const juce::String& text) {
  g.setColour(kPane.brighter(0.06f));
  g.fillRect(r);
  g.setColour(kText);
  g.setFont(font(15.0f, true));
  g.drawText(text, r.reduced(8, 0), juce::Justification::centredLeft, true);
}

// A tick with its text, wired in one line.
inline std::unique_ptr<juce::ToggleButton> tick(const juce::String& text, bool on, std::function<void(bool)> changed, const juce::String& tip = {}) {
  auto b = std::make_unique<juce::ToggleButton>(text);
  b->setToggleState(on, juce::dontSendNotification);
  b->setTooltip(tip);
  b->onClick = [p = b.get(), changed = std::move(changed)] { changed(p->getToggleState()); };
  return b;
}

}  // namespace composite::look
