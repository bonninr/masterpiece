// The first-run wizard closes when the player chooses an organ from it (#591).
// It stayed open over the console, still saying "No organ loaded yet", while
// the organ loaded behind it.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/Wizard.h"

using mp::test::Category;

namespace {
juce::TextButton* findButton(juce::Component& root, const juce::String& text) {
  for (auto* c : root.getChildren())
    if (auto* b = dynamic_cast<juce::TextButton*>(c); b != nullptr && b->getButtonText() == text)
      return b;
  return nullptr;
}

// Closes the way the dialog the application launches does.
struct HidingDialog final : juce::DialogWindow {
  HidingDialog() : DialogWindow("Welcome", juce::Colours::black, true, false) {}
  void closeButtonPressed() override { setVisible(false); }
};
}  // namespace

class WizardOrganTest final : public mp::test::Test {
public:
  WizardOrganTest() : Test("functional.ui.wizard-closes-on-organ", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    mp::MasterpieceProcessor proc;
    const juce::File global = proc.globalSettingsFile();
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();

    juce::AudioDeviceManager devices;
    mp::ui::WizardPanel panel(proc, devices);
    panel.setSize(mp::ui::WizardPanel::kWidth, mp::ui::WizardPanel::kHeight);
    HidingDialog window;
    window.setContentNonOwned(&panel, true);
    window.setVisible(true);

    int opened = 0, finished = 0;
    panel.onOpenOrgan = [&] {
      ++opened;
      MP_CHECK(!window.isVisible(), "the wizard is closed before the organ chooser opens");
    };
    panel.onFinished = [&] { ++finished; };

    auto* next = findButton(panel, TRANS("Next"));
    MP_CHECK(next != nullptr, "the wizard has a Next button");
    if (next == nullptr) return;
    // Simple or Advanced, style, sound, keyboards, speed or realism, then the organ.
    next->onClick();
    next->onClick();
    next->onClick();
    next->onClick();
    next->onClick();
    auto* choose = findButton(panel, TRANS("Choose an organ..."));
    MP_CHECK(choose != nullptr && choose->isVisible(), "the last step offers an organ");
    if (choose == nullptr) return;
    choose->onClick();

    MP_CHECK(opened == 1, "choosing an organ asks the application to open one");
    MP_CHECK(finished == 1, "choosing an organ finishes the wizard");
    MP_CHECK(!window.isVisible(), "the wizard is closed once an organ is chosen");

    window.clearContentComponent();
    if (had) global.replaceWithText(before);
    else global.deleteFile();
  }
};
static WizardOrganTest g_wizardOrgan;

// Channels set in the wizard play the organ loaded before it opened, from the
// command line, at once: they reached it only at the next start.
class WizardChannelsTest final : public mp::test::Test {
public:
  WizardChannelsTest() : Test("functional.ui.wizard-channels-loaded-organ", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    mp::MasterpieceProcessor proc;
    const juce::File global = proc.globalSettingsFile();
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();
    proc.clearDefaultConsole();

    // A manual and a pedal with their assignment codes, so each has a role.
    const juce::File organ(juce::String(MP_TEST_FIXTURES_DIR) + "/recorder-keyboards.Organ_Hauptwerk_xml");
    proc.prepareToPlay(48000.0, 256);
    const auto loaded = proc.loadOrgan(organ, 0, false);
    MP_CHECK(loaded.ok, "the organ loads: " + loaded.error);
    mp::Id keyboard = 0;
    for (const mp::Id kb : proc.playableKeyboards())
      if (keyboard == 0 && proc.consoleRoleOf(kb) >= 0) keyboard = kb;
    MP_CHECK(keyboard != 0, "the organ has a keyboard with a console role");
    if (!loaded.ok || keyboard == 0) return;
    const int role = proc.consoleRoleOf(keyboard);
    MP_CHECK(role >= 0 && proc.channelAssignments().empty(),
             "no channel plays it before the wizard: role " + std::to_string(role) + ", " +
                 std::to_string(proc.channelAssignments().size()) + " channels");

    {
      juce::AudioDeviceManager devices;
      mp::ui::WizardPanel panel(proc, devices);
      panel.setSize(mp::ui::WizardPanel::kWidth, mp::ui::WizardPanel::kHeight);
      HidingDialog window;
      window.setContentNonOwned(&panel, true);
      window.setVisible(true);
      auto* next = findButton(panel, TRANS("Next"));
      MP_CHECK(next != nullptr, "the wizard has a Next button");
      if (next != nullptr) {
        next->onClick();  // style
        next->onClick();
        next->onClick();
        // The keyboard step: the channel box sets the default as it changes.
        proc.setDefaultConsoleChannel(role, 3);
        next->onClick();
        next->onClick();  // sound realism
        next->onClick();  // Finish
      }
      window.clearContentComponent();
    }

    bool plays = false;
    for (const auto& b : proc.channelAssignments()) plays |= b.keyboardId == keyboard && b.channel == 3;
    MP_CHECK(plays, "channel 3, set in the wizard, plays the loaded organ's keyboard at once");

    proc.settingsFileFor(organ).deleteFile();
    if (had) global.replaceWithText(before);
    else global.deleteFile();
  }
};
static WizardChannelsTest g_wizardChannels;

// Pictures of the sound realism pages for the release post, written to
// MP_SHOTS (a folder) when it is set; a data folder of its own.
#include "../src/mp_ui/TuningPanel.h"
#include "../src/mp_audio/DataFolder.h"
struct RealismShotsProbe final : mp::test::Test {
  RealismShotsProbe() : Test("probe.shots.realism", Category::Functional) {}
  void run() override {
    const char* dir = std::getenv("MP_SHOTS");
    if (dir == nullptr) return;
    const juce::File out(juce::String::fromUTF8(dir));
    out.createDirectory();
    mp::setDataFolder(out.getChildFile("data"));
    juce::MessageManager::getInstance();
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    const auto save = [&](juce::Component& c, const juce::String& name) {
      const juce::Image img = c.createComponentSnapshot(c.getLocalBounds(), true, 2.0f);
      juce::FileOutputStream s(out.getChildFile(name));
      s.setPosition(0);
      s.truncate();
      juce::PNGImageFormat().writeImageToStream(img, s);
    };
    {
      juce::AudioDeviceManager devices;
      mp::ui::WizardPanel panel(proc, devices);
      panel.setSize(mp::ui::WizardPanel::kWidth, mp::ui::WizardPanel::kHeight);
      HidingDialog window;
      window.setContentNonOwned(&panel, true);
      window.setVisible(true);
      if (auto* next = findButton(panel, TRANS("Next")))
        for (int i = 0; i < 4; ++i) next->onClick();
      save(panel, "wizard-sound-realism.png");
      window.clearContentComponent();
    }
    {
      mp::ui::TuningPanel tuning(proc);
      tuning.setSize(720, 560);
      save(tuning, "tuning-sound-realism.png");
    }
    mp::setDataFolder({});
  }
};
static RealismShotsProbe g_realismShots;

#endif  // MP_TEST_HAS_AUDIO
