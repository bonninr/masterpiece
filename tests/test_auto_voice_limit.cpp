// The voice limit that follows the computer (#1388): down when blocks run
// late, back up a step at a time when the margin returns, never above the
// player's limit nor below a large organ's key; and the polyphony held in
// time, learned on the way.
#include "MpTest.h"
#include "../src/mp_audio/AutoVoiceLimit.h"

#include <string>

namespace {

class AutoVoiceLimitTest final : public mp::test::Test {
public:
  AutoVoiceLimitTest() : Test("unit.engine.auto-voice-limit", mp::test::Category::Functional) {}
  void run() override {
    using L = mp::AutoVoiceLimit;
    L off;
    MP_CHECK(off.onBlock(1500, 900, 1536) == 0, "off: the player's limit, late or not");
    MP_CHECK(off.safeVoices() == 0, "a late block teaches nothing");
    off.onBlock(400, 300, 1536);
    MP_CHECK(off.safeVoices() == 300, "a block in time: 300 voices held");

    L a;
    a.setOn(true);
    MP_CHECK(a.onBlock(500, 400, 1536) == 0, "in time: no limit of its own");
    const int first = a.onBlock(950, 1000, 1536);
    MP_CHECK(first == 850, "a late block with 1000 voices: 850, got " + std::to_string(first));
    MP_CHECK(a.onBlock(950, 1000, 1536) == 850, "held a while before lowering again");
    for (int i = 0; i < L::kHoldBlocks; ++i) a.onBlock(950, 900, 1536);
    MP_CHECK(a.cap() < 850, "still late after the hold: lower, " + std::to_string(a.cap()));
    for (int i = 0; i < 400; ++i) a.onBlock(2000, 2000, 1536);
    MP_CHECK(a.cap() == L::kFloor, "never below the floor: " + std::to_string(a.cap()));
    const int floor = a.cap();
    for (int i = 0; i < L::kCalmBlocks - 1; ++i) a.onBlock(300, 60, 1536);
    MP_CHECK(a.cap() == floor, "not up before a calm second");
    a.onBlock(300, 60, 1536);
    MP_CHECK(a.cap() == floor + 1536 / 20, "a step up after it: " + std::to_string(a.cap()));
    for (int i = 0; i < L::kCalmBlocks / 2; ++i) a.onBlock(700, 60, 1536);
    for (int i = 0; i < L::kCalmBlocks - 1; ++i) a.onBlock(300, 60, 1536);
    MP_CHECK(a.cap() == floor + 1536 / 20, "a block past the low mark starts the calm again");
    for (int i = 0; i < 100 * L::kCalmBlocks; ++i) a.onBlock(300, 60, 1536);
    MP_CHECK(a.cap() == 0, "the margin back for long: the player's limit again");
    a.onBlock(950, 1000, 1536);
    a.setOn(false);
    MP_CHECK(a.cap() == 0 && a.onBlock(950, 1000, 1536) == 0, "turned off: the player's limit at once");
    a.reset();
    MP_CHECK(a.safeVoices() == 0, "a load starts over");
  }
};
static AutoVoiceLimitTest g_autoVoiceLimit;

}  // namespace
