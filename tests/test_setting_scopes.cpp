// Every tab of the two settings windows says which organs it reaches, and the
// parts of a tab with another reach say theirs (D#1214).
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/MidiEventDialog.h"
#include "../src/mp_ui/OrganSettings.h"
#include "../src/mp_ui/Scopes.h"
#include "../src/mp_ui/Settings.h"

#include <algorithm>
#include <functional>

using mp::test::Category;
using mp::ui::ScopeTag;
using mp::ui::SettingScope;

namespace {
// The tags in view, top to bottom.
std::vector<const ScopeTag*> tagsIn(const juce::Component& top) {
  std::vector<const ScopeTag*> out;
  const std::function<void(const juce::Component&)> look = [&](const juce::Component& c) {
    for (auto* child : c.getChildren()) {
      if (!child->isVisible()) continue;
      if (auto* tag = dynamic_cast<const ScopeTag*>(child)) out.push_back(tag);
      look(*child);
    }
  };
  look(top);
  std::sort(out.begin(), out.end(), [&](auto* a, auto* b) {
    return top.getLocalPoint(a, juce::Point<int>()).y < top.getLocalPoint(b, juce::Point<int>()).y;
  });
  return out;
}
bool has(const std::vector<const ScopeTag*>& tags, SettingScope s) {
  return std::any_of(tags.begin(), tags.end(), [s](auto* t) { return t->scope() == s; });
}
}  // namespace

class SettingScopesTest final : public mp::test::Test {
public:
  SettingScopesTest() : Test("functional.ui.setting-scopes", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    mp::MasterpieceProcessor proc;
    proc.setSimpleMode(false, false);
    juce::AudioDeviceManager devices;
    const auto check = [](juce::Component& window, const juce::String& tab, SettingScope first) {
      const auto tags = tagsIn(window);
      MP_CHECK(!tags.empty(), "no label on " + tab.toStdString());
      MP_CHECK(tags.front()->scope() == first, "the first label on " + tab.toStdString() + " reads " +
                                                   mp::ui::scopeName(tags.front()->scope()).toStdString());
      for (auto* t : tags)
        MP_CHECK(t->getWidth() == t->width() && t->getHeight() > 0, "a label is cut short on " + tab.toStdString());
      return tags;
    };
    {
      mp::ui::SettingsWindow settings(proc, &devices);
      settings.setSize(960, 560);
      for (const char* tab : {"General", "Audio", "Performance", "MIDI", "Console MIDI", "Console display",
                              "Diagnostics"}) {
        settings.showTab(tab);
        MP_CHECK(settings.currentTab() == tab, std::string("Settings shows ") + tab);
        const auto tags = check(settings, tab, SettingScope::AllOrgans);
        MP_CHECK(has(tags, SettingScope::NewOrgans) == (juce::String(tab) == "MIDI"),
                 std::string("only the default channels are for new organs: ") + tab);
      }
    }
    {
      mp::ui::OrganSettingsWindow organ(proc, {}, &devices);
      organ.setSize(780, 560);
      for (const char* tab : {"Loading", "Stops, ranks and perspectives", "Voicing", "Organ EQ", "Reverb", "MIDI"}) {
        organ.showTab(tab);
        MP_CHECK(organ.currentTab() == tab, std::string("Organ settings shows ") + tab);
        const auto tags = check(organ, tab, SettingScope::ThisOrgan);
        MP_CHECK(has(tags, SettingScope::NewOrgans) == (juce::String(tab) == "MIDI"),
                 std::string("only the channels can start new organs: ") + tab);
      }
      organ.showTab("Outputs");
      const auto tags = check(organ, "Outputs", SettingScope::AllOrgans);
      MP_CHECK(has(tags, SettingScope::ThisOrgan), "the ranks' routes are this organ's");
    }
    // A general is the console's on every organ; a stop belongs to its organ.
    for (const auto& [kind, scope] : {std::pair{mp::MidiTargetKind::PlayerGeneral, SettingScope::AllOrgans},
                                      std::pair{mp::MidiTargetKind::PlayerScoped, SettingScope::AllOrgans},
                                      std::pair{mp::MidiTargetKind::Switch, SettingScope::ThisOrgan}}) {
      auto window = mp::ui::MidiEventDialog::makeContent(proc, kind, 1);
      window->setSize(1040, 530);
      check(*window, "a MIDI window", scope);
    }
  }
};
static SettingScopesTest g_settingScopes;

#endif  // MP_TEST_HAS_AUDIO
