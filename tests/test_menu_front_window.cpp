// The View menu acts on the window in front (#1431): a detached page or
// panel window when it is the active one, else the main window.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_ui/Ui.h"

using mp::test::Category;

class MenuFrontWindowTest final : public mp::test::Test {
public:
  MenuFrontWindowTest() : Test("functional.ui.menu-front-window", Category::Functional) {}

  void run() override {
    using mp::ui::MasterpieceEditor;
    juce::DocumentWindow page("Page", juce::Colours::black, 0), panel("Panel", juce::Colours::black, 0),
        main("Main", juce::Colours::black, 0);
    const std::vector<juce::ResizableWindow*> detached{&page, &panel};
    MP_CHECK(MasterpieceEditor::menuTarget(detached, &page) == &page, "the page window in front");
    MP_CHECK(MasterpieceEditor::menuTarget(detached, &panel) == &panel, "the panel window in front");
    MP_CHECK(MasterpieceEditor::menuTarget(detached, &main) == nullptr, "the main window in front: the main window");
    MP_CHECK(MasterpieceEditor::menuTarget(detached, nullptr) == nullptr, "no window active: the main window");
  }
};
static MenuFrontWindowTest g_menuFrontWindow;

#endif
