// The automatic setup beside an organ that loads, and what it sets.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/PerformanceCheckWindow.h"

#include <functional>

namespace {

using mp::test::Category;

juce::Array<juce::File> benchFolders() {
  return juce::File::getSpecialLocation(juce::File::tempDirectory)
      .findChildFiles(juce::File::findDirectories, false, "Masterpiece performance bench*");
}

// The timers run until `done`, for a minute at most.
bool until(const std::function<bool()>& done) {
  for (int i = 0; i < 6000 && !done(); ++i) {
    juce::Thread::sleep(10);
    juce::Timer::callPendingTimersSynchronously();
  }
  return done();
}

class SetupWaitsTest final : public mp::test::Test {
public:
  SetupWaitsTest() : Test("functional.diagnostics.setup-waits-for-load", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const auto foldersBefore = benchFolders();
    mp::test::SmallOrgan organ("mp-setup-waits", 1, 7174);
    mp::MasterpieceProcessor player;
    player.setRateAndBufferSizeDetails(48000.0, 256);
    player.prepareToPlay(48000.0, 256);
    player.setPolyphonyLimit(4096);
    {
      mp::ui::BenchCheck check(player);
      check.smallOrganForTest = true;
      check.start();
      MP_CHECK(until([&] { return check.check() != nullptr; }), "the setup measures");

      // An organ begins to load into the player's engine.
      player.announceLoad();
      MP_CHECK(until([&] { return check.check() == nullptr; }), "nothing is measured beside a load");
      for (int i = 0; i < 40; ++i) {
        juce::Thread::sleep(10);
        juce::Timer::callPendingTimersSynchronously();
      }
      MP_CHECK(check.running() && check.check() == nullptr, "the setup waits");
      MP_CHECK(player.loadOrgan(organ.odf).ok, "the organ is there");
      MP_CHECK(until([&] { return check.check() != nullptr; }), "the setup measures again");

      // Stopped while another one loads: nothing is set.
      player.announceLoad();
      check.stop();
      MP_CHECK(!check.running() && check.bench() == nullptr && !check.changed(), "the setup has ended");
      MP_CHECK(player.polyphonyLimit() == 4096, "the player's limit stays: " + std::to_string(player.polyphonyLimit()));
      MP_CHECK(player.loadOrgan(organ.odf).ok, "that one is there too");

      // Gone in the middle, as at quit.
      check.start();
      MP_CHECK(until([&] { return check.check() != nullptr; }), "a second setup measures");
    }
    for (const auto& f : benchFolders())
      MP_CHECK(foldersBefore.contains(f), "the bench organ's folder went too: " + f.getFullPathName().toStdString());
  }
};
SetupWaitsTest g_setupWaits;

// The effects are not tried by the setup: an organ that plays without them
// still does.
class SetupLeavesEffectsTest final : public mp::test::Test {
public:
  SetupLeavesEffectsTest() : Test("functional.diagnostics.setup-leaves-effects", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    mp::test::SmallOrgan organ("mp-setup-effects", 1, 7175);
    mp::test::Hands p(organ.odf);
    auto sw = p.proc.engineSwitch();
    sw.simpleWavOnly = true;
    p.proc.setEngineSwitch(sw);
    mp::PerfSetup best;
    best.faster = p.proc.fasterEngine();
    best.realtime = p.proc.realtimeThreads();
    best.everyProcessor = p.proc.everyProcessor();
    best.quickSleep = p.proc.quickSleep();
    best.sharing = p.proc.renderSharing();
    best.threads = p.proc.renderThreadsChosen();
    best.prefetch = p.proc.prefetchVoices() == 0 ? 4 : 0;
    best.bypassEffects = false;
    mp::ui::applyPerfSetup(p.proc, best, false);
    MP_CHECK(p.proc.engineSwitch().simpleWavOnly, "the organ plays without effects still");
    MP_CHECK(p.proc.prefetchVoices() == best.prefetch, "the other options are set");
    mp::ui::applyPerfSetup(p.proc, best);
    MP_CHECK(!p.proc.engineSwitch().simpleWavOnly, "the check on the organ itself sets them too");
  }
};
SetupLeavesEffectsTest g_setupLeavesEffects;

}  // namespace

#endif
