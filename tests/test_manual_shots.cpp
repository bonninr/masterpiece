// Pictures of the manual: every settings tab, the organ's own settings, the
// windows of the Window menu and the console, drawn from the real panels and
// written to MP_SHOTS (a folder) when it is set. A data folder of its own;
// the organ is MP_SHOTS_ODF, or none.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_control/Registration.h"
#include "../src/mp_ui/MidiEventDialog.h"
#include "../src/mp_ui/CombinationsWindow.h"
#include "../src/mp_ui/CouplersWindow.h"
#include "../src/mp_ui/LearnInTurnWindow.h"
#include "../src/mp_ui/LoadingDialog.h"
#include "../src/mp_ui/OrganSettings.h"
#include "../src/mp_ui/PerformanceCheckWindow.h"
#include "../src/mp_ui/Settings.h"
#include "../src/mp_ui/Styles.h"
#include "../src/mp_ui/StatisticsWindow.h"
#include "../src/mp_ui/TunerWindow.h"
#include "../src/mp_ui/TuningPanel.h"
#include "../src/mp_ui/Ui.h"
#include "../src/mp_ui/Wizard.h"

#include <cstdio>
#include <cstdlib>

namespace {

// MP_SHOTS_STYLE: "<window>/<buttons>", such as light/brass, or the five
// words of a style's parts, such as "gold modern bevel gold 1".
mp::ui::StyleParts shotsStyle(const char* env) {
  const auto style = juce::String::fromUTF8(env);
  if (style.containsChar(' ')) return mp::ui::StyleParts::fromString(style);
  const auto parts = juce::StringArray::fromTokens(style, "/", "");
  return mp::ui::StyleParts::fromStyles(parts[0], parts.size() > 1 ? parts[1] : juce::String());
}

struct ManualShotsProbe final : mp::test::Test {
  ManualShotsProbe() : Test("probe.shots.manual", mp::test::Category::Functional) {}

  juce::File out_;

  void save(juce::Component& c, const juce::String& name) const {
    // Over the colour of the program's windows: a panel paints no background of its own.
    const juce::Image shot = c.createComponentSnapshot(c.getLocalBounds(), true, 1.0f);
    juce::Image img(juce::Image::RGB, shot.getWidth(), shot.getHeight(), false);
    {
      juce::Graphics g(img);
      g.fillAll(mp::ui::windowBackground());
      g.drawImageAt(shot, 0, 0);
    }
    juce::FileOutputStream s(out_.getChildFile(name));
    s.setPosition(0);
    s.truncate();
    // Photographs of a console as JPEG, a tenth of the PNG's size.
    if (name.endsWithIgnoreCase(".jpg")) {
      juce::JPEGImageFormat jpeg;
      jpeg.setQuality(0.9f);
      jpeg.writeImageToStream(img, s);
      return;
    }
    juce::PNGImageFormat().writeImageToStream(img, s);
  }

  static juce::TextButton* button(juce::Component& root, const juce::String& text) {
    if (auto* b = dynamic_cast<juce::TextButton*>(&root); b != nullptr && b->getButtonText() == text) return b;
    for (auto* child : root.getChildren())
      if (auto* b = button(*child, text)) return b;
    return nullptr;
  }

  void run() override {
    const char* dir = std::getenv("MP_SHOTS");
    if (dir == nullptr) return;
    out_ = juce::File(juce::String::fromUTF8(dir));
    out_.createDirectory();
    mp::setDataFolder(out_.getChildFile("data"));
    juce::MessageManager::getInstance();
    // MP_SHOTS_STYLE: the pictures in that style, else in the standard one.
    const char* styled = std::getenv("MP_SHOTS_STYLE");
    mp::ui::applyStyle(styled != nullptr ? shotsStyle(styled) : mp::ui::StyleParts{}, {});
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      proc.setSimpleMode(false, false);
      // Settings and the setup show the style of the pictures as chosen.
      if (const char* style = std::getenv("MP_SHOTS_STYLE")) proc.setStyleSetting(shotsStyle(style).toString());
      // The standalone program's remote server: its tab shows only with a status.
      proc.remoteStatus = [] { return TRANS("Off"); };
      juce::AudioDeviceManager devices;
      devices.initialiseWithDefaultDevices(0, 2);

      {
        mp::ui::WizardPanel panel(proc, devices);
        panel.setSize(mp::ui::WizardPanel::kWidth, mp::ui::WizardPanel::kHeight);
        auto* next = button(panel, TRANS("Next"));
        // Left at its last step: the setup changes the settings as it ends.
        const juce::StringArray steps{"display-mode", "style", "audio", "midi", "sound", "organ"};
        for (const auto& step : steps) {
          if (step != steps[0]) {
            if (next == nullptr || !next->isVisible() || !next->isEnabled()) break;
            next->onClick();
          }
          save(panel, "wizard-" + step + ".png");
        }
      }

      bool loaded = false;
      mp::MasterpieceProcessor::LoadResult result;
      if (const char* odf = std::getenv("MP_SHOTS_ODF")) {
        const juce::File file(juce::String::fromUTF8(odf));
        {
          mp::ui::LoadingDialog loading(proc, file.getFileNameWithoutExtension());
          loading.setSize(464, 220);
          save(loading, "loading-dialog.png");
        }
        // 16 bits, compressed, two seconds of each sample: the whole organ within
        // this computer's memory.
        const auto storage = proc.sampleStorage();
        proc.setSampleStorage(mp::SampleStorage::Int16);
        proc.setCodeSamples(true);
        // Stated here, so the load keeps them over the organ's stored settings.
        for (const char* key : {"storage", "compress", "preload"}) proc.overrideSetting(key);
        const auto r = proc.loadOrgan(file, 96000);
        MP_CHECK(r.ok, "the organ loads: " + r.error);
        loaded = r.ok;
        result = r;
        // The Loading tab shows the settings of a first start again.
        proc.setSampleStorage(storage);
        proc.setCodeSamples(false);
      }
      if (loaded) {
        const auto style = mp::registrationFromName("plenum");
        for (mp::Id id : mp::chooseRegistration(proc.organModel(), style)) proc.setStopEngaged(id, true);
        // A demo holds most of a plenum in: a few of the stops it plays, drawn too.
        int drawn = 0;
        for (const auto& s : proc.stopList())
          if (s.playable && !s.control && drawn < 8 && (drawn++ % 2) == 0) proc.setStopEngaged(s.stopId, true);
      }

      {
        mp::ui::SettingsWindow settings(proc, &devices);
        settings.setSize(968, 595);
        const std::pair<const char*, const char*> tabs[] = {
            {"General", "general-general"},
            {"Device", "general-audio"},
            {"Outputs", "general-outputs"},
            {"Speaker groups", "general-speaker-groups"},
            {"Output EQ", "general-output-eq"},
            {"Crossovers", "general-crossovers"},
            {"EQ for all organs", "general-eq"},
            {"Performance", "general-performance"},
            {"Keyboards", "general-midi"},
            {"Pedals", "general-pedals"},
            {"Program buttons", "general-program-buttons"},
            {"Combination buttons", "general-combination-buttons"},
            {"Console MIDI", "general-console-midi"},
            {"Console display", "general-display"},
            {"Controllers", "general-controllers"},
            {"Sample loading", "general-sample-loading"},
            {"Remote control", "general-remote"},
            {"Diagnostics", "general-diagnostics"}};
        for (const auto& [tab, name] : tabs) {
          settings.showTab(TRANS(tab));
          save(settings, juce::String(name) + ".png");
        }
      }
      if (loaded) {
        mp::ui::OrganSettingsWindow organ(proc, [] {}, &devices);
        organ.setSize(908, 594);
        const std::pair<const char*, const char*> tabs[] = {
            {"Load", "organ-loading"},
            {"Stops, ranks and perspectives", "organ-stops"},
            {"Levels", "organ-outputs"},
            {"Rank routing", "organ-rank-routing"},
            {"Organ EQ", "organ-equalizer"},
            {"Division EQ", "organ-division-eq"},
            {"Voicing", "organ-voicing"},
            {"Keyboards", "organ-midi"},
            {"Expression pedals", "organ-pedals"},
            {"Stops and controls", "organ-controls"},
            {"Realism", "organ-realism"},
            {"Reverb", "organ-reverb"}};
        for (const auto& [tab, name] : tabs) {
          organ.showTab(TRANS(tab));
          save(organ, juce::String(name) + ".png");
        }
      }
      // The Organ EQ tab with one of the program's presets, MP_SHOTS_EQ_PRESET=<id>.
      if (const char* id = std::getenv("MP_SHOTS_EQ_PRESET"); loaded && id != nullptr && proc.recallVoicingEqPreset(std::atoi(id))) {
        mp::ui::OrganSettingsWindow organ(proc, [] {}, &devices);
        organ.setSize(908, 594);
        organ.showTab(TRANS("Organ EQ"));
        save(organ, "organ-equalizer-preset.png");
      }

      const auto panel = [&](juce::Component& c, int w, int h, const char* name) {
        c.setSize(w, h);
        save(c, name);
      };
      {
        mp::ui::CombinationsPanel c(proc);
        panel(c, 860, c.preferredHeight(860), "combinations.png");
      }
      {
        mp::ui::CouplersPanel c(proc);
        panel(c, 502, 284, "window-couplers.png");
      }
      {
        mp::ui::TunerPanel c(proc);
        panel(c, 502, 400, "window-tuner.png");
      }
      {
        mp::ui::MetronomePanel c(proc);
        panel(c, 502, 400, "window-metronome.png");
      }
      {
        mp::ui::RecorderPanel c(proc);
        panel(c, 420, 420, "recorder.png");
      }
      {
        mp::ui::StatisticsPanel c(proc);
        panel(c, 620, 480, "window-statistics.png");
      }
      {
        mp::ui::PerformanceCheckPanel c(proc);
        panel(c, 620, 560, "window-performance-check.png");
      }
      {
        mp::ui::LearnInTurnPanel c(proc);
        panel(c, 620, 560, "learn-in-turn.png");
      }
      {
        mp::ui::TuningPanel c(proc);
        panel(c, 720, 560, "tuning-panel.jpg");
      }
      if (loaded) {
        // The window applies the saved style: the one chosen for the pictures.
        if (const char* style = std::getenv("MP_SHOTS_STYLE")) proc.setStyleSetting(shotsStyle(style).toString());
        mp::ui::MasterpieceEditor editor(proc);
        editor.setSize(1600, 960);
        // The load's own result where finishLoad shows it in the status line and
        // asks nothing; else as a graphics-only load.
        const auto& s = result.samples;
        const bool plain = !result.incomplete && !result.outOfMemory && s.loaded > 0 && s.failed == 0 &&
                           s.missing == 0 && s.encrypted == 0 && s.otherCompressed == 0 &&
                           (s.licensed == 0 || proc.licenceConfirmed());
        std::printf("shots: samples loaded %d of %d, failed %d missing %d encrypted %d other %d licensed %d, "
                    "incomplete %d memory %d low %d, plain %d\n",
                    static_cast<int>(s.loaded), static_cast<int>(s.wanted), static_cast<int>(s.failed),
                    static_cast<int>(s.missing), static_cast<int>(s.encrypted), static_cast<int>(s.otherCompressed),
                    static_cast<int>(s.licensed), result.incomplete ? 1 : 0, result.outOfMemory ? 1 : 0,
                    result.memoryLow ? 1 : 0, plain ? 1 : 0);
        if (plain)
          editor.organLoadedForTest(result, false);
        else
          editor.organLoadedForTest();
        // The tuning, the frame and the crescendo, as the window's timer writes them.
        editor.tickForTest();
        save(editor, "console-nancy.jpg");
        editor.chooseViewItemForTest(15);
        save(editor, "stop-list.png");
        editor.chooseViewItemForTest(15);
        // Learn on and off with Push button on, over the first stop.
        for (const auto& [id, stop] : proc.organModel().stops) {
          if (stop.controllingSwitchId == 0) continue;
          mp::ui::MidiEventDialog::showLearnOnOff(proc, stop.controllingSwitchId);
          break;
        }
        auto& desktop = juce::Desktop::getInstance();
        for (int i = desktop.getNumComponents(); --i >= 0;)
          if (auto* window = dynamic_cast<juce::DialogWindow*>(desktop.getComponent(i))) {
            for (auto* child : window->getContentComponent()->getChildren())
              if (auto* toggle = dynamic_cast<juce::ToggleButton*>(child); toggle != nullptr && toggle->getButtonText() == TRANS("Push button"))
                toggle->setToggleState(true, juce::sendNotificationSync);
            save(*window->getContentComponent(), "learn-push-button.png");
            delete window;
          }
      }
    }
    mp::setDataFolder({});
    mp::ui::releaseStyle();
  }
};
ManualShotsProbe g_manualShots;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
