// View > Full screen on a desktop (Discussion #717): the console takes the
// whole window, the menus and the top bar come over it while the mouse is at
// the top edge with a button to leave, and Escape or F11 leave.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/Ui.h"

using mp::test::Category;

class FullScreenTest final : public mp::test::Test {
public:
  FullScreenTest() : Test("functional.ui.full-screen", Category::Functional) {}

  void run() override {
    mp::MasterpieceProcessor proc;
    mp::ui::MasterpieceEditor editor(proc);
    editor.setSize(1200, 700);
    int calls = 0;
    bool asked = false;
    editor.onFullScreen = [&](bool on) {
      ++calls;
      asked = on;
    };

    const auto windowed = editor.contentBoundsForTest();
    MP_CHECK(windowed.getY() > 0, "in a window the band sits above the console");
    MP_CHECK(!editor.fileMenuBoundsForTest().isEmpty(), "and the menus are there");

    editor.setFullScreen(true);
    MP_CHECK(editor.fullScreen() && calls == 1 && asked, "the window is asked to cover the display");
    const auto full = editor.contentBoundsForTest();
    MP_CHECK(full.getY() == 0 && full.getHeight() > windowed.getHeight(),
             "full screen, the console has the whole window: top " + std::to_string(full.getY()));
    MP_CHECK(editor.fileMenuBoundsForTest().isEmpty(), "and the menus are away");
    MP_CHECK(!editor.exitFullScreenShownForTest(), "as is the way out");

    editor.showFullScreenBandForTest(true);
    MP_CHECK(!editor.fileMenuBoundsForTest().isEmpty(), "the mouse at the top brings the menus back");
    MP_CHECK(editor.exitFullScreenShownForTest(), "with the button to leave");
    MP_CHECK(editor.contentBoundsForTest() == full, "laid over the console, which stays where it is");
    editor.showFullScreenBandForTest(false);
    MP_CHECK(editor.fileMenuBoundsForTest().isEmpty(), "and away again when the mouse leaves");

    editor.pressKeyForTest(juce::KeyPress(juce::KeyPress::escapeKey));
    MP_CHECK(!editor.fullScreen() && calls == 2 && !asked, "Escape leaves full screen");
    MP_CHECK(editor.contentBoundsForTest() == windowed, "the console is back under the band");
    MP_CHECK(!editor.pressKeyForTest(juce::KeyPress(juce::KeyPress::escapeKey)),
             "out of full screen, Escape is left to the rest of the program");

    editor.pressKeyForTest(juce::KeyPress(juce::KeyPress::F11Key));
    MP_CHECK(editor.fullScreen(), "F11 goes in");
    editor.pressKeyForTest(juce::KeyPress(juce::KeyPress::F11Key));
    MP_CHECK(!editor.fullScreen(), "and out");

    // A plug-in's editor, or a phone's: no window of its own to cover.
    editor.onFullScreen = nullptr;
    MP_CHECK(!editor.pressKeyForTest(juce::KeyPress(juce::KeyPress::F11Key)) && !editor.fullScreen(),
             "with no window to cover, F11 is left alone");
  }
};
static FullScreenTest g_fullScreen;

// Pictures of the top bar with the level and the general (#1553), written to
// MP_SHOTS (a folder) when it is set; a data folder of its own.
#include "../src/mp_audio/DataFolder.h"
struct LevelGeneralShotsProbe final : mp::test::Test {
  LevelGeneralShotsProbe() : Test("probe.shots.level-general", Category::Functional) {}
  void run() override {
    const char* dir = std::getenv("MP_SHOTS");
    if (dir == nullptr) return;
    const juce::File out(juce::String::fromUTF8(dir));
    out.createDirectory();
    mp::setDataFolder(out.getChildFile("data"));
    {
      const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
      proc.setShowPlayerBar(false);  // open, it takes the frame off the top bar
      mp::ui::MasterpieceEditor editor(proc);
      editor.setSize(1400, 760);
      editor.organLoadedForTest();
      const auto save = [&](const juce::String& name) {
        editor.tickForTest();
        const auto r = editor.stepFrameBoundsForTest();
        const juce::Rectangle<int> band(0, 0, editor.getWidth(), r.getBottom() + 8);
        const juce::Image img = editor.createComponentSnapshot(band, true, 2.0f);
        juce::FileOutputStream s(out.getChildFile(name));
        s.setPosition(0);
        s.truncate();
        juce::PNGImageFormat().writeImageToStream(img, s);
      };
      // The sequencer: dashes before the first frame, then the frame alone,
      // and levels of generals: the level and a dash before the first (#1640).
      // The Simple display mode always counts in levels: off for the sequencer.
      proc.setSimpleMode(false, false);
      proc.setStepperLevels(false);
      save("sequencer-none.png");
      MP_CHECK(editor.stepFrameNumbersForTest() == "|---", "dashes before the first frame");
      proc.setStepperLevels(true);
      proc.setLevelSize(8);
      save("levels-none.png");
      MP_CHECK(editor.stepFrameNumbersForTest() == "1|-", "the level and a dash before the first general");
      proc.stepperGoto(12);
      save("level-general.png");
      proc.pressDivisional(proc.playerCombinations().divisions()[0].divisionId, 4);
      save("level-divisional.png");
      proc.setStepperLevels(false);
      save("sequencer-frame.png");
      MP_CHECK(editor.stepFrameNumbersForTest().startsWith("|") &&
                   editor.stepFrameNumbersForTest().length() == 4,
               "the frame alone, three digits");
    }
    mp::setDataFolder({});
  }
};
static LevelGeneralShotsProbe g_levelGeneralShots;

#endif  // MP_TEST_HAS_AUDIO
