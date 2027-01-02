// A piston pressed with nothing stored lights up (#1532): the player sees the
// press reach it, on the screen or from the console, before anything is set.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>
#include <memory>

using mp::test::Category;

namespace {

class UnsetPistonLitTest final : public mp::test::Test {
public:
  UnsetPistonLitTest() : Test("functional.combinations.unset-piston-lit", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-unset-piston-lit");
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
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
      juce::AudioBuffer<float> tone(1, 4800);
      for (int i = 0; i < 4800; ++i)
        tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 130.81 * i / 48000.0)));
      w->writeFromAudioSampleBuffer(tone, 0, 4800);
    }
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      const auto& pc = proc.playerCombinations();
      MP_CHECK(!pc.generalSet(3), "General 3 holds nothing");
      proc.setStopEngaged(901, true);
      // General 1 holds the drawn stop and is the active piston.
      proc.setCaptureMode(true);
      proc.pressGeneral(1);
      proc.setCaptureMode(false);
      proc.pressGeneral(1);
      MP_CHECK(pc.litGeneral() == 1, "General 1 lit as the active piston");
      proc.pressGeneral(3);
      MP_CHECK(pc.litGeneral() == 3, "General 3 lit after its press: " + std::to_string(pc.litGeneral()));
      MP_CHECK(!pc.generalSet(3), "and still holds nothing");
      MP_CHECK(proc.stopEngaged(901), "General 3, never set, leaves the drawn stop (#1692)");
      // Lit a quarter of a second only: the active piston lights again (#1692).
      {
        juce::AudioBuffer<float> block(2, 256);
        juce::MidiBuffer midi;
        for (int i = 0; i < 60; ++i) {
          block.clear();
          proc.processBlock(block, midi);
        }
      }
      MP_CHECK(pc.litGeneral() == 1, "General 1 lit again after the empty press: " + std::to_string(pc.litGeneral()));
      // A set piston pressed during the flash stays lit after it.
      proc.setCaptureMode(true);
      proc.pressGeneral(2);
      proc.setCaptureMode(false);
      proc.pressGeneral(1);
      proc.pressGeneral(3);
      proc.pressGeneral(2);
      {
        juce::AudioBuffer<float> block(2, 256);
        juce::MidiBuffer midi;
        for (int i = 0; i < 60; ++i) {
          block.clear();
          proc.processBlock(block, midi);
        }
      }
      MP_CHECK(pc.litGeneral() == 2, "General 2, pressed during the flash, stays lit: " + std::to_string(pc.litGeneral()));
      proc.pressDivisional(801, 2);
      MP_CHECK(pc.litDivisional(801) == 2, "Divisional 2 lit after its press: " + std::to_string(pc.litDivisional(801)));
      MP_CHECK(pc.litGeneral() == 0, "General 3 dark again");
      MP_CHECK(proc.stopEngaged(901), "Divisional 2, never set, leaves its division's stop");
      MP_CHECK(proc.stepperNext() && proc.stopEngaged(901), "and so does a sequencer step never set");
      // With the setting on, each cancels what it could set (#1536).
      const juce::File global = proc.globalSettingsFile();
      const bool hadGlobal = global.existsAsFile();
      const juce::String keptGlobal = hadGlobal ? global.loadFileAsString() : juce::String();
      MP_CHECK(!proc.emptyCombinationsClear(), "the setting is off by default");
      proc.setEmptyCombinationsClear(true);
      MP_CHECK(global.loadFileAsString().contains("emptycombinationsclear 1"), "and is kept with the program's settings");
      proc.pressGeneral(3);
      MP_CHECK(!proc.stopEngaged(901) && pc.litGeneral() == 3 && !pc.generalSet(3), "on, General 3 cancels the stop");
      proc.setStopEngaged(901, true);
      proc.pressDivisional(801, 2);
      MP_CHECK(!proc.stopEngaged(901) && pc.litDivisional(801) == 2, "Divisional 2 cancels its division's stop");
      proc.setStopEngaged(901, true);
      MP_CHECK(proc.stepperNext() && !proc.stopEngaged(901), "and a sequencer step the organ's");
      proc.setEmptyCombinationsClear(false);
      MP_CHECK(!global.loadFileAsString().contains("emptycombinationsclear"), "off again, it leaves no line");
      if (hadGlobal) global.replaceWithText(keptGlobal);
      else global.deleteFile();
      proc.settingsFileFor(odf).deleteFile();
      proc.combinationFileFor(odf).deleteFile();
    }
    root.deleteRecursively();
  }
};
static UnsetPistonLitTest g_unsetPistonLit;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
