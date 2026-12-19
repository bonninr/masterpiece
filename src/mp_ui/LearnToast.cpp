#include "LearnToast.h"

#include "Styles.h"

#include <algorithm>
#include <cmath>

namespace mp::ui {

LearnToast::LearnToast() {
  setInterceptsMouseClicks(false, false);
  setVisible(false);
}

float LearnToast::scaleAt(double ms) {
  if (ms < 0.0) return 0.9f;
  if (ms >= kGrowMs) return 1.0f;
  // 0.9 to 1.06 in the first two thirds, back to 1 in the last third.
  const double t = ms / kGrowMs;
  if (t < 2.0 / 3.0) return static_cast<float>(0.9 + 0.16 * std::sin(t * 1.5 * juce::MathConstants<double>::halfPi));
  return static_cast<float>(1.06 - 0.06 * (t - 2.0 / 3.0) * 3.0);
}

float LearnToast::alphaAt(double ms) {
  if (ms < 0.0) return 0.0f;
  if (ms < kGrowMs) return static_cast<float>(ms / kGrowMs);
  const double fade = ms - kGrowMs - kHoldMs;
  if (fade <= 0.0) return 1.0f;
  return static_cast<float>(std::max(0.0, 1.0 - fade / kFadeMs));
}

void LearnToast::show(const juce::String& text, juce::Rectangle<int> area) {
  text_ = text;
  const juce::Font font(juce::FontOptions(16.0f, juce::Font::bold));
  const int w = std::min(area.getWidth() - 20,
                         juce::GlyphArrangement::getStringWidthInt(font, text_) + 40);
  const int h = 36;
  setBounds(area.getCentreX() - w / 2, area.getY() + 24, w, h);
  shownAt_ = juce::Time::getMillisecondCounterHiRes();
  setVisible(true);
  toFront(false);
  apply();
  startTimerHz(60);
}

void LearnToast::apply() {
  const double ms = juce::Time::getMillisecondCounterHiRes() - shownAt_;
  const float a = alphaAt(ms);
  if (a <= 0.0f) {
    stopTimer();
    setVisible(false);
    return;
  }
  setAlpha(a);
  const float s = scaleAt(ms);
  setTransform(juce::AffineTransform::scale(s, s, getBounds().toFloat().getCentreX(),
                                            getBounds().toFloat().getCentreY()));
}

void LearnToast::timerCallback() { apply(); }

void LearnToast::paint(juce::Graphics& g) {
  const auto r = getLocalBounds().toFloat().reduced(1.0f);
  g.setColour(tone(juce::Colour(0xe0202830)));
  g.fillRoundedRectangle(r, 8.0f);
  g.setColour(tone(juce::Colour(0xff6fcf8f)));
  g.drawRoundedRectangle(r, 8.0f, 1.5f);
  g.setColour(tone(juce::Colours::white));
  g.setFont(juce::FontOptions(16.0f, juce::Font::bold));
  g.drawFittedText(text_, getLocalBounds().reduced(14, 0), juce::Justification::centred, 1);
}

}  // namespace mp::ui
