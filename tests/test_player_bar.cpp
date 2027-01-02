// The player bar (D#1721): off as the program comes; on, a strip along the
// bottom of the window that the console gives room to. Its Set, digits,
// steps, General Cancel and Record do what the combinations window's do;
// Show scope and Set scope join it with scoped pistons and are lit as they are
// (#1778). The setting is kept. With MP_SHOTS set, a picture of it.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/Styles.h"
#include "../src/mp_ui/Ui.h"

#include <cstdlib>

using mp::test::Category;

class PlayerBarTest final : public mp::test::Test {
public:
  PlayerBarTest() : Test("functional.ui.player-bar", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    const juce::File global = proc.globalSettingsFile();
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();
    MP_CHECK(proc.showPlayerBar(), "on as the program comes");
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the organ loads");
    proc.setSimpleMode(false, false);
    proc.setStepperLevels(false);

    {
      mp::ui::MasterpieceEditor editor(proc);
      editor.setSize(1200, 700);
      auto& bar = editor.playerBar();
      MP_CHECK(bar.isVisible() && !editor.openPlayerBarButton().isVisible(), "shown as the program comes");
      bar.closeButton().onClick();
      MP_CHECK(!bar.isVisible() && !proc.showPlayerBar(), "its arrow closes it");
      MP_CHECK(global.loadFileAsString().contains("playerbar 0"), "and that is remembered");
      MP_CHECK(editor.openPlayerBarButton().isVisible() && !editor.openPlayerBarButton().getBounds().isEmpty(),
               "an arrow in the status line opens it");
      editor.openPlayerBarButton().onClick();
      MP_CHECK(bar.isVisible() && proc.showPlayerBar(), "it is open again");
      // Above the status line, which keeps the window's last 20 px.
      MP_CHECK(bar.getBottom() == editor.getHeight() - 20 && bar.getWidth() == editor.getWidth() &&
                   bar.getHeight() == mp::ui::PlayerBar::kHeight,
               "along the whole bottom of the window, over the status line: " + bar.getBounds().toString().toStdString());
      for (auto* c : editor.getChildren())
        if (c != &bar && c->isVisible() && !c->getBounds().isEmpty() && c->getY() < bar.getY())
          MP_CHECK(c->getBottom() <= bar.getY(), "nothing above it reaches into it: " + c->getName().toStdString());

      // Set, then a digit: the frame ending in 3 stores what is drawn.
      const mp::Id stop = proc.organModel().stops.begin()->first;
      proc.setStopEngaged(stop, true);
      bar.setButton().onClick();
      MP_CHECK(proc.captureMode(), "Set turns capture on");
      bar.digit(3).onClick();
      proc.setCaptureMode(false);
      MP_CHECK(proc.playerCombinations().frameSet(4), "Set and 3 store frame 003");
      bar.cancelButton().onClick();
      MP_CHECK(!proc.stopEngaged(stop), "General Cancel pushes the stop in");
      bar.digit(3).onClick();
      MP_CHECK(proc.stopEngaged(stop), "3 recalls frame 003");
      bar.refresh();
      MP_CHECK(bar.digit(3).findColour(juce::TextButton::buttonColourId) != bar.digit(4).findColour(juce::TextButton::buttonColourId),
               "the frame drawn is lit");
      bar.nextButton().onClick();
      MP_CHECK(proc.playerCombinations().frame() == 5, "> steps on a frame");
      bar.backButton().onClick();
      const int back = proc.playerCombinations().frame();
      MP_CHECK(back >= 1 && back < 5, "-10 goes back, as far as the first frame");
      bar.forwardButton().onClick();
      MP_CHECK(proc.playerCombinations().frame() >= back, "+10 goes on, as far as the last frame");

      // A style's buttons paint the round pistons too, and only the lit one
      // keeps a colour of its own.
      {
        mp::ui::StyleParts relief;
        relief.buttons = "relief";
        mp::ui::applyStyle(relief, {});
        bar.refresh();
        MP_CHECK(!bar.nextButton().isColourSpecified(juce::TextButton::buttonColourId), "a piston takes the style's face");
        const auto picture = [&bar] {
          juce::Image image(juce::Image::RGB, 44, 40, true);
          juce::Graphics g(image);
          bar.nextButton().paintEntireComponent(g, false);
          return image;
        };
        const auto raised = picture();
        relief.buttons = "flat";
        mp::ui::applyStyle(relief, {});
        const auto flat = picture();
        bool same = true;
        for (int y = 0; y < 40 && same; ++y)
          for (int x = 0; x < 44 && same; ++x) same = raised.getPixelAt(x, y) == flat.getPixelAt(x, y);
        MP_CHECK(!same, "the relief is drawn otherwise than the flat one");
        mp::ui::applyStyle(mp::ui::StyleParts{}, {});
        bar.refresh();
      }

      // Shown once: Set and the frame leave the top bar while this bar is on.
      MP_CHECK(editor.stepFrameBoundsForTest().isEmpty(), "the top bar's frame is away");
      proc.setShowPlayerBar(false);
      editor.resized();
      MP_CHECK(!editor.stepFrameBoundsForTest().isEmpty(), "and back with the bar off");
      proc.setShowPlayerBar(true);
      editor.resized();

      // The crescendo's step too, on an organ with a crescendo.
      bar.refresh();
      MP_CHECK(bar.crescendo().isVisible() == (proc.crescendoStepShown() >= 0), "the crescendo shows when there is one");
      if (proc.playerCrescendoControl() != 0) {
        proc.gotoCrescendoStep(5);
        bar.refresh();
        editor.tickForTest();
        MP_CHECK(bar.crescendo().step() == 5 && proc.crescendoStepShown() == 5, "at the step the pedal is on");
        MP_CHECK(editor.tuningStepForTest().isEmpty(), "and the tuning button leaves it to the bar");
        proc.gotoCrescendoStep(0);
        bar.refresh();
      }
      // On a phone its box is narrow: the text shrinks to stay whole.
      {
        mp::ui::StepReadout step;
        step.setSize(100, 44);
        const float full = step.textHeight();
        for (const int width : {60, 48, 36}) {
          step.setSize(width, 44);
          const juce::Font font(juce::FontOptions(step.textHeight(), juce::Font::bold));
          MP_CHECK(step.textHeight() <= full && juce::GlyphArrangement::getStringWidth(font, "Cr 00") <= static_cast<float>(width),
                   "Cr 00 is whole in " + std::to_string(width) + " pixels");
        }
      }

      // The frame readout follows the top bar's.
      editor.tickForTest();
      MP_CHECK(bar.frame().placeNumber.isNotEmpty() &&
                   bar.frame().levelNumber + "|" + bar.frame().placeNumber == editor.stepFrameNumbersForTest(),
               "the frame is the top bar's: " + bar.frame().placeNumber.toStdString());

      // Show scope and Set scope: there with scoped pistons, lit while on.
      bar.refresh();
      MP_CHECK(!bar.showScopeButton().isVisible() && !bar.setScopeButton().isVisible(),
               "no scope buttons without scoped pistons");
      proc.setScopedCount(10);
      bar.refresh();
      MP_CHECK(bar.showScopeButton().isVisible() && bar.setScopeButton().isVisible(),
               "both shown with scoped pistons");
      const auto unlit = bar.showScopeButton().findColour(juce::TextButton::buttonColourId);
      bar.showScopeButton().onClick();
      bar.refresh();
      MP_CHECK(proc.showScope(), "Show scope turns on");
      MP_CHECK(bar.showScopeButton().findColour(juce::TextButton::buttonColourId) != unlit, "and is lit");
      proc.setShowScope(false);
      proc.setScopeArmed(true);
      bar.refresh();
      MP_CHECK(bar.setScopeButton().findColour(juce::TextButton::buttonColourId) != unlit,
               "Set scope armed from MIDI is lit");
      MP_CHECK(bar.showScopeButton().findColour(juce::TextButton::buttonColourId) == unlit,
               "Show scope off is not");
      bar.setScopeButton().onClick();
      MP_CHECK(!proc.scopeArmed(), "a press lets Set scope go");

      // Record starts a take and stops it.
      bar.recordButton().onClick();
      MP_CHECK(proc.recorder().isRecording(), "Record starts a take");
      MP_CHECK(bar.recordButton().getButtonText() == TRANS("Stop"), "and reads Stop");
      MP_CHECK(bar.recordButton().recording, "it shows the stop square");
      bar.recordButton().onClick();
      MP_CHECK(!proc.recorder().isRecording(), "a second press stops it");

      // A narrow window: every control inside the strip.
      editor.setSize(640, 500);
      for (auto* c : bar.getChildren())
        if (c->isVisible())
          MP_CHECK(c->getRight() <= bar.getWidth() && c->getX() >= 0 && c->getWidth() > 0,
                   "each control fits a narrow window");

      // A large window: larger pistons with room between them (D#1721).
      editor.setSize(1600, 1000);
      MP_CHECK(bar.getHeight() == mp::ui::PlayerBar::kTallHeight, "a high window makes the bar higher");
      const auto three = bar.digit(3).getBounds(), four = bar.digit(4).getBounds();
      MP_CHECK(three.getWidth() >= 46 && three.getHeight() >= 46, "its pistons are larger: " + three.toString().toStdString());
      MP_CHECK(four.getX() - three.getRight() >= 8, "with room between them: " + four.toString().toStdString());
      MP_CHECK(bar.frame().getRight() < bar.recordButton().getX() &&
                   bar.recordButton().getRight() <= bar.closeButton().getX(),
               "and Record keeps the right end");

      if (const char* dir = std::getenv("MP_SHOTS")) {
        const juce::File out(juce::String::fromUTF8(dir));
        out.createDirectory();
        editor.setSize(1280, 760);
        bar.refresh();
        juce::FileOutputStream s(out.getChildFile("player-bar.png"));
        s.setPosition(0);
        s.truncate();
        juce::PNGImageFormat().writeImageToStream(editor.createComponentSnapshot(editor.getLocalBounds(), true, 1.0f), s);
        editor.setSize(1920, 1010);
        juce::FileOutputStream large(out.getChildFile("player-bar-large.png"));
        large.setPosition(0);
        large.truncate();
        juce::PNGImageFormat().writeImageToStream(editor.createComponentSnapshot(editor.getLocalBounds(), true, 1.0f), large);
        editor.setSize(1280, 760);
        // The bar in every built-in style.
        bar.digit(3).onClick();
        std::vector<std::pair<juce::String, mp::ui::StyleParts>> looks;
        for (const auto& style : mp::ui::stylePresets()) looks.push_back({style.key, style.parts});
        for (const auto& shape : mp::ui::buttonShapeChoices()) {
          mp::ui::StyleParts parts;
          parts.buttons = shape.key;
          looks.push_back({juce::String("shape-") + shape.key, parts});
        }
        for (const auto& [name, parts] : looks) {
          mp::ui::applyStyle(parts, {});
          bar.refresh();
          juce::FileOutputStream one(out.getChildFile("player-bar-" + name + ".png"));
          one.setPosition(0);
          one.truncate();
          juce::PNGImageFormat().writeImageToStream(
              editor.createComponentSnapshot(editor.getLocalBounds().removeFromBottom(120), true, 1.0f), one);
        }
        mp::ui::applyStyle(mp::ui::StyleParts{}, {});
      }

      proc.setShowPlayerBar(false);
      editor.resized();
      MP_CHECK(!bar.isVisible(), "off again, it is gone");
    }

    // Kept in the general settings.
    proc.setShowPlayerBar(false);
    MP_CHECK(global.loadFileAsString().contains("playerbar 0"), "closed is written");
    {
      mp::MasterpieceProcessor again;
      again.loadGlobalDefaults();
      MP_CHECK(!again.showPlayerBar(), "and read back");
    }
    proc.setShowPlayerBar(true);
    if (had) global.replaceWithText(before);
    else global.deleteFile();
  }
};
static PlayerBarTest g_playerBar;

#endif  // MP_TEST_HAS_AUDIO
