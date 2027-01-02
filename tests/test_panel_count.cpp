// An organ has up to ten panels (#637, item 34): View > New panel makes them
// one after another, each is saved, and all ten come back with the organ.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/Panels.h"
#include "../src/mp_ui/Ui.h"

using mp::test::Category;

class PanelCountTest final : public mp::test::Test {
public:
  PanelCountTest() : Test("functional.ui.panel-count", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    const auto data = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-panel-count");
    data.deleteRecursively();
    data.createDirectory();
    // The player's own panels are not this test's to change.
    const auto previous = mp::dataFolder();
    mp::setDataFolder(data);
    {
      const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      {
        mp::ui::MasterpieceEditor editor(proc);
        for (int i = 0; i < 12; ++i) editor.addPanelForTest();
        MP_CHECK(editor.panelCountForTest() == 10,
                 "New panel makes ten, got " + std::to_string(editor.panelCountForTest()));
      }
      MP_CHECK(mp::ui::loadPanelLayouts(proc).size() == 10, "all ten are saved");
      {
        mp::ui::MasterpieceEditor editor(proc);
        editor.loadPanelsForTest();
        MP_CHECK(editor.panelCountForTest() == 10,
                 "and come back with the organ, got " + std::to_string(editor.panelCountForTest()));
      }
      // A panel's tab hidden: the panel stays, hidden after a restart too, and
      // the View menu brings the tab back (#1857).
      {
        mp::ui::MasterpieceEditor editor(proc);
        editor.organLoadedForTest();
        const int tabs = editor.tabCountForTest();
        editor.chooseViewItemForTest(1302);
        MP_CHECK(editor.drawnForTest() == "panel 2", "the third panel shows");
        editor.hidePanelTabForTest(2);
        MP_CHECK(editor.tabCountForTest() == tabs - 1 && editor.panelCountForTest() == 10, "its tab goes, the panel stays");
        MP_CHECK(editor.drawnForTest() != "panel 2" && editor.drawnForTest() != "nothing", "the window shows something else");
      }
      {
        mp::ui::MasterpieceEditor editor(proc);
        editor.organLoadedForTest();
        const int tabs = editor.tabCountForTest();
        MP_CHECK(mp::ui::loadPanelLayouts(proc)[2].tabHidden, "hidden is saved");
        editor.chooseViewItemForTest(1302);
        MP_CHECK(editor.tabCountForTest() == tabs + 1 && editor.drawnForTest() == "panel 2", "the View menu brings it back");
        MP_CHECK(!mp::ui::loadPanelLayouts(proc)[2].tabHidden, "and that is saved too");
      }
    }
    mp::setDataFolder(previous);
    data.deleteRecursively();
  }
};
static PanelCountTest g_panelCount;

#endif  // MP_TEST_HAS_AUDIO
