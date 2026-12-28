// All ranks in Choose by on the Voicing page (#1834): one move of a slider
// reaches the whole organ, ranks left out of the load excepted.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/Settings.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace {

using mp::test::Category;

template <typename T>
T* titled(juce::Component& root, const juce::String& title) {
  for (auto* c : root.getChildren()) {
    if (auto* t = dynamic_cast<T*>(c); t != nullptr && t->getTitle() == title) return t;
    if (auto* deeper = titled<T>(*c, title); deeper != nullptr) return deeper;
  }
  return nullptr;
}

class VoicingAllRanksTest final : public mp::test::Test {
public:
  VoicingAllRanksTest() : Test("functional.ui.voicing-all-ranks", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    const auto data = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-voicing-all-ranks");
    data.deleteRecursively();
    data.createDirectory();
    // Put back however the test ends: a failed check throws.
    struct Restore {
      juce::File previous, data;
      ~Restore() {
        mp::setDataFolder(previous);
        data.deleteRecursively();
      }
    } restore{mp::dataFolder(), data};
    mp::setDataFolder(data);
    mp::MasterpieceProcessor proc;
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/m24.expression.Organ_Hauptwerk_xml");
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
    std::set<mp::Id> ranks;
    for (const auto& [id, r] : proc.organModel().ranks) ranks.insert(id);
    MP_CHECK(ranks.size() >= 2, "the fixture has two ranks or more, got " + std::to_string(ranks.size()));

    mp::ui::VoicingPanel panel(proc);
    panel.setSize(1000, 820);
    auto* by = titled<juce::ComboBox>(panel, TRANS("Choose by"));
    auto* level = titled<juce::Slider>(panel, TRANS("Level"));
    MP_CHECK(by != nullptr && level != nullptr, "the choice and the level are on the page");
    if (by == nullptr || level == nullptr) return;
    const auto gain = [&proc](mp::Id id) { return proc.voicing().live().rank(id).gainDb; };

    // The page opens on one rank: a move reaches that one alone.
    level->setValue(-2.0, juce::sendNotificationSync);
    MP_CHECK(std::count_if(ranks.begin(), ranks.end(), [&](mp::Id id) { return gain(id) != 0.0f; }) == 1,
             "one rank follows at first");

    int all = -1;
    for (int i = 0; i < by->getNumItems(); ++i)
      if (by->getItemText(i) == TRANS("All ranks")) all = i;
    MP_CHECK(all == by->getNumItems() - 1, "All ranks ends the list");
    by->setSelectedItemIndex(all, juce::sendNotificationSync);
    MP_CHECK(proc.voicingTarget().ranks.size() == ranks.size(), "the console's voicing buttons reach every rank too");
    level->setValue(-5.0, juce::sendNotificationSync);
    for (const mp::Id id : ranks)
      MP_CHECK(std::abs(gain(id) + 5.0f) < 0.01f,
               "rank " + std::to_string(id) + " follows, got " + std::to_string(gain(id)));

    // Another organ, or the same one read again, keeps the choice.
    panel.refresh();
    MP_CHECK(by->getText() == TRANS("All ranks"), "the choice stays when the page is filled again");
  }
};
VoicingAllRanksTest g_voicingAllRanks;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
