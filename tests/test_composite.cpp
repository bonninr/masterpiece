// The composite organ window: its own checks, its entry in the program, and a
// stop listened to, which must leave no trace among the player's organs.
#include "MpTest.h"

#if defined(MP_TEST_HAS_AUDIO) && defined(MP_TEST_HAS_COMPOSITE)

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_composite/window/InstallComposite.h"
#include "../src/mp_ui/Ui.h"
#include "composite/CompositeChecks.h"

using mp::test::Category;

class CompositeChecksTest final : public mp::test::Test {
public:
  CompositeChecksTest() : Test("functional.composite.checks", Category::Functional) {}
  void run() override {
    allCompositeChecks();
    MP_CHECK(compositechecks::checks > 1000, "the checks ran: " + std::to_string(compositechecks::checks));
    for (const std::string& what : compositechecks::failed) MP_CHECK(false, what);
  }
};
static CompositeChecksTest g_compositeChecks;

class CompositePassingOrganTest final : public mp::test::Test {
public:
  CompositePassingOrganTest() : Test("functional.composite.passing-organ", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const juce::File fixtures(juce::String::fromUTF8(MP_TEST_FIXTURES_DIR));
    const juce::File own = fixtures.getChildFile("minimal.Organ_Hauptwerk_xml");
    const juce::File heard = fixtures.getChildFile("m24.expression.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(own, 0, false).ok, "the player's organ opens");
    MP_CHECK(p.lastOrgan() == own, "and is the last one");
    p.setPassingOrgan(heard);
    MP_CHECK(p.loadOrgan(heard, 0, false).ok && p.loadedOrganFile() == heard, "the stop listened to opens");
    MP_CHECK(p.lastOrgan() == own, "the last organ is still the player's");
    p.setPassingOrgan({});
    MP_CHECK(p.loadOrgan(heard, 0, false).ok && p.lastOrgan() == heard, "opened as an organ, it is the last one");
  }
};
static CompositePassingOrganTest g_compositePassingOrgan;

class CompositeWindowTest final : public mp::test::Test {
public:
  CompositeWindowTest() : Test("functional.composite.window", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const auto kept = std::exchange(mp::ui::compositeMaker(), nullptr);
    composite::install();
    {
      mp::MasterpieceProcessor p;
      p.prepareToPlay(48000.0, 256);
      mp::ui::MasterpieceEditor editor(p);
      const auto tool = mp::ui::compositeMaker()(editor, p);
      MP_CHECK(tool != nullptr && !tool->isShown(), "the window is made, hidden");
      tool->organLoaded();
      tool->show(false);
      MP_CHECK(!tool->isShown(), "a load and a close with nothing listened to change nothing");
    }
    mp::ui::compositeMaker() = kept;
  }
};
static CompositeWindowTest g_compositeWindow;

#endif
