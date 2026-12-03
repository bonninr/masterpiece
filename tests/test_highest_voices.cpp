// The status line's highest voice count (#1370): the most voices sounding at
// once since the organ was loaded, kept after the notes end, back to zero
// with Reset or a new load, with the late blocks.

#include "MpTest.h"

#include "../src/mp_audio/MasterpieceProcessor.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <memory>
#include <string>

using mp::test::Category;

namespace {

class HighestVoicesTest final : public mp::test::Test {
public:
  HighestVoicesTest() : Test("functional.status.highest-voices", Category::Functional) {}
  void run() override {
    // The minimal organ with its sample written: a looped tone.
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-highest-voices");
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
    proc.setStopEngaged(901, true);

    juce::AudioBuffer<float> buf(2, 256);
    const auto play = [&](int blocks, juce::MidiBuffer first = {}) {
      for (int b = 0; b < blocks; ++b) {
        buf.clear();
        juce::MidiBuffer m;
        if (b == 0) m = first;
        proc.processBlock(buf, m);
      }
    };
    MP_CHECK(proc.highestVoices() == 0, "none before a note, got " + std::to_string(proc.highestVoices()));

    juce::MidiBuffer chord, off;
    // The fixture's one pipe, on note 36.
    chord.addEvent(juce::MidiMessage::noteOn(1, 36, 0.8f), 0);
    off.addEvent(juce::MidiMessage::noteOff(1, 36), 0);
    play(8, chord);
    const int held = proc.voiceStats().activeVoices;
    MP_CHECK(held >= 1, "the note sounds, " + std::to_string(held) + " voices");
    MP_CHECK(proc.highestVoices() >= held, "the highest count holds the note's, got " +
                                               std::to_string(proc.highestVoices()));
    play(800, off);
    MP_CHECK(proc.voiceStats().activeVoices == 0, "the note ends");
    MP_CHECK(proc.highestVoices() >= held, "the highest count stays after the notes end, got " +
                                               std::to_string(proc.highestVoices()));

    proc.resetCounters();
    MP_CHECK(proc.highestVoices() == 0, "Reset clears the highest count, got " + std::to_string(proc.highestVoices()));
    MP_CHECK(proc.lateBlocksTotal() == 0, "and the late blocks");

    play(8, chord);
    MP_CHECK(proc.highestVoices() >= 1, "it counts again after a reset");
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads again");
    MP_CHECK(proc.highestVoices() == 0, "a load starts the count again, got " + std::to_string(proc.highestVoices()));
    settings.deleteFile();
    root.deleteRecursively();
  }
};

static HighestVoicesTest g_highestVoices;

} // namespace
