// The Composite window: sources at the left, the composite in the middle,
// what is selected at the right.
#pragma once

#include "Player.h"

namespace composite {

class CompositeWindow : public juce::DocumentWindow {
 public:
  CompositeWindow(juce::File folder, Player& player);
  ~CompositeWindow() override;
  void closeButtonPressed() override;
  std::function<void()> onClose;
  void openComposite(const juce::File& f);
  // Writes the window as a picture once its page is drawn, for the manual.
  void picture(const juce::File& to, int tab, int stop = 0);

 private:
  class Body;
  juce::File folder_;
  Workshop shop_;
  Body* body_ = nullptr;
};

}  // namespace composite
