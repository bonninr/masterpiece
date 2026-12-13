// Several mixer outputs with next to nothing to play: the audio thread
// finishes them itself. It used to wake a render thread for each output in
// every block, also with nothing playing, and wait for it: on a busy computer
// the block came late.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_sampler/VoiceEngine.h"

#include <array>
#include <atomic>
#include <thread>

using mp::test::Category;

namespace {

class IdleOutputsTest final : public mp::test::Test {
public:
  IdleOutputsTest() : Test("functional.audio.idle-outputs", Category::Functional) {}

  struct Tasks {
    std::array<std::atomic<int>, 8> done{};
    std::atomic<int> elsewhere{0};
    std::thread::id caller = std::this_thread::get_id();
    static void run(void* ctx, int k) {
      auto& t = *static_cast<Tasks*>(ctx);
      t.done[static_cast<size_t>(k)].fetch_add(1);
      if (std::this_thread::get_id() != t.caller) t.elsewhere.fetch_add(1);
    }
    bool eachOnce() const {
      for (const auto& d : done)
        if (d.load() != 1) return false;
      return true;
    }
  };

  void run() override {
    {
      mp::VoiceEngine engine;
      engine.prepare(48000.0, 64, 2, 256);
      engine.setRenderThreads(4);
      Tasks here;
      engine.runTasks(8, &Tasks::run, &here, false);
      MP_CHECK(here.eachOnce() && here.elsewhere.load() == 0, "a small job: every task once, on the calling thread");
      MP_CHECK(engine.sharedTaskRuns() == 0, "and no worker is woken");
      Tasks shared;
      engine.runTasks(8, &Tasks::run, &shared);
      MP_CHECK(shared.eachOnce() && engine.sharedTaskRuns() == 1, "a shared job: every task once, workers woken");
      MP_CHECK(!engine.enoughVoicesToShare(), "an engine with no voices has nothing to share");
    }

    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    juce::AudioProcessor::BusesLayout layout;
    layout.outputBuses.add(juce::AudioChannelSet::discreteChannels(8));
    MP_CHECK(proc.setBusesLayout(layout), "eight channels");
    proc.setRenderThreadsChosen(4);
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
    proc.setPairCount(4);
    MP_CHECK(proc.voiceEngine().renderThreads() == 4, "four render threads");
    juce::AudioBuffer<float> buffer(8, 256);
    juce::MidiBuffer none;
    for (int block = 0; block < 50; ++block) {
      buffer.clear();
      proc.processBlock(buffer, none);
    }
    MP_CHECK(proc.voiceEngine().sharedTaskRuns() == 0,
             "four outputs with nothing playing wake no render thread, got " +
                 std::to_string(proc.voiceEngine().sharedTaskRuns()));
    proc.releaseResources();
  }
};
static IdleOutputsTest g_idleOutputs;

}  // namespace

#endif
