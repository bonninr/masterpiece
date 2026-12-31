// The window of the part of the program that adds stops of its own
// (OrganExtension), in a build that has one.
#pragma once

#include "../mp_audio/MasterpieceProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace mp::ui {

class ExtensionWindow : public juce::DocumentWindow {
public:
  // `reopen` opens the organ again. Only with p.extension() there.
  ExtensionWindow(MasterpieceProcessor& p, std::function<void()> reopen);
  void closeButtonPressed() override;
};

}  // namespace mp::ui
