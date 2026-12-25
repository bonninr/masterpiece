// A menu bar on computers (#1397): File, Organ, View, Settings, Window and
// Help along the top of the window, the next menu opening as the mouse moves
// along it; the same menus as the buttons a phone or tablet keeps.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/Translations.h"
#include "../src/mp_ui/Mobile.h"
#include "../src/mp_ui/Ui.h"

#include <string>
#include <vector>

class MenuBarTest final : public mp::test::Test {
public:
  MenuBarTest() : Test("functional.ui.menu-bar", mp::test::Category::Functional) {}

  static bool hasItem(const juce::PopupMenu& menu, const juce::String& text) {
    for (juce::PopupMenu::MenuItemIterator it(menu, true); it.next();)
      if (it.getItem().text == text) return true;
    return false;
  }

  void run() override {
    if (mp::ui::kMobile) return;
    mp::MasterpieceProcessor proc;
    mp::ui::MasterpieceEditor editor(proc);
    editor.setSize(1200, 700);

    auto* bar = editor.menuBarForTest();
    MP_CHECK(bar != nullptr, "a computer has a menu bar");
    if (bar == nullptr) return;
    const juce::StringArray names{"File", "Organ", "View", "Settings", "Window", "Help"};
    MP_CHECK(bar->getMenuBarNames() == names,
             "the bar names the six menus: " + bar->getMenuBarNames().joinIntoString(", ").toStdString());
    const auto area = editor.menuBarBoundsForTest();
    MP_CHECK(!area.isEmpty() && area.getY() < 40, "the bar sits at the top: " + area.toString().toStdString());
    MP_CHECK(!editor.menuButtonsShownForTest(), "and the menu buttons are away");

    MP_CHECK(hasItem(bar->getMenuForIndex(0, "File"), "Open organ..."), "File holds Open organ");
    MP_CHECK(hasItem(bar->getMenuForIndex(5, "Help"), "About Masterpiece"), "Help holds About");

    // A choice in the bar does what the same choice under the button does.
    const auto view = bar->getMenuForIndex(2, "View");
    MP_CHECK(hasItem(view, "Highlight played keys"), "View holds Highlight played keys");
    const bool before = proc.showPlayedKeys();
    bar->menuItemSelected(13, 2);
    MP_CHECK(proc.showPlayedKeys() != before, "choosing it in the bar turns it over");

    editor.setFullScreen(true);
    MP_CHECK(editor.menuBarBoundsForTest().isEmpty(), "full screen, the bar is away");
    editor.showFullScreenBandForTest(true);
    MP_CHECK(!editor.menuBarBoundsForTest().isEmpty(), "and back with the band at the top");
    editor.setFullScreen(false);
  }
};
static MenuBarTest g_menuBar;

// Every menu's name ends inside the bar, in every language the program ships.
// "Einstellungen" pushed the end of "Hilfe" out of it.
class MenuBarNamesTest final : public mp::test::Test {
public:
  MenuBarNamesTest() : Test("functional.ui.menu-bar-names", mp::test::Category::Functional) {}

  void run() override {
    if (mp::ui::kMobile) return;
    std::vector<juce::String> codes{"en"};
    for (const auto& l : mp::availableLanguages()) codes.push_back(l.code);
    for (const auto& code : codes) {
      mp::MasterpieceProcessor proc;
      mp::applyLanguage(code);
      mp::ui::MasterpieceEditor editor(proc);
      auto* bar = editor.menuBarForTest();
      MP_CHECK(bar != nullptr, "a computer has a menu bar");
      if (bar == nullptr) break;
      if (code == "de") MP_CHECK(bar->getMenuBarNames()[3] == "Einstellungen", "the bar is in German");
      for (const int width : {1280, 1024, 700}) {
        editor.setSize(width, 700);
        const int end = editor.menuBarNamesEndForTest(), room = editor.menuBarBoundsForTest().getWidth();
        MP_CHECK(end > 0 && end <= room, code.toStdString() + " at " + std::to_string(width) + ": the last name ends at " +
                                             std::to_string(end) + " of " + std::to_string(room));
      }
    }
    mp::applyLanguage("en");
  }
};
static MenuBarNamesTest g_menuBarNames;

#endif  // MP_TEST_HAS_AUDIO
