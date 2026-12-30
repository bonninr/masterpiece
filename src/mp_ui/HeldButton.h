// A button that acts only when it is held (#1746): Quit and Power off on the
// top bar, where a finger can brush them while playing. Held for the time the
// MIDI buttons for the same ask, it fills from left to right and then acts.
#pragma once

#include "Styles.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace mp::ui {

class HeldButton : public juce::TextButton, private juce::Timer {
public:
  HeldButton(const juce::String& name, double seconds) : juce::TextButton(name), ms_(seconds * 1000.0) {}
  std::function<void()> onHeld;
  std::function<void()> onTooShort;

  void mouseDown(const juce::MouseEvent& e) override {
    juce::TextButton::mouseDown(e);
    if (e.mods.isLeftButtonDown()) begin();
  }
  void mouseUp(const juce::MouseEvent& e) override {
    juce::TextButton::mouseUp(e);
    letGo();
  }
  void mouseDrag(const juce::MouseEvent& e) override {
    juce::TextButton::mouseDrag(e);
    if (isTimerRunning() && !getLocalBounds().contains(e.getPosition())) letGo();
  }
  void visibilityChanged() override {
    if (!isVisible()) stop();
  }
  // What the clock and the finger do, for a test.
  void begin() {
    since_ = juce::Time::getMillisecondCounterHiRes();
    startTimerHz(30);
  }
  void letGo() {
    if (!isTimerRunning()) return;
    stop();
    if (onTooShort) onTooShort();
  }
  void heldFor(double ms) {
    held_ = ms;
    repaint();
    if (ms < ms_) return;
    stop();
    if (onHeld) onHeld();
  }

  void paintButton(juce::Graphics& g, bool over, bool down) override {
    juce::TextButton::paintButton(g, over, down);
    if (held_ <= 0.0) return;
    auto r = getLocalBounds().toFloat().reduced(1.0f);
    g.setColour(juce::Colour(0xffd05a4a).withAlpha(0.55f));
    g.fillRoundedRectangle(r.removeFromLeft(r.getWidth() * static_cast<float>(juce::jmin(1.0, held_ / ms_))), 4.0f);
  }

private:
  void timerCallback() override { heldFor(juce::Time::getMillisecondCounterHiRes() - since_); }
  void stop() {
    stopTimer();
    held_ = 0.0;
    repaint();
  }
  double ms_, since_ = 0.0, held_ = 0.0;
};

}  // namespace mp::ui
