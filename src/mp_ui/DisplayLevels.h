// SPDX-License-Identifier: GPL-3.0-only
// What a page of the settings shows in each display mode, and the button at
// its foot that shows the next one's settings on this page alone.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

#include "../mp_audio/MasterpieceProcessor.h"
#include "TextRoom.h"

#include <algorithm>
#include <array>
#include <functional>
#include <vector>

namespace mp::ui {

// A page's controls by the display mode that first shows them: Simple,
// Standard, Advanced.
using DisplayLevels = std::array<std::vector<juce::Component*>, 3>;

// More at the foot of a page, for a setting looked for once: the page goes a
// display mode up for as long as its window is open, and the mode itself
// stays as it is. At the last one it reads Less and goes back.
class MoreButton final : public juce::TextButton {
public:
  explicit MoreButton(const MasterpieceProcessor& p) : proc_(p) {
    onClick = [this] {
      raised_ = next_ > shown() ? next_ : DisplayMode::Simple;
      if (onShow) onShow();
    };
  }
  // The page applies its levels again and lays itself out.
  std::function<void()> onShow;
  // The mode this page stands in.
  DisplayMode shown() const { return std::max(raised_, proc_.displayMode()); }

  // Shows what belongs to that mode and hides the rest. `offered` leaves out
  // a control this computer or this organ has no use for.
  void apply(const DisplayLevels& levels, const std::function<bool(const juce::Component*)>& offered = {}) {
    next_ = shown();
    for (size_t level = 0; level < levels.size(); ++level) {
      const auto from = static_cast<DisplayMode>(level);
      for (auto* c : levels[level]) {
        const bool has = !offered || offered(c);
        c->setVisible(has && from <= shown());
        if (has && from > shown() && next_ == shown()) next_ = from;
      }
    }
    const bool further = next_ > shown();
    setVisible(further || shown() > proc_.displayMode());
    setButtonText(further ? TRANS("More") : TRANS("Less"));
    setTooltip(further ? TRANS("Shows more settings on this page until the window closes")
                       : TRANS("Shows the settings of the display mode again"));
  }
  // Under the page's last row.
  void place(juce::Rectangle<int>& rows, int height) {
    if (!isVisible()) return;
    rows.removeFromTop(8);
    setBounds(rows.removeFromTop(height).removeFromLeft(roomFor(*this, 120, height)));
  }

private:
  const MasterpieceProcessor& proc_;
  DisplayMode raised_ = DisplayMode::Simple, next_ = DisplayMode::Simple;
};

}  // namespace mp::ui
