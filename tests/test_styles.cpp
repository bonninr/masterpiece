// Styles (#1751): every part of a style makes a look that draws the buttons,
// the setting keeps the parts and the player's own styles, Settings > General
// shows a style's parts and keeps or deletes a style of one's own, and the
// first-start setup offers the styles and shapes as a step that applies them
// at once.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/Settings.h"
#include "../src/mp_ui/Styles.h"
#include "../src/mp_ui/Wizard.h"

using mp::test::Category;

namespace {
void collect(juce::Component& root, std::vector<juce::TextButton*>& out) {
  for (auto* c : root.getChildren()) {
    if (auto* b = dynamic_cast<juce::TextButton*>(c)) out.push_back(b);
    collect(*c, out);
  }
}
juce::TextButton* findButton(juce::Component& root, const juce::String& text) {
  std::vector<juce::TextButton*> all;
  collect(root, all);
  for (auto* b : all)
    if (b->getButtonText() == text) return b;
  return nullptr;
}

juce::ComboBox* findBox(juce::Component& root, const juce::String& tooltip) {
  for (auto* c : root.getChildren()) {
    if (auto* box = dynamic_cast<juce::ComboBox*>(c); box != nullptr && box->getTooltip() == tooltip) return box;
    if (auto* found = findBox(*c, tooltip)) return found;
  }
  return nullptr;
}

void snapshot(juce::Component& c, const juce::String& name) {
  const char* dir = std::getenv("MP_SHOTS");
  if (dir == nullptr) return;
  const auto img = c.createComponentSnapshot(c.getLocalBounds(), true, 1.0f);
  juce::Image out(juce::Image::RGB, img.getWidth(), img.getHeight(), false);
  {
    juce::Graphics g(out);
    g.fillAll(mp::ui::windowBackground());
    g.drawImageAt(img, 0, 0);
  }
  juce::File file(juce::String::fromUTF8(dir) + "/" + name + ".png");
  file.deleteFile();
  juce::FileOutputStream os(file);
  juce::PNGImageFormat().writeImageToStream(out, os);
}
}  // namespace

class StylesTest final : public mp::test::Test {
public:
  StylesTest() : Test("functional.ui.styles", Category::Functional) {}

  void run() override {
    using mp::ui::StyleParts;
    juce::MessageManager::getInstance();
    const auto colours = mp::ui::windowColourChoices();
    const auto controls = mp::ui::controlChoices();
    const auto shapes = mp::ui::buttonShapeChoices();
    const auto palettes = mp::ui::buttonColourChoices();
    const auto presets = mp::ui::stylePresets();
    MP_CHECK(colours.size() == 7 && controls.size() == 4 && shapes.size() == 12 && palettes.size() == 9,
             "seven window colours, four looks of the controls, twelve shapes, nine button colours");
    MP_CHECK(presets.size() == 9 && presets.front().parts.isStandard(), "nine styles, the standard one first");
    MP_CHECK(juce::String(colours.front().key) == "standard" && juce::String(controls.front().key) == "modern" &&
                 juce::String(shapes.front().key) == "standard" && juce::String(palettes.front().key) == "standard",
             "every part offers the current look first");

    // The parts' line, and the styles of the first dev builds as parts.
    StyleParts gold;
    gold.colours = "gold";
    gold.buttons = "bevel";
    gold.buttonColours = "gold";
    gold.roundPistons = true;
    MP_CHECK(gold.toString() == "gold modern bevel gold 1" && StyleParts::fromString(gold.toString()) == gold,
             "the parts make one line and back: " + gold.toString().toStdString());
    MP_CHECK(StyleParts{}.toString().isEmpty(), "the standard style is an empty line");
    MP_CHECK(StyleParts::fromStyles("v2", "glossy").toString() == "classic v2 glossy standard 0" &&
                 StyleParts::fromStyles("midnight", "ivory").toString() == "midnight modern soft ivory 1" &&
                 StyleParts::fromStyles("standard", "standard").isStandard(),
             "the old window and button styles keep their look as parts");

    // Every window colour with every look of the controls, and every shape
    // with every button colour, draws a lit and an unlit button and piston
    // into an image without a fault.
    juce::TextButton b("Tutti");
    b.setSize(80, 30);
    const auto draw = [&b] {
      for (int i = 0; i < 2; ++i) {
        juce::Image img(juce::Image::ARGB, 80, 30, true);
        juce::Graphics g(img);
        b.setToggleState(i == 1, juce::dontSendNotification);
        b.paintEntireComponent(g, true);
        if (mp::ui::drawStyledButton(g, b, juce::Colours::grey, false, false, true))
          mp::ui::drawStyledButtonText(g, b, true);
      }
    };
    for (const auto& c : colours)
      for (const auto& k : controls) {
        StyleParts p;
        p.colours = c.key;
        p.controls = k.key;
        mp::ui::applyStyle(p, {});
        draw();
      }
    for (const auto& shape : shapes)
      for (const auto& palette : palettes)
        for (const bool round : {false, true}) {
          StyleParts p;
          p.buttons = shape.key;
          p.buttonColours = palette.key;
          p.roundPistons = round;
          mp::ui::applyStyle(p, {});
          draw();
        }
    const auto windowColour = [] {
      return juce::LookAndFeel::getDefaultLookAndFeel().findColour(juce::ResizableWindow::backgroundColourId);
    };
    mp::ui::applyStyle("contrast", "contrast", {});
    MP_CHECK(windowColour() == juce::Colours::black,
             "the high contrast window is black: " + windowColour().toDisplayString(true).toStdString());
    mp::ui::applyStyle(gold, {});
    MP_CHECK(windowColour() == juce::Colour(0xff0c0b09), "the black and gold window is black");
    {
      // An older look takes the window colours chosen, or keeps its own.
      StyleParts p;
      p.colours = "midnight";
      p.controls = "v2";
      mp::ui::applyStyle(p, {});
      auto& look = juce::LookAndFeel::getDefaultLookAndFeel();
      MP_CHECK(dynamic_cast<juce::LookAndFeel_V2*>(&look) != nullptr &&
                   dynamic_cast<juce::LookAndFeel_V3*>(&look) == nullptr,
               "V2 controls draw with JUCE's V2 look");
      const auto midnight = juce::LookAndFeel_V4::getMidnightColourScheme().getUIColour(
          juce::LookAndFeel_V4::ColourScheme::windowBackground);
      MP_CHECK(windowColour() == midnight, "V2 controls in the midnight colours");
      p.colours = "classic";
      mp::ui::applyStyle(p, {});
      juce::LookAndFeel_V2 own;
      MP_CHECK(windowColour() == own.findColour(juce::ResizableWindow::backgroundColourId),
               "V2 controls in the classic colours keep V2's own");
    }
    mp::ui::applyStyle(StyleParts{}, {});

    mp::MasterpieceProcessor proc;
    const juce::File global = proc.globalSettingsFile();
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();
    const auto styleLines = [&global] {
      int n = 0;
      for (const auto& line : juce::StringArray::fromLines(global.loadFileAsString()))
        if (line.startsWith("style ")) ++n;
      return n;
    };

    proc.setStyleSetting(gold.toString());
    StyleParts mine = gold;
    mine.colours = "midnight";
    proc.saveStyle("My gold  pistons", mine.toString());
    {
      mp::MasterpieceProcessor again;
      again.loadGlobalDefaults();
      MP_CHECK(again.styleSetting() == gold.toString(),
               "the style comes back at the next start: " + again.styleSetting().toStdString());
      const auto& saved = again.savedStyles();
      MP_CHECK(saved.size() == 1 && saved[0].first == "My gold  pistons" &&
                   StyleParts::fromString(saved[0].second) == mine,
               "a style of one's own comes back with its name and parts");
    }
    proc.setStyleSetting({});
    MP_CHECK(proc.styleSetting().isEmpty() && styleLines() == 0, "the standard style writes no line");
    // The window and button styles of the first dev builds, read as parts.
    global.replaceWithText(global.loadFileAsString() + "windowstyle light\nbuttonstyle brass\n");
    {
      mp::MasterpieceProcessor again;
      again.loadGlobalDefaults();
      MP_CHECK(again.styleSetting() == "light modern soft brass 1",
               "the old style lines read as parts: " + again.styleSetting().toStdString());
    }
    proc.setStyleSetting({});
    proc.deleteSavedStyle("My gold  pistons");
    MP_CHECK(proc.savedStyles().empty(), "a saved style can go");

    {
      // Settings > General: a style sets every part, a part of one's own
      // shows "Custom", and a saved style can go.
      mp::ui::LanguagePanel panel(proc);
      panel.setSize(720, mp::ui::LanguagePanel::contentHeight());
      auto* preset = findBox(panel, TRANS("A whole style. Change any part below, and keep the result as a style of "
                                          "your own"));
      auto* colourBox = findBox(panel, TRANS("The colours of every window. High contrast suits low vision"));
      MP_CHECK(preset != nullptr && colourBox != nullptr, "the general tab lists the styles and their parts");
      if (preset != nullptr && colourBox != nullptr) {
        MP_CHECK(preset->getSelectedId() == 1, "the standard style shows first");
        preset->setSelectedId(6, juce::sendNotificationSync);
        MP_CHECK(StyleParts::fromString(proc.styleSetting()) == presets[5].parts && colourBox->getText() == colours[5].name,
                 "a style sets its parts: " + proc.styleSetting().toStdString());
        snapshot(panel, "style-settings-gold");
        colourBox->setSelectedId(2, juce::sendNotificationSync);
        MP_CHECK(StyleParts::fromString(proc.styleSetting()).colours == "midnight",
                 "a part of one's own changes the style: " + proc.styleSetting().toStdString());
        MP_CHECK(preset->getSelectedId() == 0 && preset->getText() == TRANS("Custom"),
                 "a part of one's own makes the style custom: " + juce::String(preset->getSelectedId()).toStdString() +
                     " " + preset->getText().toStdString());
        proc.saveStyle("Mine", proc.styleSetting());
      }
    }
    {
      mp::ui::LanguagePanel panel(proc);
      panel.setSize(720, mp::ui::LanguagePanel::contentHeight());
      auto* preset = findBox(panel, TRANS("A whole style. Change any part below, and keep the result as a style of "
                                          "your own"));
      auto* remove = findButton(panel, TRANS("Delete style"));
      MP_CHECK(preset != nullptr && preset->getText() == "Mine" && remove != nullptr && remove->isEnabled(),
               "a saved style shows by its name, and can go");
      snapshot(panel, "style-settings-mine");
      if (remove != nullptr) remove->onClick();
      MP_CHECK(proc.savedStyles().empty() && preset != nullptr && preset->getText() == TRANS("Custom"),
               "Delete style removes it");
    }
    proc.setStyleSetting({});
    mp::ui::applyStyle(StyleParts{}, {});

    {
      juce::AudioDeviceManager devices;
      mp::ui::WizardPanel panel(proc, devices);
      panel.setSize(571, 580);
      auto* next = findButton(panel, TRANS("Next"));
      MP_CHECK(next != nullptr, "the setup has a Next button");
      if (next != nullptr) next->onClick();
      auto* contrast = findButton(panel, TRANS("High contrast"));
      MP_CHECK(contrast != nullptr && contrast->isVisible(), "the second step offers the styles");
      if (contrast != nullptr) {
        // A click's toggle and its handler, run here at once.
        contrast->setToggleState(true, juce::dontSendNotification);
        contrast->onClick();
        MP_CHECK(StyleParts::fromString(proc.styleSetting()).colours == "contrast",
                 "a click chooses the style: " + proc.styleSetting().toStdString());
        MP_CHECK(windowColour() == juce::Colours::black, "and shows it at once");
      }
      if (auto* glossy = findButton(panel, TRANS("Glossy"))) {
        glossy->setToggleState(true, juce::dontSendNotification);
        glossy->onClick();
        const auto now = StyleParts::fromString(proc.styleSetting());
        MP_CHECK(now.buttons == "glossy" && now.colours == "contrast", "a shape changes the buttons alone");
      } else {
        MP_CHECK(false, "the second step offers the shapes");
      }
      // Pictures of the step in a few styles, for the pull request.
      for (const size_t i : {size_t{0}, size_t{4}, size_t{5}, size_t{7}}) {
        if (auto* choice = findButton(panel, presets[i].name)) {
          choice->setToggleState(true, juce::dontSendNotification);
          choice->onClick();
        }
        panel.sendLookAndFeelChange();
        snapshot(panel, juce::String("style-step-") + presets[i].key);
      }
    }
    mp::ui::applyStyle(StyleParts{}, {});

    if (had) global.replaceWithText(before);
    else global.deleteFile();
  }
};
static StylesTest g_styles;

#endif
