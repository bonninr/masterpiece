#pragma once
// A list's callout the player can make bigger (#1441): a grip in its corner,
// and scroll bars wide enough to take with the pointer. The size the panel's
// content asks for is the least it takes; what the player adds is kept when
// the content changes and asks again.
#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>

namespace mp::ui {

class CalloutGrip {
public:
  static constexpr int kScrollBar = 16;
  // Set on a panel shown as a page of a window: no grip, the window has its own.
  static constexpr const char* kPage = "mppage";

  explicit CalloutGrip(juce::Component& panel) : panel_(panel), corner_(&panel, &limits_) {
    panel.addAndMakeVisible(corner_);
    corner_.setAlwaysOnTop(true);
  }

  // The size the content asks for; the player's extra stays on top of it.
  void setNaturalSize(int w, int h) {
    natural_ = {w, h};
    limits_.setMinimumSize(w, h);
    auto area = juce::Rectangle<int>(0, 0, 1920, 1080);
    if (const auto* d = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()) area = d->userArea;
    limits_.setMaximumSize(std::max(w, area.getWidth() - 40), std::max(h, area.getHeight() - 40));
    panel_.setSize(std::min(w + extra_.x, limits_.getMaximumWidth()),
                   std::min(h + extra_.y, limits_.getMaximumHeight()));
  }

  // From the panel's resized(): the grip goes in its corner, and how much the
  // player added is remembered.
  void placed() {
    const bool page = panel_.getProperties().contains(kPage);
    corner_.setVisible(!page);
    if (page) return;
    if (natural_.x > 0)
      extra_ = {std::max(0, panel_.getWidth() - natural_.x), std::max(0, panel_.getHeight() - natural_.y)};
    corner_.setBounds(panel_.getLocalBounds().removeFromBottom(16).removeFromRight(16));
  }

  juce::Point<int> extra() const { return extra_; }
  // The extra a player gave it before, set ahead of setNaturalSize.
  void setExtra(juce::Point<int> extra) { extra_ = {std::max(0, extra.x), std::max(0, extra.y)}; }

private:
  juce::Component& panel_;
  juce::ComponentBoundsConstrainer limits_;
  juce::ResizableCornerComponent corner_;
  juce::Point<int> natural_;
  juce::Point<int> extra_;
};

}  // namespace mp::ui
