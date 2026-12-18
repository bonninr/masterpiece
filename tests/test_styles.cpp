// Window and button styles (#1751): the setting keeps the choice, every
// style makes a look that draws the buttons, and the first-start setup
// offers the styles as a step that applies them at once.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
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
}  // namespace

class StylesTest final : public mp::test::Test {
public:
  StylesTest() : Test("functional.ui.styles", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    const auto windows = mp::ui::windowStyles();
    const auto buttons = mp::ui::buttonStyles();
    MP_CHECK(windows.size() == 8, "eight window styles: " + std::to_string(windows.size()));
    MP_CHECK(buttons.size() == 17, "seventeen button styles: " + std::to_string(buttons.size()));
    MP_CHECK(juce::String(windows.front().key) == "standard" && juce::String(buttons.front().key) == "standard",
             "the current look comes first");

    // Every pair draws a button into an image without a fault, and the high
    // contrast window is black.
    juce::TextButton b("Tutti");
    b.setSize(80, 30);
    for (const auto& w : windows)
      for (const auto& k : buttons) {
        mp::ui::applyStyle(w.key, k.key, {});
        juce::Image img(juce::Image::ARGB, 80, 30, true);
        juce::Graphics g(img);
        b.setToggleState(!b.getToggleState(), juce::dontSendNotification);
        b.paintEntireComponent(g, true);
      }
    mp::ui::applyStyle("contrast", "contrast", {});
    const auto bg = juce::LookAndFeel::getDefaultLookAndFeel().findColour(juce::ResizableWindow::backgroundColourId);
    MP_CHECK(bg == juce::Colours::black, "the high contrast window is black: " + bg.toDisplayString(true).toStdString());
    mp::ui::applyStyle({}, {}, {});

    mp::MasterpieceProcessor proc;
    const juce::File global = proc.globalSettingsFile();
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();

    proc.setStyleSettings("light", "brass");
    {
      mp::MasterpieceProcessor again;
      again.loadGlobalDefaults();
      MP_CHECK(again.windowStyleSetting() == "light" && again.buttonStyleSetting() == "brass",
               "the styles come back at the next start: " + again.windowStyleSetting().toStdString() + ", " +
                   again.buttonStyleSetting().toStdString());
    }
    proc.setStyleSettings("standard", "standard");
    MP_CHECK(proc.windowStyleSetting().isEmpty() && !global.loadFileAsString().contains("windowstyle"),
             "the standard style writes no line");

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
        MP_CHECK(proc.windowStyleSetting() == "contrast", "a click chooses the style: " +
                                                               proc.windowStyleSetting().toStdString());
        const auto now =
            juce::LookAndFeel::getDefaultLookAndFeel().findColour(juce::ResizableWindow::backgroundColourId);
        MP_CHECK(now == juce::Colours::black, "and shows it at once");
      }
      // Pictures of the step in a few styles, for the pull request, when
      // MP_SHOTS names a folder.
      if (const char* dir = std::getenv("MP_SHOTS")) {
        const std::pair<const char*, const char*> looks[] = {
            {"standard", "standard"}, {"contrast", "contrast"}, {"light", "brass"}, {"midnight", "ivory"}};
        for (const auto& [w, k] : looks) {
          for (auto* b : [&] { std::vector<juce::TextButton*> all; collect(panel, all); return all; }()) {
            const auto t = b->getButtonText();
            const bool inWindows = b->getRadioGroupId() == 7101;
            for (const auto& n : inWindows ? windows : buttons)
              if (b->getRadioGroupId() != 0 && t == n.name)
                b->setToggleState(juce::String(n.key) == (inWindows ? w : k), juce::dontSendNotification);
          }
          mp::ui::applyStyle(w, k, {});
          proc.setStyleSettings(w, k);
          panel.sendLookAndFeelChange();
          const auto img = panel.createComponentSnapshot(panel.getLocalBounds(), true, 1.0f);
          juce::File out(juce::String::fromUTF8(dir) + "/style-step-" + w + "-" + k + ".png");
          out.deleteFile();
          juce::FileOutputStream os(out);
          juce::PNGImageFormat().writeImageToStream(img, os);
        }
      }
    }
    mp::ui::applyStyle({}, {}, {});

    if (had) global.replaceWithText(before);
    else global.deleteFile();
  }
};
static StylesTest g_styles;

#endif
