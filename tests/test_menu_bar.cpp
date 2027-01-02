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

// A View menu with many pages opened over the menu bar, and the release of
// the same click closed it (#1840): it splits into columns that fit below.
class TallMenuTest final : public mp::test::Test {
public:
  TallMenuTest() : Test("functional.ui.tall-menu", mp::test::Category::Functional) {}

  void run() override {
    juce::LookAndFeel_V4 look;
    const juce::PopupMenu::Options options;
    const int frame = 2 * look.getPopupMenuBorderSizeWithOptions(options);
    for (const int items : {3, 20, 45, 120})
      for (const int room : {300, 500, 760, 1000}) {
        juce::PopupMenu menu;
        for (int i = 0; i < items; ++i) {
          if (i % 9 == 8) menu.addSeparator();
          menu.addItem(i + 1, "Page " + juce::String(i));
        }
        const int columns = mp::ui::MasterpieceEditor::fitMenu(menu, room, look);
        int column = 0, tallest = 0, total = 0, breaks = 0, ids = 0;
        for (juce::PopupMenu::MenuItemIterator it(menu); it.next();) {
          const auto& item = it.getItem();
          int w = 0, h = 0;
          look.getIdealPopupMenuItemSizeWithOptions(item.text, item.isSeparator, 0, w, h, options);
          column += h;
          total += h;
          ids += item.itemID > 0 ? 1 : 0;
          tallest = std::max(tallest, column);
          if (item.shouldBreakAfter) {
            ++breaks;
            column = 0;
          }
        }
        const auto what = std::to_string(items) + " items in " + std::to_string(room);
        MP_CHECK(tallest + frame < room, what + ": the tallest column takes " + std::to_string(tallest + frame));
        MP_CHECK(columns == breaks + 1, what + ": as many columns as told");
        MP_CHECK(ids == items, what + ": every item is there");
        if (total + frame + 8 <= room) MP_CHECK(columns == 1, what + ": a menu that fits stays in one column");
      }
  }
};
static TallMenuTest g_tallMenu;

// The live line took the update check's answer away within a quarter of a
// second, and full screen had no place for a newer version (D#1841).
class UpdateAnswerTest final : public mp::test::Test {
public:
  UpdateAnswerTest() : Test("functional.ui.update-answer", mp::test::Category::Functional) {}

  void run() override {
    mp::MasterpieceProcessor proc;
    mp::ui::MasterpieceEditor editor(proc);
    editor.setSize(1200, 700);
    editor.refreshForTest();
    const auto live = editor.statusForTest();
    editor.showAnswerForTest("The answer");
    for (int i = 0; i < 4; ++i) editor.refreshForTest();
    MP_CHECK(editor.statusForTest() == "The answer", "the answer stays: " + editor.statusForTest().toStdString());
    editor.showAnswerForTest({});
    editor.refreshForTest();
    MP_CHECK(editor.statusForTest() == live, "without one the live line is back: " + editor.statusForTest().toStdString());

    using Editor = mp::ui::MasterpieceEditor;
    MP_CHECK(Editor::updateAnswer("999.0") == "Masterpiece 999.0 is out", "a newer version: its number");
    MP_CHECK(Editor::updateAnswer("0.0.1").endsWith("is the latest version."), "an older one: this is the latest");
    MP_CHECK(Editor::updateAnswer({}).startsWith("No answer"), "nothing: no answer");

    const auto shown = [&](const char* where) {
      const auto box = editor.updateNoticeBoundsForTest();
      MP_CHECK(box.getWidth() > 300 && box.getHeight() >= 18 && editor.getLocalBounds().contains(box),
               std::string(where) + ": a newer version shows at " + box.toString().toStdString());
    };
    editor.showUpdateNotice("999.0");
    shown("in a window");
    editor.setFullScreen(true);
    shown("full screen");
    editor.showFullScreenBandForTest(true);
    shown("full screen with the band");
    editor.setFullScreen(false);
    shown("in a window again");
  }
};
static UpdateAnswerTest g_updateAnswer;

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
