// The performance check (#1422) on a loaded organ: every stop drawn and the
// voice limit that follows the computer off while it plays, the chord on the
// organ's own keys, and at the end the player's registration and settings
// back, every key up, and a report to copy.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_ui/PerformanceCheckWindow.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>
#include <memory>
#include <string>

using mp::test::Category;

namespace {

class PerformanceCheckOrganTest final : public mp::test::Test {
public:
  PerformanceCheckOrganTest() : Test("functional.diagnostics.performance-check", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-performance-check");
    root.deleteRecursively();
    const auto defs = root.getChildFile("OrganDefinitions");
    const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    defs.createDirectory();
    pkg.createDirectory();
    const juce::File odf = defs.getChildFile("minimal.Organ_Hauptwerk_xml");
    juce::File(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml").copyFileTo(odf);
    for (const char* name : {"001-C.wav", "001-C_Trem.wav"}) {
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile(name).createOutputStream());
      juce::StringPairArray meta;
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", "1000");
      meta.set("Loop0End", "47000");
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
      juce::AudioBuffer<float> tone(1, 48000);
      for (int i = 0; i < 48000; ++i)
        tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 130.81 * i / 48000.0)));
      w->writeFromAudioSampleBuffer(tone, 0, 48000);
    }
    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
    const bool autoWas = proc.autoVoiceLimit();
    proc.setAutoVoiceLimit(true);
    const bool fasterWas = proc.fasterEngine();
    MP_CHECK(!proc.stopEngaged(901), "the stop is in before the check");

    juce::AudioBuffer<float> buf(2, 256);
    const auto block = [&] {
      buf.clear();
      juce::MidiBuffer none;
      proc.processBlock(buf, none);
    };

    mp::ui::ProcessorPerfRig rig(proc);
    mp::PerformanceCheck::Timing t;
    t.settleMs = 50;
    t.strikeMs = 30;
    t.levelMs = 100;
    mp::PerformanceCheck check(rig, t);
    int64_t now = 0;
    check.start(now, {mp::PerformanceCheck::Option::Faster, mp::PerformanceCheck::Option::BypassEffects});
    MP_CHECK(rig.keyCount() == 61, "the chord can reach the manual's 61 keys: " + std::to_string(rig.keyCount()));
    MP_CHECK(proc.stopEngaged(901), "the full organ: the stop drawn");
    MP_CHECK(!proc.autoVoiceLimit(), "the voice limit that follows the computer off while it measures");
    int most = 0;
    bool sawOther = false;
    for (int i = 0; i < 20000 && check.running(); ++i) {
      now += 10;
      block();
      check.tick(now);
      most = std::max(most, proc.soundingVoices());
      if (proc.fasterEngine() != fasterWas) sawOther = true;
    }
    MP_CHECK(check.done() && !check.running(), "the check ends");
    MP_CHECK(check.runs().size() >= 3, "your settings and two options measured: " + std::to_string(check.runs().size()));
    MP_CHECK(most > 0, "the chord sounded the organ: " + std::to_string(most) + " voices");
    MP_CHECK(sawOther, "the faster engine turned the other way for its run");
    MP_CHECK(!proc.stopEngaged(901), "the registration back: the stop in again");
    MP_CHECK(proc.autoVoiceLimit(), "the voice limit that follows the computer on again");
    MP_CHECK(proc.fasterEngine() == fasterWas && !proc.engineSwitch().simpleWavOnly, "the player's settings back");
    for (int i = 0; i < 2000 && proc.soundingVoices() > 0; ++i) block();
    MP_CHECK(proc.soundingVoices() == 0, "every key up: silence after the releases");
    const auto report = mp::ui::perfCheckReport(proc, check);
    MP_CHECK(report.contains("Your settings") && report.contains("Bypass all effects on") &&
                 report.contains("Voice limit"),
             "a report to copy:\n" + report.toStdString());

    proc.setAutoVoiceLimit(autoWas);
    proc.releaseResources();
    settings.deleteFile();
    root.deleteRecursively();
  }
};
static PerformanceCheckOrganTest g_performanceCheckOrgan;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
