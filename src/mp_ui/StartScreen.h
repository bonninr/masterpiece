// What the console area says when an organ was asked for and is not there to
// play (#1844): its load was cancelled, or its samples did not fit in memory.
// The console alone looks ready and gives no sound.
#pragma once

#include "../mp_audio/MasterpieceProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <vector>

namespace mp::ui {

class StartScreen : public juce::Component {
public:
  enum class Reason { Cancelled, Memory };

  explicit StartScreen(MasterpieceProcessor& p);
  ~StartScreen() override;

  // `organ` is what "Load again" and "Settings" are about.
  void show(const juce::File& organ, Reason reason);
  void hide() { setVisible(false); }
  const juce::File& organ() const { return organ_; }
  // The organs offered below the buttons, the last played first.
  std::vector<juce::File> recentOrgans() const;

  std::function<void(const juce::File&)> onLoad;
  std::function<void(const juce::File&)> onSettings;
  std::function<void()> onOpen;

  void paint(juce::Graphics& g) override;
  void resized() override;

private:
  class Recent;
  juce::Rectangle<int> card() const;
  int rowsThatFit() const;

  MasterpieceProcessor& proc_;
  juce::File organ_;
  Reason reason_ = Reason::Cancelled;
  juce::String name_;
  juce::TextButton again_, settings_, open_, console_;
  std::vector<std::unique_ptr<Recent>> recent_;
  int recentTop_ = 0;
};

}  // namespace mp::ui
