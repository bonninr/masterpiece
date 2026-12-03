// The status line's highest voice count (#1370): the most voices sounding at
// once since the organ was loaded, kept after the notes end, back to zero
// with Reset or a new load, with the late blocks.

#include "MpTest.h"

#include "../src/mp_audio/MasterpieceProcessor.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <string>

using mp::test::Category;

namespace {

class HighestVoicesTest final : public mp::test::Test {
public:
  HighestVoicesTest() : Test("functional.status.highest-voices", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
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
    for (const int n : {60, 64, 67}) {
      chord.addEvent(juce::MidiMessage::noteOn(1, n, 0.8f), 0);
      off.addEvent(juce::MidiMessage::noteOff(1, n), 0);
    }
    play(8, chord);
    const int held = proc.voiceStats().activeVoices;
    MP_CHECK(held >= 3, "the chord sounds, " + std::to_string(held) + " voices");
    MP_CHECK(proc.highestVoices() >= held, "the highest count holds the chord's, got " +
                                               std::to_string(proc.highestVoices()));
    play(800, off);
    MP_CHECK(proc.voiceStats().activeVoices == 0, "the chord ends");
    MP_CHECK(proc.highestVoices() >= held, "the highest count stays after the notes end, got " +
                                               std::to_string(proc.highestVoices()));

    proc.resetCounters();
    MP_CHECK(proc.highestVoices() == 0, "Reset clears the highest count, got " + std::to_string(proc.highestVoices()));
    MP_CHECK(proc.lateBlocksTotal() == 0, "and the late blocks");

    play(8, chord);
    MP_CHECK(proc.highestVoices() >= 3, "it counts again after a reset");
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads again");
    MP_CHECK(proc.highestVoices() == 0, "a load starts the count again, got " + std::to_string(proc.highestVoices()));
    settings.deleteFile();
  }
};

static HighestVoicesTest g_highestVoices;

} // namespace
