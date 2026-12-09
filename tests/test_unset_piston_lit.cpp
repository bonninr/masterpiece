// A piston pressed with nothing stored lights up (#1532): the player sees the
// press reach it, on the screen or from the console, before anything is set.
// And it cancels what it could set, as a new organ's blank pistons do (#1536).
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
      proc.pressGeneral(3);
      MP_CHECK(pc.litGeneral() == 3, "General 3 lit after its press: " + std::to_string(pc.litGeneral()));
      MP_CHECK(!pc.generalSet(3), "and still holds nothing");
      MP_CHECK(!proc.stopEngaged(901), "General 3, never set, cancels the drawn stop");
      proc.setStopEngaged(901, true);
      proc.pressDivisional(801, 2);
      MP_CHECK(pc.litDivisional(801) == 2, "Divisional 2 lit after its press: " + std::to_string(pc.litDivisional(801)));
      MP_CHECK(pc.litGeneral() == 0, "General 3 dark again");
      MP_CHECK(!proc.stopEngaged(901), "Divisional 2, never set, cancels its division's stop");
      proc.settingsFileFor(odf).deleteFile();
      proc.combinationFileFor(odf).deleteFile();
    }
    root.deleteRecursively();
  }
};
static UnsetPistonLitTest g_unsetPistonLit;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
