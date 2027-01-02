// Names and buttons keep their words whole in every language the program
// speaks. A width that suits "Reset" cuts "Zurücksetzen".
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "WordsFit.h"

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/Translations.h"
#include "../src/mp_ui/CombinationsWindow.h"
#include "../src/mp_ui/SettingsPages.h"
#include "../src/mp_ui/TextRoom.h"
#include "../src/mp_ui/TuningPanel.h"
#include "../src/mp_ui/Wizard.h"

#include <string>
#include <vector>

using mp::test::Category;

namespace {
struct EnglishAgain {
  ~EnglishAgain() { mp::applyLanguage("en"); }
};
}  // namespace

class WordsFitTest final : public mp::test::Test {
public:
  WordsFitTest() : Test("functional.ui.words-fit", Category::Functional) {}

  void run() override {
    const EnglishAgain backToEnglish;
    juce::MessageManager::getInstance();
    juce::StringArray cut;
    const auto look = [&cut](juce::Component& window, const juce::String& where) {
      juce::StringArray here;
      mp::test::findCutWords(window, here);
      for (const auto& line : here) cut.add(where + ": " + line);
    };
    std::vector<juce::String> codes{"en"};
    for (const auto& l : mp::availableLanguages()) codes.push_back(l.code);
    MP_CHECK(codes.size() >= 8, "the program speaks eight languages");
    for (const auto& code : codes) {
      mp::applyLanguage(code);
      mp::MasterpieceProcessor proc;
      proc.setSimpleMode(false, false);
      {
        mp::ui::TuningPanel tuning(proc);
        look(tuning, code + ", tuning");
      }
      {
        mp::ui::CombinationsPanel combinations(proc);
        const int width = combinations.preferredWidth();
        combinations.setSize(width, combinations.preferredHeight(width));
        look(combinations, code + ", combinations");
      }
      // A window of the usual width, a phone on its side and one upright.
      for (const int width : {936, 756, 456}) {
        mp::ui::MidiListPanel buttons(proc, mp::ui::MidiListPanel::Of::CombinationButtons);
        buttons.setSize(width, 480);
        look(buttons, code + ", combination buttons " + juce::String(width) + " wide");
      }
      {
        juce::AudioDeviceManager devices;
        mp::ui::WizardPanel wizard(proc, devices);
        wizard.setSize(mp::ui::WizardPanel::kWidth, mp::ui::WizardPanel::kHeight);
        juce::TextButton* next = nullptr;
        for (auto* child : wizard.getChildren())
          if (auto* b = dynamic_cast<juce::TextButton*>(child); b != nullptr && b->getButtonText() == TRANS("Next")) next = b;
        MP_CHECK(next != nullptr, "the wizard has a Next button");
        for (int page = 1; page <= 6; ++page) {
          // The third page names this computer's sound devices.
          if (page != 3) look(wizard, code + ", wizard page " + juce::String(page));
          if (page < 6) next->onClick();
        }
      }
    }
    MP_CHECK(cut.isEmpty(), "words cut:\n         " + cut.joinIntoString("\n         ").toStdString());
  }
};
static WordsFitTest g_wordsFit;

// A row too short for its controls narrows all of them by the same share.
class SharedRowTest final : public mp::test::Test {
public:
  SharedRowTest() : Test("functional.ui.words-share-row", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    juce::TextButton a, b, c;
    mp::ui::layAcross({10, 5, 400, 24}, 8, {{&a, 100}, {&b, 60}, {&c, 40}});
    MP_CHECK(a.getBounds() == juce::Rectangle<int>(10, 5, 100, 24) && b.getBounds() == juce::Rectangle<int>(118, 5, 60, 24) &&
                 c.getBounds() == juce::Rectangle<int>(186, 5, 40, 24),
             "with room, each has the width it asks for");
    mp::ui::layAcross({10, 5, 116, 24}, 8, {{&a, 100}, {&b, 60}, {&c, 40}});
    MP_CHECK(a.getWidth() == 50 && b.getWidth() == 30 && c.getWidth() == 20, "with half the room, half of it");
    MP_CHECK(c.getRight() <= 126, "and the last ends inside the row");
  }
};
static SharedRowTest g_sharedRow;

#endif  // MP_TEST_HAS_AUDIO
