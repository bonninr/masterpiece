// The Combinations window in the Simple view (#692): the sequencer is the
// generals, with no frame numbers, Insert, Delete or second row of generals;
// the Advanced view shows them all. The window follows the display mode.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_ui/CombinationsWindow.h"

#include <string>

namespace {

using mp::test::Category;

// The first visible-or-not child button whose text is `text`.
juce::Component* buttonCalled(juce::Component& parent, const juce::String& text) {
  for (auto* c : parent.getChildren())
    if (auto* b = dynamic_cast<juce::Button*>(c); b != nullptr && b->getButtonText() == text) return b;
  return nullptr;
}

class CombinationsSimpleViewTest final : public mp::test::Test {
public:
  CombinationsSimpleViewTest() : Test("functional.ui.combinations-simple-view", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    mp::MasterpieceProcessor proc;
    const bool was = proc.simpleMode();

    proc.setSimpleMode(true, false);
    mp::ui::CombinationsPanel panel(proc);
    panel.setSize(620, panel.preferredHeight(620));
    const int simpleHeight = panel.preferredHeight(620);
    auto* insert = buttonCalled(panel, "Insert");
    // The generals' own +; the divisionals' stays hidden until Own level is on (#1640).
    bool plusShown = false, ownLevelShown = false;
    for (auto* c : panel.getChildren())
      if (auto* b = dynamic_cast<juce::Button*>(c); b != nullptr && b->getButtonText() == "+" && b->isVisible()) {
        plusShown = plusShown || b->getTooltip() == "The next general";
        ownLevelShown = ownLevelShown || b->getTooltip() == "The divisionals' next level";
      }
    MP_CHECK(insert != nullptr && !insert->isVisible(), "Simple: no Insert");
    MP_CHECK(plusShown, "Simple: + steps through the generals");
    MP_CHECK(!ownLevelShown, "the divisionals' level waits for Own level");
    // The player's generals in their own row, as in 0.9: beside the stepper's 1.
    auto* one = buttonCalled(panel, "1");
    int onesShown = 0;
    for (auto* c : panel.getChildren())
      if (auto* b = dynamic_cast<juce::Button*>(c); b != nullptr && b->getButtonText() == "1" && b->isVisible())
        ++onesShown;
    MP_CHECK(one != nullptr, "the general 1 is there");
    MP_CHECK(onesShown == 2, "Simple: the generals' row and the stepper's, got " + std::to_string(onesShown) + " buttons \"1\"");

    proc.setSimpleMode(false, false);
    panel.refresh();
    MP_CHECK(insert != nullptr && insert->isVisible(), "Advanced: Insert shown");
    MP_CHECK(buttonCalled(panel, ">") != nullptr, "Advanced: > steps through the frames");
    MP_CHECK(panel.preferredHeight(620) > simpleHeight, "Advanced: the player's generals take room");

    // #841: one side of the window at a time.
    const int viewWas = proc.combinationsView();
    const int bothHeight = panel.preferredHeight(620);
    proc.setCombinationsView(2);
    panel.showView();
    MP_CHECK(insert != nullptr && insert->isVisible(), "the sequencer alone keeps Insert");
    MP_CHECK(panel.preferredHeight(620) < bothHeight, "and takes less room");
    proc.setCombinationsView(1);
    panel.showView();
    MP_CHECK(insert != nullptr && !insert->isVisible(), "the combinations alone leave the sequencer out");
    MP_CHECK(panel.preferredHeight(620) < bothHeight, "and take less room");
    proc.setCombinationsView(viewWas);
    panel.showView();

    // #1248: a named general gets a piston wide enough for its name.
    auto general = [&panel]() -> juce::Component* {
      for (auto* c : panel.getChildren())
        if (auto* b = dynamic_cast<juce::Button*>(c); b != nullptr && b->getTooltip().startsWith("General 1"))
          return b;
      return nullptr;
    };
    const int plainW = general() != nullptr ? general()->getWidth() : 0;
    MP_CHECK(plainW > 0 && plainW < 60, "unnamed, the generals' pistons are narrow: " + std::to_string(plainW) + " px");
    const int plainHeight = panel.preferredHeight(620);
    proc.setGeneralName(1, "Demessieux - Rorate caeli");
    panel.rebuild();
    auto* named = general();
    MP_CHECK(named != nullptr && dynamic_cast<juce::Button*>(named)->getButtonText() == "Demessieux - Rorate caeli",
             "general 1 shows its name");
    if (named != nullptr) {
      MP_CHECK(named->getWidth() >= 130 && named->getWidth() > plainW,
               "a named general is wide enough for it: " + std::to_string(named->getWidth()) + " px");
      MP_CHECK(named->getHeight() > 30, "and tall enough for two lines: " + std::to_string(named->getHeight()) + " px");
    }
    MP_CHECK(panel.preferredHeight(panel.getWidth()) > plainHeight, "the window grows to hold them");
    proc.setGeneralName(1, "");
    panel.rebuild();
    MP_CHECK(general() != nullptr && general()->getWidth() == plainW, "no names, the narrow pistons again");

    // #1259: levels numbered from 0, as Hauptwerk consoles label them.
    const bool levelsWere = proc.stepperLevels(), zeroWas = proc.levelsFromZero();
    proc.setSimpleMode(false, false);
    proc.setStepperLevels(true);
    proc.setLevelsFromZero(true);
    panel.showView();
    const auto tipped = [&panel](const juce::String& tip) {
      for (auto* c : panel.getChildren())
        if (auto* b = dynamic_cast<juce::Button*>(c); b != nullptr && b->getTooltip() == tip) return b;
      return static_cast<juce::Button*>(nullptr);
    };
    auto* first = tipped("General 0 of this level");
    MP_CHECK(first != nullptr && first->getButtonText() == "0", "from 0: the first general reads 0");
    proc.setLevelsFromZero(false);
    panel.showView();
    auto* first1 = tipped("General 1 of this level");
    MP_CHECK(first1 != nullptr && first1->getButtonText() == "1", "from 1: the first general reads 1");
    MP_CHECK(tipped("General 0 of this level") == nullptr, "and none reads 0");
    proc.setLevelsFromZero(zeroWas);
    proc.setStepperLevels(levelsWere);

    proc.setSimpleMode(was, false);
  }
};
static CombinationsSimpleViewTest g_combinationsSimpleView;

// Again (#1324): the sequencer's current frame recalled, its registration
// back after a change by hand, as for a passage on another stop and back.
class SequencerAgainTest final : public mp::test::Test {
public:
  SequencerAgainTest() : Test("functional.ui.sequencer-again", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const juce::File before = mp::dataFolder();
    const auto data = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-sequencer-again");
    data.deleteRecursively();
    data.createDirectory();
    mp::setDataFolder(data);
    {
      const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
      proc.setSimpleMode(false, false);
      proc.setStopEngaged(901, true);
      proc.setCaptureMode(true);
      MP_CHECK(proc.stepperDigit(0), "frame 000 stores the stop");
      proc.setCaptureMode(false);
      proc.setStopEngaged(901, false);
      mp::ui::CombinationsPanel panel(proc);
      panel.setSize(620, panel.preferredHeight(620));
      panel.refresh();
      auto* again = dynamic_cast<juce::Button*>(buttonCalled(panel, "Again"));
      MP_CHECK(again != nullptr && again->isVisible() && again->isEnabled(), "Again is there, with a frame current");
      if (again != nullptr && again->onClick) again->onClick();
      MP_CHECK(proc.stopEngaged(901), "Again brings the frame's stop back");
    }
    mp::setDataFolder(before);
    data.deleteRecursively();
  }
};
static SequencerAgainTest g_sequencerAgain;

}  // namespace

#endif
