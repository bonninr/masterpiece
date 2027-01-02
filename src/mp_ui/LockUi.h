// The settings lock on the screen (#1843): the padlock of the top bar, the
// question for the code, and its rows in Settings, General.
#pragma once

#include "../mp_audio/MasterpieceProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace mp::ui {

// True while the lock is closed: it asks for the code, and `then` runs once
// the right one is given. False with nothing asked when the way is free.
//   if (settingsHeld(proc, [=] { showSettings(); })) return;
bool settingsHeld(MasterpieceProcessor& proc, std::function<void()> then = {});
// The same for what stores into a combination or empties one.
bool combinationsHeld(MasterpieceProcessor& proc, std::function<void()> then = {});

class PadlockButton : public juce::Button {
public:
  explicit PadlockButton(MasterpieceProcessor& p);
  std::function<void()> onClosed;  // the lock was just closed here
  void look();                     // called a few times a second
  void paintButton(juce::Graphics& g, bool over, bool down) override;

private:
  MasterpieceProcessor& proc_;
  int seen_ = -1;
};

class LockPanel : public juce::Component {
public:
  explicit LockPanel(MasterpieceProcessor& p);
  static int contentHeight();
  void resized() override;
  juce::ToggleButton& lockToggle() { return lock_; }
  juce::ToggleButton& combinationsToggle() { return combinations_; }
  void refresh();

private:
  void askNewCode();
  MasterpieceProcessor& proc_;
  juce::Label heading_, note_;
  juce::ToggleButton lock_, combinations_;
  juce::TextButton change_;
};

}  // namespace mp::ui
