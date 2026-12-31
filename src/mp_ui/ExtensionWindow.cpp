#include "ExtensionWindow.h"

#include "Mobile.h"
#include "Styles.h"

namespace mp::ui {

ExtensionWindow::ExtensionWindow(MasterpieceProcessor& p, std::function<void()> reopen)
    : juce::DocumentWindow(p.extension()->title(), windowBackground(), juce::DocumentWindow::closeButton) {
  setUsingNativeTitleBar(true);
  setResizable(true, false);
  setContentOwned(p.extension()->makeView(p, std::move(reopen)).release(), true);
}

void ExtensionWindow::closeButtonPressed() { showFloating(*this, false, false); }

}  // namespace mp::ui
