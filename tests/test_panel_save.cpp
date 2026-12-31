// A panel's Save button: a change gives it an asterisk, and saving takes the
// asterisk away again (reported on D#565, 2026-10-31: "The * won't go away").
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/Console.h"
#include "../src/mp_ui/Panels.h"

using mp::test::Category;

class PanelSaveTest final : public mp::test::Test {
public:
  PanelSaveTest() : Test("functional.ui.panel-save-asterisk", Category::Functional) {}

  void run() override {
    mp::MasterpieceProcessor proc;
    mp::ui::PanelView panel(proc, 0, mp::ui::PanelLayout{});
    panel.setSize(800, 600);
    MP_CHECK(panel.saveTextForTest() == "Save", "a new panel reads Save");
    panel.setScaleForTest(150);
    MP_CHECK(panel.hasUnsavedChanges() && panel.saveTextForTest() == "Save *",
             "a change gives Save its asterisk");
    panel.markSaved();
    MP_CHECK(!panel.hasUnsavedChanges(), "saved, nothing is left unsaved");
    MP_CHECK(panel.saveTextForTest() == "Save",
             "and the asterisk goes: " + panel.saveTextForTest().toStdString());
  }
};
static PanelSaveTest g_panelSave;

// A panel renamed keeps its name (#1430): the rename saves, as Save does.
class PanelRenameSavesTest final : public mp::test::Test {
public:
  PanelRenameSavesTest() : Test("functional.ui.panel-rename-saves", Category::Functional) {}

  void run() override {
    mp::MasterpieceProcessor proc;
    mp::ui::PanelView panel(proc, 0, mp::ui::PanelLayout{});
    panel.setSize(800, 600);
    int saves = 0, renames = 0;
    panel.onSave = [&] { ++saves; panel.markSaved(); };
    panel.onRenamed = [&] { ++renames; };
    panel.rename("Swell jamb");
    MP_CHECK(panel.title() == "Swell jamb", "the new name: " + panel.title().toStdString());
    MP_CHECK(renames == 1, "the tab and window are told");
    MP_CHECK(saves == 1, "and the panels are saved");
    MP_CHECK(!panel.hasUnsavedChanges(), "nothing left unsaved");
  }
};
static PanelRenameSavesTest g_panelRenameSaves;

// A stop's own name on a panel (D#1890): given from the right-click menu it
// saves at once, given in edit mode it waits for Save, and an empty one gives
// the organ's name back.
class PanelStopNameTest final : public mp::test::Test {
public:
  PanelStopNameTest() : Test("functional.ui.panel-stop-name", Category::Functional) {}

  void run() override {
    mp::MasterpieceProcessor proc;
    mp::ui::PanelView panel(proc, 0, mp::ui::PanelLayout{});
    panel.setSize(800, 600);
    int saves = 0;
    panel.onSave = [&] { ++saves; panel.markSaved(); };
    mp::ui::PanelElement stop;
    stop.kind = mp::ui::PanelElement::Kind::Stop;
    stop.id = 901;
    stop.name = "Prestant";
    const auto named = [&] {
      const auto& names = panel.layout().names;
      const auto it = names.find(stop.key());
      return it == names.end() ? std::string() : it->second;
    };
    panel.nameElement(stop, "Principal 8'", true);
    MP_CHECK(named() == "Principal 8'", "the panel's own name: " + named());
    MP_CHECK(saves == 1 && !panel.hasUnsavedChanges(), "from the menu it saves at once");
    panel.nameElement(stop, "Montre 8'", false);
    MP_CHECK(named() == "Montre 8'" && saves == 1 && panel.hasUnsavedChanges(), "in edit mode it waits for Save");
    panel.nameElement(stop, {}, true);
    MP_CHECK(named().empty() && saves == 2, "an empty name gives the organ's back");

    // Only a panel's menu offers it: the console draws the organ's own names.
    const auto offers = [&](bool renames) {
      const auto menu = mp::ui::switchMidiMenu(proc, 1101, renames);
      for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
        if (it.getItem().text == TRANS("Rename...")) return true;
      return false;
    };
    MP_CHECK(offers(true), "a panel's menu holds Rename...");
    MP_CHECK(!offers(false), "the console's does not");
  }
};
static PanelStopNameTest g_panelStopName;

#endif  // MP_TEST_HAS_AUDIO
