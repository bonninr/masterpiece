// Fill between (#1821): a few pipes set, and the rest of the rank follows on
// a smooth curve through them.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/VoicingSelection.h"

#include <cmath>
#include <vector>

namespace {

class VoicingFillTest final : public mp::test::Test {
public:
  VoicingFillTest() : Test("functional.voicing.fill-between", mp::test::Category::Functional) {}
  void run() override {
    std::vector<int> notes;
    for (int n = 36; n <= 96; ++n) notes.push_back(n);
    const auto near = [](float a, float b) { return std::abs(a - b) < 0.001f; };
    // +2 dB at the bottom, 0 at two notes, -3 at the top C.
    const auto v = mp::fillBetween({{36, 2.0f}, {48, 0.0f}, {72, 0.0f}, {84, -3.0f}}, notes);
    MP_CHECK(v.size() == notes.size(), "every pipe has a value: " + std::to_string(v.size()));
    MP_CHECK(near(v.at(36), 2.0f) && near(v.at(48), 0.0f) && near(v.at(84), -3.0f), "the marked pipes keep theirs");
    MP_CHECK(near(v.at(42), 1.0f) && near(v.at(78), -1.5f), "halfway between two is half the way");
    MP_CHECK(near(v.at(60), 0.0f), "level between two equal ones");
    MP_CHECK(near(v.at(96), -3.0f), "past the last, the last one's");
    MP_CHECK(near(v.at(39), 1.7f), "gently away from the first, in tenths: " + std::to_string(v.at(39)));
    // Through a middle point with no corner and no overshoot: always rising,
    // and the step into the point about as large as the step out of it.
    const auto up = mp::fillBetween({{36, 0.0f}, {48, 6.0f}, {60, 24.0f}}, notes);
    bool rises = true;
    for (int n = 37; n <= 60; ++n) rises = rises && up.at(n) >= up.at(n - 1) && up.at(n) <= 24.0f;
    MP_CHECK(rises && near(up.at(48), 6.0f), "rising all the way, through the point");
    const float in = up.at(48) - up.at(47), out = up.at(49) - up.at(48);
    MP_CHECK(std::abs(in - out) < 0.4f, "no corner at it: " + std::to_string(in) + " then " + std::to_string(out));
    // A rank with fewer pipes than the notes marked still follows the curve.
    const auto part = mp::fillBetween({{36, 0.0f}, {60, 12.0f}}, {48, 50});
    MP_CHECK(part.size() == 2 && near(part.at(48), 6.0f) && near(part.at(50), 7.5f), "only its own notes");
    MP_CHECK(near(mp::fillBetween({{60, 1.0f}}, {40, 90}).at(40), 1.0f), "one mark sets them all");
    MP_CHECK(mp::fillBetween({}, notes).empty(), "and none sets nothing");
  }
};
VoicingFillTest g_voicingFill;

}  // namespace

#endif
