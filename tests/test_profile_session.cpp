// The session a profile-guided build is trained on (src/mp_audio/ProfileSession.h).

#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/ProfileSession.h"

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

namespace {

using mp::test::Category;

// The whole session, timed: each pass's load, music and render time, and the
// processor time each second of music took. The training step runs it on
// the compilers that train the libraries; MP_TRAIN_SMALL=1 is the small
// organ of the Raspberry Pi builds.
class TrainSessionTest final : public mp::test::Test {
public:
  TrainSessionTest() : Test("train.session", Category::Perf) {}
  void run() override {
    mp::training::Scale scale;
    if (const char* small = std::getenv("MP_TRAIN_SMALL")) scale.small = std::string(small) == "1";
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-train-session");
    const double start = juce::Time::getMillisecondCounterHiRes();
    double audio = 0.0, render = 0.0;
    const auto passes = mp::training::runSession(root, scale, [&](const mp::training::PassResult& p) {
      std::printf("  %-14s load %6.2f s, music %6.1f s, render %6.2f s (%5.3f s per s), voices %4d, stops %d/%d\n",
                  p.name.c_str(), p.loadSeconds, p.audioSeconds, p.renderSeconds,
                  p.audioSeconds > 0 ? p.renderSeconds / p.audioSeconds : 0.0, p.mostVoices, p.stopsSounding,
                  p.stops);
      std::fflush(stdout);
      audio += p.audioSeconds;
      render += p.renderSeconds;
    });
    std::printf("  session: %.1f s of music, rendered in %.2f s (%.3f s per s), %.1f s in all\n", audio, render,
                audio > 0 ? render / audio : 0.0, (juce::Time::getMillisecondCounterHiRes() - start) / 1000.0);
    root.deleteRecursively();
    for (const auto& p : passes)
      MP_CHECK(p.ok(), p.name + ": " + (p.loaded ? "every stop sounds" : "loads: " + p.error));
  }
};
TrainSessionTest g_trainSession;

// The training organ as a set: it loads, every stop sounds on its own
// manual, and a coupler brings in the other manual's pipes.
class TrainOrganTest final : public mp::test::Test {
public:
  TrainOrganTest() : Test("functional.training.organ", Category::Functional) {}
  void run() override {
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-train-organ");
    const auto odf = mp::training::writeOrgan(root, mp::training::Scale{true});
    auto owned = std::make_unique<mp::MasterpieceProcessor>();
    auto& proc = *owned;
    proc.overrideCacheMode(mp::SampleLibrary::CacheMode::Off);
    proc.setRateAndBufferSizeDetails(48000.0, 256);
    proc.prepareToPlay(48000.0, 256);
    const auto loaded = proc.loadOrgan(odf, 0, false);
    MP_CHECK(loaded.ok, "the training organ loads: " + loaded.error);
    proc.clearChannelAssignments();
    proc.setKeyboardForChannel(1, 701);
    proc.setKeyboardForChannel(2, 702);
    proc.setKeyboardForChannel(3, 703);
    juce::AudioBuffer<float> buf(2, 256);
    auto voicesFor = [&](int channel) {
      juce::MidiBuffer on;
      on.addEvent(juce::MidiMessage::noteOn(channel, 60, 0.8f), 0);
      buf.clear();
      proc.processBlock(buf, on);
      double peak = buf.getMagnitude(0, 256);
      for (int b = 0; b < 4; ++b) {
        juce::MidiBuffer none;
        buf.clear();
        proc.processBlock(buf, none);
        peak = std::max(peak, double(buf.getMagnitude(0, 256)));
      }
      const int voices = proc.voiceStats().activeVoices;
      juce::MidiBuffer off;
      off.addEvent(juce::MidiMessage::noteOff(channel, 60), 0);
      for (int b = 0; b < 200; ++b) {
        buf.clear();
        proc.processBlock(buf, off);
        off.clear();
      }
      return std::make_pair(voices, peak);
    };
    proc.setStopEngaged(900, true);  // Principal 8 on the Great
    const auto great = voicesFor(1);
    MP_CHECK(great.first > 0 && great.second > 0.0, "the Great's principal sounds");
    proc.setStopEngaged(905, true);  // Gedackt 8 on the Swell
    const auto alone = voicesFor(1);
    proc.setSwitchEngaged(1201, true);  // Swell to Great
    const auto coupled = voicesFor(1);
    MP_CHECK(coupled.first > alone.first, "Swell to Great adds the Swell's pipes: " + std::to_string(alone.first) +
                                              " then " + std::to_string(coupled.first));
    proc.setSwitchEngaged(1201, false);
    proc.setStopEngaged(909, true);  // Subbass 16
    MP_CHECK(voicesFor(3).second > 0.0, "the Pedal sounds on its channel");
    proc.releaseResources();
    proc.settingsFileFor(odf).deleteFile();
    root.deleteRecursively();
  }
};
TrainOrganTest g_trainOrgan;

}  // namespace
#endif
