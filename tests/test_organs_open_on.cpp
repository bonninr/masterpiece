// Settings > General > Open organs on: every organ on its console, on a panel
// of its stops, or on two, the second in a window on the next screen. An organ
// that has no panel gets one for the occasion, and nothing is written.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/Panels.h"
#include "../src/mp_ui/Ui.h"

#include <set>
#include <string>
#include <vector>

using mp::OrgansOpenOn;
using mp::test::Category;
using Kind = mp::ui::MasterpieceEditor::MainView::Kind;

class OpeningPanelsTest final : public mp::test::Test {
public:
  OpeningPanelsTest() : Test("unit.ui.opening-panels", Category::Functional) {}

  // Columns of so many elements each.
  static std::vector<mp::ui::PanelSection> columns(const std::vector<int>& sizes) {
    std::vector<mp::ui::PanelSection> out;
    for (size_t i = 0; i < sizes.size(); ++i) {
      mp::ui::PanelSection s;
      s.key = "d" + std::to_string(i);
      s.elements.resize(static_cast<size_t>(sizes[i]));
      out.push_back(s);
    }
    return out;
  }

  // The columns of the first panel, and no more than those on the second.
  void expect(const std::vector<int>& sizes, size_t first) {
    const auto sections = columns(sizes);
    std::string name;
    for (const int n : sizes) name += std::to_string(n) + " ";
    const auto one = mp::ui::openingPanels(sections, false);
    MP_CHECK(one.size() == 1 && one[0].sectionsOff.empty() && one[0].fitToWindow && !one[0].detached,
             name + "on one panel, sized to the window");
    const auto two = mp::ui::openingPanels(sections, true);
    if (first == sizes.size()) {
      MP_CHECK(two.size() == 1 && two[0].sectionsOff.empty(), name + "stays whole");
      return;
    }
    MP_CHECK(two.size() == 2 && !two[0].detached && two[1].detached && two[1].fitToWindow,
             name + "in halves, the second in a window");
    for (size_t i = 0; i < sections.size(); ++i)
      MP_CHECK(two[0].sectionsOff.count(sections[i].key) == (i < first ? 0u : 1u) &&
                   two[1].sectionsOff.count(sections[i].key) == (i < first ? 1u : 0u),
               name + "cut after " + std::to_string(first) + ": column " + std::to_string(i));
  }

  void run() override {
    expect({10, 10}, 1);
    expect({12, 11, 9, 10}, 2);
    expect({30, 4, 4, 4}, 1);
    expect({4, 4, 4, 30}, 3);
    expect({8, 20, 20, 8, 3}, 2);
    expect({15}, 1);
    expect({}, 0);
  }
};
static OpeningPanelsTest g_openingPanels;

class OrgansOpenOnTest final : public mp::test::Test {
public:
  OrgansOpenOnTest() : Test("functional.ui.organs-open-on", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    const auto before = mp::dataFolder();
    const auto data = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-organs-open-on");
    data.deleteRecursively();
    data.createDirectory();
    mp::setDataFolder(data);
    {
      const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, /*graphicsOnly=*/true).ok, "the organ loads");
      mp::ui::MasterpieceEditor editor(proc);
      editor.setSize(1200, 700);
      const auto panelFiles = [&data] {
        return data.findChildFiles(juce::File::findFiles, true, "*.mppanels").size();
      };

      editor.organLoadedForTest();
      MP_CHECK(editor.viewForTest().kind == Kind::Console, "an organ opens on its console");
      const int tabs = editor.tabCountForTest();

      proc.setOrgansOpenOn(OrgansOpenOn::Panel);
      editor.organLoadedForTest();
      MP_CHECK(editor.viewForTest().kind == Kind::Panel && editor.viewForTest().panel == 0, "then on its stops");
      MP_CHECK(editor.tabCountForTest() == tabs + 1, "on a tab beside the console's");
      MP_CHECK(panelFiles() == 0, "and nothing is written for it");
      editor.pressTabForTest(0);
      MP_CHECK(editor.viewForTest().kind == Kind::Console, "the console is a tab away");
      editor.organLoadedForTest();
      MP_CHECK(editor.viewForTest().kind == Kind::Panel, "the next load is on the stops again");
      MP_CHECK(editor.tabCountForTest() == tabs + 1, "still on one panel");

      // One screen, or a test without any: the halves would have no window.
      proc.setOrgansOpenOn(OrgansOpenOn::TwoPanels);
      editor.organLoadedForTest();
      MP_CHECK(editor.viewForTest().kind == Kind::Panel && editor.viewForTest().panel == 0, "two panels open here too");

      proc.setOrgansOpenOn(OrgansOpenOn::Console);
      editor.organLoadedForTest();
      MP_CHECK(editor.viewForTest().kind == Kind::Console && editor.tabCountForTest() == tabs,
               "and back: the console, with no panel left");

      // A panel the player made is the one it opens on.
      editor.addPanelForTest();
      MP_CHECK(panelFiles() == 1, "a panel of the player's is written");
      proc.setOrgansOpenOn(OrgansOpenOn::Panel);
      editor.organLoadedForTest();
      MP_CHECK(editor.viewForTest().kind == Kind::Panel && editor.tabCountForTest() == tabs + 1, "and it opens on that");

      for (const auto view : {OrgansOpenOn::TwoPanels, OrgansOpenOn::Panel, OrgansOpenOn::Console}) {
        proc.setOrgansOpenOn(view);
        mp::MasterpieceProcessor next;
        next.loadGlobalDefaults();
        MP_CHECK(next.organsOpenOn() == view, "the setting is kept: " + std::to_string(static_cast<int>(view)));
      }
    }
    mp::setDataFolder(before);
    data.deleteRecursively();
  }
};
static OrgansOpenOnTest g_organsOpenOn;

#endif  // MP_TEST_HAS_AUDIO
