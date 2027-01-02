// The closed settings lock holds every way to the setup, and closing it ends
// what was being set up.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_ui/CombinationsWindow.h"
#include "../src/mp_ui/CouplersWindow.h"
#include "../src/mp_ui/Icons.h"
#include "../src/mp_ui/LockUi.h"
#include "../src/mp_ui/OpenWindow.h"
#include "../src/mp_ui/Settings.h"
#include "../src/mp_ui/Ui.h"

#include <string>
#include <utility>

namespace {

using mp::test::Category;
using mp::test::SmallOrgan;

// Whatever a press opened, closed again: how many times the code was asked.
int codesAsked() {
  juce::PopupMenu::dismissAllActiveMenus();
  int asked = 0;
  auto& desktop = juce::Desktop::getInstance();
  for (int i = desktop.getNumComponents(); --i >= 0;) {
    auto* c = desktop.getComponent(i);
    auto* question = dynamic_cast<juce::AlertWindow*>(c);
    if (question != nullptr && question->getTextEditor("code") != nullptr) ++asked;
    if (question != nullptr || dynamic_cast<juce::DialogWindow*>(c) != nullptr) delete c;
  }
  return asked;
}

template <typename Kind, typename Wanted>
Kind* partOf(juce::Component& in, const Wanted& wanted) {
  for (auto* c : in.getChildren()) {
    if (auto* part = dynamic_cast<Kind*>(c); part != nullptr && wanted(*part)) return part;
    if (auto* deeper = partOf<Kind>(*c, wanted)) return deeper;
  }
  return nullptr;
}

juce::Button* buttonOf(juce::Component& in, const juce::String& text) {
  return partOf<juce::Button>(in, [&text](const juce::Button& b) { return b.getButtonText() == text; });
}

void press(juce::Button& b) {
  if (b.getClickingTogglesState()) b.setToggleState(!b.getToggleState(), juce::dontSendNotification);
  if (b.onClick) b.onClick();
}

bool learning(const mp::MasterpieceProcessor& proc) { return proc.midiMap().learning(); }

class LockCoversTheSetupTest final : public mp::test::Test {
public:
  LockCoversTheSetupTest() : Test("functional.ui.lock-covers-the-setup", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-lock-covers");
    folder.deleteRecursively();
    folder.createDirectory();
    const auto previous = mp::dataFolder();
    mp::setDataFolder(folder);
    covered();
    codesAsked();
    mp::setDataFolder(previous);
    folder.deleteRecursively();
  }

private:
  void held(const std::string& what, juce::Component& in, const juce::String& text) {
    auto* button = buttonOf(in, text);
    MP_CHECK(button != nullptr, what + " has its button");
    if (button == nullptr) return;
    press(*button);
    MP_CHECK(codesAsked() == 1, what + " asks for the code");
  }

  void covered() {
    const SmallOrgan organ("mp-lock-covers-organ", 2, 7182);
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(organ.odf, 0, false).ok, "the organ loads");
    proc.setScopedCount(10);
    mp::ui::MasterpieceEditor editor(proc);
    editor.setSize(1200, 700);
    editor.organLoadedForTest();
    auto& lock = proc.settingsLock();
    MP_CHECK(lock.set("1234") && !lock.closed(), "the lock is there, open");
    editor.tickForTest();
    codesAsked();

    // What is being set up as the padlock closes.
    editor.addPanelForTest();
    auto* panel = partOf<mp::ui::PanelView>(editor, [](const auto&) { return true; });
    auto* edit = panel != nullptr ? buttonOf(*panel, TRANS("Edit")) : nullptr;
    auto* padlock = partOf<mp::ui::PadlockButton>(editor, [](const auto& b) { return b.isVisible(); });
    MP_CHECK(edit != nullptr && padlock != nullptr, "a panel with Edit, and the padlock on the bar");
    if (edit == nullptr || padlock == nullptr) return;
    press(*edit);
    MP_CHECK(edit->getToggleState(), "the panel is being edited");
    proc.beginLearn(mp::MidiTargetKind::Panic, 0, false);
    MP_CHECK(learning(proc), "and a learn waits for a button");
    padlock->onClick();
    MP_CHECK(lock.closed(), "the padlock closes");
    MP_CHECK(!edit->getToggleState(), "the panel is edited no more");
    MP_CHECK(!learning(proc), "the learn is over");

    // The organ's own settings, in the Couplers window.
    int loads = 0;
    mp::ui::CouplersPanel couplers(proc);
    couplers.onExtraCouplers = couplers.onBassCouplers = [&loads] { ++loads; };
    held("Extra couplers", couplers, TRANS("Extra couplers"));
    held("Bass and melody couplers", couplers, TRANS("Bass and melody couplers"));
    MP_CHECK(loads == 0, "neither loads the organ again, got " + std::to_string(loads));
    if (auto* top = partOf<juce::ComboBox>(couplers, [](const auto&) { return true; })) {
      const int before = proc.bassCouplerTop();
      top->setSelectedId(48, juce::sendNotificationSync);
      MP_CHECK(codesAsked() == 1, "the bass coupler's range asks for the code");
      MP_CHECK(proc.bassCouplerTop() == before && top->getSelectedId() != 48,
               "and stays, at " + std::to_string(proc.bassCouplerTop()));
    }

    // Panels, organs on the disk, MIDI.
    editor.chooseViewItemForTest(1200);
    MP_CHECK(codesAsked() == 1, "a panel's new name asks for the code");
    editor.chooseViewItemForTest(1100);
    MP_CHECK(codesAsked() == 1 && editor.panelCountForTest() == 1, "the panel is not deleted");
    editor.chooseViewItemForTest(1001);
    MP_CHECK(codesAsked() == 1 && editor.panelCountForTest() == 1, "and there is no second one");
    {
      mp::ui::OpenPanel open(proc, [](const juce::File&) {}, [] {});
      held("Uninstall", open, TRANS("Uninstall organ..."));
      // A row's own way to an organ's settings.
      const auto favourites = proc.favourites().organs;
      proc.favourites().organs.set(1, {"Small", organ.odf.getFullPathName().toStdString()});
      int opened = 0;
      mp::ui::OpenPanel rows(proc, [](const juce::File&) {}, [] {}, [&opened](const juce::File&) { ++opened; });
      held("A row's Settings", rows, TRANS("Settings"));
      MP_CHECK(opened == 0, "and opens nothing");
      proc.favourites().organs = favourites;
      mp::ui::RecorderPanel recorder(proc);
      held("The recorder's MIDI", recorder, TRANS("MIDI..."));
    }
    auto* panic = partOf<mp::ui::IconButton>(
        editor, [](const mp::ui::IconButton& b) { return b.getButtonText() == TRANS("Panic"); });
    MP_CHECK(panic != nullptr && panic->onRightClick, "Panic has a menu");
    if (panic != nullptr && panic->onRightClick) {
      panic->onRightClick();
      MP_CHECK(codesAsked() == 1, "Panic's menu asks for the code");
    }
    if (auto* menus = editor.menuBarForTest()) {
      menus->getMenuForIndex(4, {});
      menus->menuItemSelected(27, 4);
      MP_CHECK(codesAsked() == 1, "Window > Controllers asks for the code");
    }

    // The names of combinations, once the lock covers them.
    lock.open("1234");
    lock.coverCombinations(true);
    lock.close();
    mp::ui::CombinationsPanel pistons(proc);
    auto* row = partOf<juce::Label>(pistons, [](const juce::Label& l) { return l.isEditableOnDoubleClick(); });
    MP_CHECK(row != nullptr, "a row of scoped pistons has a label to write");
    if (row != nullptr) {
      row->setText("Mine", juce::sendNotificationSync);
      MP_CHECK(codesAsked() == 1, "writing it asks for the code");
      MP_CHECK(proc.playerCombinations().scopedRowName(0).empty(),
               "and keeps none, got " + proc.playerCombinations().scopedRowName(0));
    }
    lock.open("1234");
    lock.remove();
  }
};
static LockCoversTheSetupTest g_lockCoversTheSetup;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
