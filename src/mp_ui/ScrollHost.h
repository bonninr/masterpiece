// A page that scrolls where its window is too small for it.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

namespace mp::ui {

// A tab that scrolls when the window is too short for its contents. The
// Engine tab has more in it than fits a small window -- reported on macOS,
// where the default window left the last rows off the bottom with no way to
// reach them but resizing.
class ScrollHost : public juce::Viewport {
public:
  // contentHeight, when given, is the height the contents need, for a tab
  // whose height changes with the organ (the MIDI tab has a row per keyboard).
  explicit ScrollHost(juce::Component& c, int minHeight, std::function<int()> contentHeight = {})
      : minHeight_(minHeight), contentHeight_(std::move(contentHeight)) {
    setViewedComponent(&c, false);
    setScrollBarsShown(true, false);
  }
  // Keeps the contents, never smaller than this: a smaller window scrolls
  // both ways.
  ScrollHost(std::unique_ptr<juce::Component> c, int minWidth, int minHeight)
      : minWidth_(minWidth), minHeight_(minHeight) {
    setViewedComponent(c.release(), true);
    setScrollBarsShown(true, true);
  }
  void resized() override {
    juce::Viewport::resized();
    fit();
  }
  // Sizes the contents to the window, or taller where they need it, leaving
  // room for the scroll bar when there is one.
  void fit() {
    auto* c = getViewedComponent();
    if (c == nullptr) return;
    // Twice: the contents lay their rows out when they are sized, and only
    // then is the height they need known.
    for (int pass = 0; pass < 2; ++pass) {
      const int needed = juce::jmax(minHeight_, contentHeight_ ? contentHeight_() : 0);
      const int room = getHeight() - (minWidth_ > getWidth() ? getScrollBarThickness() : 0);
      const bool scrolls = needed > room;
      c->setSize(juce::jmax(minWidth_, getWidth() - (scrolls ? getScrollBarThickness() : 0)), juce::jmax(needed, room));
    }
  }

private:
  int minWidth_ = 0;
  int minHeight_;
  std::function<int()> contentHeight_;
};

// A panel for a place of this size: as it is where it fits, else in a view of
// that size that scrolls to the rest of it.
inline std::unique_ptr<juce::Component> fitted(std::unique_ptr<juce::Component> panel, juce::Rectangle<int> place) {
  const int w = panel->getWidth(), h = panel->getHeight();
  const bool wide = w > place.getWidth(), high = h > place.getHeight();
  if (!wide && !high) return panel;
  auto view = std::make_unique<ScrollHost>(std::move(panel), w, h);
  const int bar = view->getScrollBarThickness();
  view->setSize(juce::jmin(place.getWidth(), w + (high ? bar : 0)), juce::jmin(place.getHeight(), h + (wide ? bar : 0)));
  return view;
}

}  // namespace mp::ui
