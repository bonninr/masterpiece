// A key pressed and let go inside one audio block still lights on the console:
// the engine marks the stroke until the console has looked once. A fast
// passage's notes are shorter than the console's look.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>
#include <memory>

using mp::test::Category;

namespace {

class PlayedKeysLitTest final : public mp::test::Test {
public:
  PlayedKeysLitTest() : Test("functional.console.short-key-lit", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-short-key-lit");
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
      proc.setRateAndBufferSizeDetails(48000.0, 256);
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      std::vector<mp::Id> keyboards;
      for (const auto& [id, kb] : proc.organModel().keyboards) keyboards.push_back(id);
      MP_CHECK(!keyboards.empty(), "the organ has a keyboard");

      juce::AudioBuffer<float> buf(2, 256);
      juce::MidiBuffer m;
      m.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
      m.addEvent(juce::MidiMessage::noteOff(1, 60), 64);
      proc.processBlock(buf, m);

      mp::Id struckOn = 0;
      for (const auto id : keyboards) {
        MP_CHECK(!proc.keyDownOnKeyboard(id, 60), "the key is up again at the end of the block");
        if (proc.keyStruckOnKeyboard(id, 60)) struckOn = id;
      }
      MP_CHECK(struckOn != 0, "the key reads as struck on its manual");
      MP_CHECK(!proc.keyStruckOnKeyboard(struckOn, 60), "once: the console's look clears the mark");
      MP_CHECK(!proc.keyStruckOnKeyboard(struckOn, 61), "a key never pressed reads as not struck");
      proc.settingsFileFor(odf).deleteFile();
      proc.combinationFileFor(odf).deleteFile();
    }
    root.deleteRecursively();
  }
};
static PlayedKeysLitTest g_playedKeysLit;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
