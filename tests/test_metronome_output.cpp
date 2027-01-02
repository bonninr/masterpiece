// The metronome on an output pair of its own (#1415): a click only the
// player hears, in headphones, while the organ plays on the speakers. The
// choice is kept in the general settings.
#include "MpTest.h"

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <cmath>

namespace {

constexpr double kRate = 48000.0;
constexpr int kBlock = 512;

// The loudest sample of each output over a second of the metronome alone.
std::vector<float> peaks(mp::MasterpieceProcessor& proc, int outputs) {
  juce::AudioBuffer<float> buffer(outputs, kBlock);
  juce::MidiBuffer none;
  std::vector<float> peak(static_cast<size_t>(outputs), 0.0f);
  for (int block = 0; block < static_cast<int>(kRate) / kBlock; ++block) {
    buffer.clear();
    proc.processBlock(buffer, none);
    for (int ch = 0; ch < outputs; ++ch)
      peak[static_cast<size_t>(ch)] = std::max(peak[static_cast<size_t>(ch)], buffer.getMagnitude(ch, 0, kBlock));
  }
  return peak;
}

}  // namespace

class MetronomeOutputTest final : public mp::test::Test {
public:
  MetronomeOutputTest() : Test("functional.audio.metronome-output", mp::test::Category::Functional) {}

  void run() override {
    const juce::File minimal(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    juce::AudioProcessor::BusesLayout layout;
    layout.outputBuses.add(juce::AudioChannelSet::discreteChannels(4));
    MP_CHECK(proc.setBusesLayout(layout), "the processor takes four outputs");
    proc.prepareToPlay(kRate, kBlock);
    MP_CHECK(proc.loadOrgan(minimal, 0, false).ok, "an organ loads");
    proc.metronome().setTempo(240.0);
    proc.metronome().setLevel(1.0f);
    proc.metronome().setEnabled(true);

    MP_CHECK(proc.metronomePair() == 0, "the metronome starts on the main pair");
    auto p = peaks(proc, 4);
    MP_CHECK(p[0] > 0.01f && p[2] == 0.0f && p[3] == 0.0f, "on the main pair: outputs 1 and 2 click, 3 and 4 are silent");

    proc.setMetronomePair(1);
    p = peaks(proc, 4);
    MP_CHECK(p[2] > 0.01f && p[3] > 0.01f, "on outputs 3-4: they click");
    MP_CHECK(p[0] == 0.0f && p[1] == 0.0f, "and the main pair is silent: " + std::to_string(p[0]));

    // A pair the device does not have: the click stays on the main pair.
    proc.setMetronomePair(5);
    p = peaks(proc, 4);
    MP_CHECK(p[0] > 0.01f, "a pair beyond the device: the main pair clicks");

    // Kept in the general settings.
    const juce::File global = mp::dataFolder().getChildFile("settings.mpglobal");
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();
    proc.setMetronomePair(1);
    proc.rememberMetronome();
    MP_CHECK(global.loadFileAsString().contains("metronomeoutput 1"), "the pair is saved");
    {
      mp::MasterpieceProcessor next;  // the next start
      next.loadGlobalDefaults();
      MP_CHECK(next.metronomePair() == 1, "and read back at the next start");
    }
    if (had) global.replaceWithText(before);
    else global.deleteFile();
    proc.releaseResources();
  }
};
static MetronomeOutputTest g_metronomeOutput;
