// General Cancel ends Set scope and Show scope (#1779): left on by accident,
// either changes what the next scoped piston does.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"

using mp::test::Category;

class CancelEndsScopeTest final : public mp::test::Test {
public:
  CancelEndsScopeTest() : Test("functional.control.cancel-ends-scope", Category::Functional) {}

  void run() override {
    const juce::File fixture(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-cancel-scope");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto odf = dir.getChildFile("cancelscope.Organ_Hauptwerk_xml");
    fixture.copyFileTo(odf);

    mp::MasterpieceProcessor proc;
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the organ loads");
    proc.setScopedCount(10);

    // Set scope, armed and forgotten.
    proc.setScopeArmed(true);
    proc.pressGeneralCancel();
    MP_CHECK(!proc.scopeArmed(), "General Cancel lets Set scope go");

    // Show scope, on over a drawn stop: the cancel ends it, and the stop it
    // kept stays cancelled.
    proc.setSwitchEngaged(1101, true);
    MP_CHECK(proc.switchEngaged(1101), "a stop is drawn");
    proc.setShowScope(true);
    MP_CHECK(proc.showScope(), "Show scope is on");
    proc.pressGeneralCancel();
    MP_CHECK(!proc.showScope() && proc.shownScope() == 0, "General Cancel turns Show scope off");
    MP_CHECK(!proc.switchEngaged(1101), "and the stop Show scope kept is not drawn again");

    // Show scope turned off by hand still draws the registration again.
    proc.setSwitchEngaged(1101, true);
    proc.setShowScope(true);
    proc.setSwitchEngaged(1101, false);
    proc.setShowScope(false);
    MP_CHECK(proc.switchEngaged(1101), "Show scope turned off by hand draws the registration it kept");

    // With neither on, the cancel is the cancel it was.
    proc.pressGeneralCancel();
    MP_CHECK(!proc.switchEngaged(1101) && !proc.scopeArmed() && !proc.showScope(), "a plain cancel still cancels");

    proc.settingsFileFor(odf).deleteFile();
    proc.combinationFileFor(odf).deleteFile();
    dir.deleteRecursively();
  }
};
static CancelEndsScopeTest g_cancelEndsScope;

#endif  // MP_TEST_HAS_AUDIO
