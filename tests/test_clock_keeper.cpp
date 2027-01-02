// The processor's clock kept up while the organ needs it (ClockKeeper.h): when
// it has to go up and when it may rest, against model processors; and the
// threads that keep it up, under Linux.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/ClockKeeper.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <string>
#include <thread>

namespace {

using mp::ClockKeeper;
using mp::ClockRule;

class ClockRuleTest final : public mp::test::Test {
public:
  ClockRuleTest() : Test("unit.engine.clock-rule", mp::test::Category::Functional) {}
  void run() override {
    constexpr int64_t kLook = ClockRule::kLookMs;
    {
      ClockRule r;
      MP_CHECK(!r.look({ClockRule::kHeavyPermille - 1, 3000, 0.2}, 0), "blocks with room: the system's own clock");
      MP_CHECK(!r.look({900, 9000, 0.9}, 100), "a high clock already: nothing to do");
      MP_CHECK(r.look({500, 8000, 0.2}, 200), "heavy blocks at a low clock: up at the first look");
    }
    {
      // A processor that goes up when it is kept busy.
      ClockRule r;
      int64_t t = 0;
      bool up = r.look({700, 8000, 0.2}, t);
      for (int i = 0; i < 300; ++i) up = r.look({200, 6000, 0.9}, t += kLook) && up;
      MP_CHECK(up, "up for as long as many voices sound");
      const int64_t quiet = t;
      while (r.look({30, 500, 0.9}, t += kLook)) {}
      MP_CHECK(t - quiet >= ClockRule::kRestMs && t - quiet <= ClockRule::kRestMs + 2 * kLook,
               "few voices: at rest after " + std::to_string(t - quiet) + " ms");
      MP_CHECK(!r.look({30, 500, 0.2}, t += kLook), "and stays there");
      up = r.look({600, 8000, 0.2}, t += kLook);
      MP_CHECK(up, "the next heavy block: up again at once");
      for (int i = 0; i < 400; ++i) up = r.look({200, i % 80 == 0 ? 7000 : 300, 0.9}, t += kLook) && up;
      MP_CHECK(up, "a chord every eight seconds: up through the quiet bars");
    }
    {
      // One that its own limits hold down: given up soon, and tried again
      // later each time.
      ClockRule r;
      const ClockRule::Look low{900, 8000, 0.2};
      int64_t t = 0, wait = ClockRule::kAgainMs;
      MP_CHECK(r.look(low, t), "a trial");
      for (int n = 0; n < 7; ++n) {
        const int64_t from = t;
        while (r.look(low, t += kLook)) {}
        MP_CHECK(t - from <= ClockRule::kTrialMs + kLook, "given up after " + std::to_string(t - from) + " ms");
        const int64_t off = t;
        while (!r.look(low, t += kLook)) {}
        MP_CHECK(t - off >= wait && t - off <= wait + 2 * kLook,
                 "tried again after " + std::to_string((t - off) / 1000) + " s of " + std::to_string(wait / 1000));
        wait = std::min<int64_t>(2 * wait, 16 * ClockRule::kAgainMs);
      }
      // The power cable is back: the clock goes up, and a later failure counts
      // from the start.
      for (int i = 0; i < 100; ++i) r.look({400, 8000, 0.8}, t += kLook);
      MP_CHECK(r.on(), "up");
      const int64_t hot = t;
      while (r.look({900, 8000, 0.22}, t += kLook)) {}
      MP_CHECK(t - hot >= ClockRule::kRestMs && t - hot <= ClockRule::kRestMs + 2 * kLook,
               "down again, from heat: given up after " + std::to_string(t - hot) + " ms");
      const int64_t off = t;
      while (!r.look(low, t += kLook)) {}
      MP_CHECK(t - off <= ClockRule::kAgainMs + 2 * kLook, "tried again after a minute");
    }
  }
};
static ClockRuleTest g_clockRule;

class ClockKeeperTest final : public mp::test::Test {
public:
  ClockKeeperTest() : Test("functional.audio.clock-keeper", mp::test::Category::Functional) {}
  void run() override {
    using namespace std::chrono_literals;
    const auto within = [](std::chrono::milliseconds most, auto done) {
      for (const auto until = std::chrono::steady_clock::now() + most; std::chrono::steady_clock::now() < until;) {
        if (done()) return true;
        std::this_thread::sleep_for(1ms);
      }
      return done();
    };
    std::atomic<double> clock{0.2};
    std::atomic<int> lines{0};
    ClockKeeper k;
    k.clockForTests = [&] { return clock.load(); };
    k.log = [&](const std::string&) { ++lines; };
    k.block(900, 5000);
    MP_CHECK(!k.on() && !k.keeping(), "off: a heavy block wakes nothing");
    k.setOn(true);
    if (!ClockKeeper::supported()) {
      MP_CHECK(!k.on(), "nothing starts on this system");
      return;
    }
    k.block(200, 5000);
    std::this_thread::sleep_for(30ms);
    MP_CHECK(!k.keeping(), "blocks with room: at rest");

    k.block(900, 5000);
    MP_CHECK(within(20s, [&] { return k.keeping(); }), "a heavy block at a low clock: kept up");
    clock = 0.9;
    bool kept = true;
    for (int i = 0; i < 80; ++i) {
      k.block(200, 5000);
      std::this_thread::sleep_for(10ms);
      kept = kept && k.keeping();
    }
    MP_CHECK(kept, "the clock went up: kept past the trial");
    k.setOn(false);
    MP_CHECK(!k.on() && !k.keeping() && lines == 1, "switched off while it keeps the clock up");

    clock = 0.2;
    k.setOn(true);
    k.block(900, 5000);
    MP_CHECK(within(20s, [&] { return k.keeping(); }), "on again");
    MP_CHECK(within(20s, [&] { return !k.keeping(); }), "the clock stays low: given up");
    // The line follows the change: the keeper may still be writing it.
    const bool three = within(20s, [&] { return lines >= 3; });
    MP_CHECK(three && lines == 3, "a line for the log at each change, " + std::to_string(lines.load()));
    k.setOn(false);

    // Switched on and off while the audio thread plays.
    std::atomic<bool> play{true};
    std::thread audio([&] {
      for (int i = 0; play; ++i) k.block(i % 7 == 0 ? 900 : 100, 5000);
    });
    for (int i = 0; i < 200; ++i) k.setOn(i % 2 == 0);
    play = false;
    audio.join();
    MP_CHECK(!k.on() && !k.keeping(), "a hundred times on and off");
    k.setOn(true);  // and gone with its owner
    k.block(900, 5000);
  }
};
static ClockKeeperTest g_clockKeeper;

}  // namespace

#endif
