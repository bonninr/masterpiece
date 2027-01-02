// Toolbar icons (#276): a picture and a tooltip where the picture says it
// at a glance -- Panic's warning triangle. The drawings are from Lucide; see
// Icons.cpp for their licence.
#pragma once

#include "Mobile.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

namespace mp::ui {

enum class Icon { Panic, Save };

// The icon in one colour, 24 units square.
std::unique_ptr<juce::Drawable> makeIcon(Icon icon, juce::Colour colour);

// A button that shows an icon. The text it is given stays its name, for the
// tooltip's first word and for a screen reader, but is not drawn.
class IconButton : public juce::TextButton {
public:
  IconButton(Icon icon, const juce::String& name, const juce::String& tooltip,
             juce::Colour colour = juce::Colour(0xffd6dbe4));
  void paintButton(juce::Graphics& g, bool highlighted, bool down) override;

  // A right-click, or a finger held still with the Touch screen setting on,
  // opens the button's menu and does not press it (#1776). Unset, either
  // presses the button, as before.
  std::function<void()> onRightClick;
  void mouseDown(const juce::MouseEvent& e) override;
  void mouseDrag(const juce::MouseEvent& e) override;
  void mouseUp(const juce::MouseEvent& e) override;

private:
  Icon icon_;
  juce::Colour colour_, drawn_;  // the standard colour, and the one drawn
  std::unique_ptr<juce::Drawable> normal_, dimmed_;
  LongPress longPress_;
};

}  // namespace mp::ui
