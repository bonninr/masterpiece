// The harmonics of one pipe, the loudest at the top.
#pragma once

#include "../mp_audio/OrganExtension.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <utility>

namespace mp::editor {

class Harmonics final : public juce::Component {
public:
  void show(PipeTone tone, const juce::String& title) {
    tone_ = std::move(tone);
    title_ = title;
    repaint();
  }
  const PipeTone& tone() const { return tone_; }

  void paint(juce::Graphics& g) override {
    const auto ink = findColour(juce::Label::textColourId);
    auto r = getLocalBounds().toFloat();
    g.setColour(findColour(juce::ListBox::backgroundColourId));
    g.fillRoundedRectangle(r, 4.0f);
    r = r.reduced(10.0f, 8.0f);
    g.setFont(juce::FontOptions(13.0f));
    g.setColour(ink.withMultipliedAlpha(0.75f));
    g.drawText(title_, r.removeFromTop(18.0f), juce::Justification::centredLeft);
    r.removeFromTop(8.0f);
    auto axis = r.removeFromLeft(46.0f);
    const auto plot = r.withTrimmedBottom(16.0f);
    g.setFont(juce::FontOptions(11.0f));
    for (int d = 0; d >= -60; d -= 20) {
      const float y = plot.getY() + plot.getHeight() * static_cast<float>(-d) / 60.0f;
      g.setColour(ink.withMultipliedAlpha(0.15f));
      g.fillRect(plot.getX(), y, plot.getWidth(), 1.0f);
      g.setColour(ink.withMultipliedAlpha(0.6f));
      g.drawText(juce::String(d) + " dB", axis.withY(y - 7.0f).withHeight(14.0f), juce::Justification::centredLeft);
    }
    const float w = plot.getWidth() / static_cast<float>(kShown);
    for (const int k : {1, 2, 4, 8, 16, 32})
      g.drawText(juce::String(k), juce::Rectangle<float>(plot.getX() + w * static_cast<float>(k - 1) - 6.0f, plot.getBottom() + 2.0f, w + 12.0f, 14.0f),
                 juce::Justification::centred);
    const auto& db = tone_.harmonicsDb;
    if (db.empty()) return;
    const float top = *std::max_element(db.begin(), db.end());
    g.setColour(findColour(juce::Slider::thumbColourId));
    for (size_t i = 0; i < std::min(db.size(), static_cast<size_t>(kShown)); ++i) {
      const float h = plot.getHeight() * (60.0f + std::clamp(db[i] - top, -60.0f, 0.0f)) / 60.0f;
      g.fillRect(plot.getX() + w * static_cast<float>(i) + 1.5f, plot.getBottom() - h, std::max(1.0f, w - 3.0f), h);
    }
  }

private:
  static constexpr int kShown = 32;
  PipeTone tone_;
  juce::String title_;
};

}  // namespace mp::editor
