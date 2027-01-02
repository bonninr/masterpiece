// Asked first: what cannot be had back is not lost to one press. A set of
// registrations deleted, an EQ profile written over, and an organ whose drive
// is away loaded again.
#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_ui/CombinationsWindow.h"
#include "../src/mp_ui/Settings.h"
#include "../src/mp_ui/Ui.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#if JUCE_LINUX
namespace juce::detail {
bool dispatchNextMessageOnSystemQueue(bool returnIfNoPendingMessages);
}
#endif

namespace {

using mp::test::Category;
using mp::test::SmallOrgan;

// A question comes up and its answer comes back as messages, which these
// tests run on Linux alone.
void settle() {
#if JUCE_LINUX
  for (int i = 0; i < 200; ++i)
    if (!juce::detail::dispatchNextMessageOnSystemQueue(true)) juce::Thread::sleep(1);
#endif
}

bool canBeAsked() {
#if JUCE_LINUX
  return (juce::SystemStats::getEnvironmentVariable("DISPLAY", {}).isNotEmpty() ||
          juce::SystemStats::getEnvironmentVariable("WAYLAND_DISPLAY", {}).isNotEmpty()) &&
         juce::Desktop::getInstance().getDisplays().getPrimaryDisplay() != nullptr;
#else
  return false;
#endif
}

// The question on the screen, or nullptr.
juce::AlertWindow* question() {
  settle();
  auto& desktop = juce::Desktop::getInstance();
  for (int i = desktop.getNumComponents(); --i >= 0;)
    if (auto* w = dynamic_cast<juce::AlertWindow*>(desktop.getComponent(i)); w != nullptr && w->isCurrentlyModal())
      return w;
  return nullptr;
}

void answer(int with) {
  auto* asked = question();
  MP_CHECK(asked != nullptr, "there is a question to answer");
  if (asked == nullptr) return;
  asked->exitModalState(with);
  settle();
}

juce::Button* buttonOf(juce::Component& in, const std::function<bool(const juce::Button&)>& wanted) {
  for (auto* c : in.getChildren()) {
    if (auto* b = dynamic_cast<juce::Button*>(c); b != nullptr && wanted(*b)) return b;
    if (auto* deeper = buttonOf(*c, wanted)) return deeper;
  }
  return nullptr;
}

class DeleteSetAsksTest final : public mp::test::Test {
public:
  DeleteSetAsksTest() : Test("functional.ui.delete-set-asks", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    if (!canBeAsked()) return;
    const SmallOrgan organ("mp-delete-set", 2, 7193);
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(organ.odf, 0, false).ok, "the organ loads");
    MP_CHECK(p.saveCombinationSetAs("Mass") && p.combinationSetName() == "Mass", "a set is in use");
    const auto there = [&p] {
      const auto sets = p.combinationSets();
      return std::find(sets.begin(), sets.end(), "Mass") != sets.end();
    };
    mp::ui::CombinationsPanel panel(p);
    panel.refresh();
    auto* remove = buttonOf(panel, [](const juce::Button& b) { return b.getButtonText() == TRANS("Delete") && b.isEnabled(); });
    MP_CHECK(remove != nullptr && remove->onClick, "its Delete button is on");
    if (remove == nullptr || !remove->onClick) return;
    remove->onClick();
    const auto* asked = question();
    MP_CHECK(asked != nullptr && asked->getName() == TRANS("Delete set"), "it asks");
    MP_CHECK(there() && p.combinationSetName() == "Mass", "and deletes nothing yet");
    answer(0);
    MP_CHECK(there() && p.combinationSetName() == "Mass", "Cancel leaves the set");
    remove->onClick();
    answer(1);
    MP_CHECK(!there() && p.combinationSetName().empty(), "Delete deletes it, and the organ's own set is in use");

    // Another organ comes in while it asks: its set of that name is its own.
    MP_CHECK(p.saveCombinationSetAs("Mass"), "a set again");
    panel.refresh();
    remove->onClick();
    MP_CHECK(p.loadOrgan(organ.odf, 0, false).ok, "the organ loads again");
    answer(1);
    MP_CHECK(there(), "an answer given after that deletes nothing");
  }
};
DeleteSetAsksTest g_deleteSetAsks;

class SaveProfileAsksTest final : public mp::test::Test {
public:
  SaveProfileAsksTest() : Test("functional.ui.save-profile-asks", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    if (!canBeAsked()) return;
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    mp::VoicingEqSettings nave;
    nave.on = true;
    nave.bandsDb[0] = 6.0;
    MP_CHECK(p.saveEqProfile("Nave", nave), "a profile, as other outputs follow it");
    const auto bass = [&p] {
      mp::VoicingEqSettings now;
      return p.eqProfile("Nave", now) ? now.bandsDb[0] : -99.0;
    };
    const auto panel = mp::ui::makeOutputEqPanel(p, 1);
    auto* save = buttonOf(*panel, [](const juce::Button& b) { return b.getButtonText() == TRANS("Save as profile..."); });
    MP_CHECK(save != nullptr && save->onClick, "the output's EQ has its button");
    if (save == nullptr || !save->onClick) return;
    const auto named = [&save](const juce::String& name) {
      save->onClick();
      auto* prompt = question();
      MP_CHECK(prompt != nullptr && prompt->getTextEditor("name") != nullptr, "it asks for a name");
      if (prompt == nullptr || prompt->getTextEditor("name") == nullptr) return false;
      prompt->getTextEditor("name")->setText(name);
      answer(1);
      return true;
    };
    if (!named("Nave")) return;
    MP_CHECK(question() != nullptr && bass() == 6.0, "a name there is: it asks again, and writes nothing yet");
    answer(0);
    MP_CHECK(bass() == 6.0 && p.busEqProfile(1).empty(), "Cancel leaves the profile, and the output its own EQ");
    if (!named("Nave")) return;
    answer(1);
    MP_CHECK(bass() == 0.0 && p.busEqProfile(1) == "Nave", "Replace writes this output's EQ into it");
    if (!named("Nave")) return;
    MP_CHECK(question() == nullptr, "the profile the output follows is its own: nothing to ask");
    if (!named("Choir")) return;
    MP_CHECK(question() == nullptr && p.busEqProfile(1) == "Choir", "and a new name is taken at once");
  }
};
SaveProfileAsksTest g_saveProfileAsks;

class ReloadWithoutItsDriveTest final : public mp::test::Test {
public:
  ReloadWithoutItsDriveTest() : Test("functional.ui.reload-without-its-drive", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    if (!canBeAsked()) return;
    SmallOrgan organ("mp-reload-away", 2, 7194);
    mp::test::Hands h(organ.odf);
    mp::ui::MasterpieceEditor editor(h.proc);
    editor.setSize(1000, 700);
    editor.organLoadedForTest();
    organ.root.deleteRecursively();
    MP_CHECK(!organ.odf.existsAsFile(), "the organ's drive is away");
    auto* menus = editor.menuBarForTest();
    MP_CHECK(menus != nullptr, "the window has its menus");
    if (menus == nullptr) return;
    bool on = false;
    const auto menu = menus->getMenuForIndex(1, {});
    for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
      if (it.getItem().text == TRANS("Reload organ")) on = it.getItem().isEnabled;
    MP_CHECK(on, "the Organ menu is the loaded organ's all the same");
    editor.reloadOrgan();
    MP_CHECK(!h.proc.organLoading() && h.proc.loadedOrganFile() == organ.odf, "the organ in memory stays");
    const auto* said = question();
    MP_CHECK(said != nullptr && said->getName() == TRANS("Reload organ"), "and a message says why");
    answer(0);
    h.host({juce::MidiMessage::noteOn(1, 40, 0.8f)});
    h.run(4);
    MP_CHECK(h.voices() > 0, "it goes on playing");
  }
};
ReloadWithoutItsDriveTest g_reloadWithoutItsDrive;

}  // namespace

#endif
