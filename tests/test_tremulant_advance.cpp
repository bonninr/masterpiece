// The tremulant moved on a block at once gives what the same frames one at a
// time give, to the bit: the value at the end, the phase, the depth and the
// rate. Engaged from rest, steady, cancelled part way, under a drifting rate
// and depth, at block lengths that do and do not divide the ramps.
#include "MpTest.h"
#include "../src/mp_dsp/Dsp.h"

#include <cstring>
#include <string>

namespace {

using mp::test::Category;

bool same(double a, double b) { return std::memcmp(&a, &b, sizeof a) == 0; }
bool same(float a, float b) { return std::memcmp(&a, &b, sizeof a) == 0; }

class TremulantAdvanceTest final : public mp::test::Test {
public:
  TremulantAdvanceTest() : Test("functional.dsp.tremulant-advance", Category::Functional) {}
  void run() override {
    mp::EngineSwitch full;
    for (const bool drifting : {false, true})
      for (const int block : {1, 7, 256, 1024}) {
        mp::Tremulant t{1, "Trem", 6.0, 5.0, 50.0, 80.0, false, 0};
        if (drifting) {
          t.rateRandom = mp::RandomWalk{true, 44.0, 4.6, 50, 15.0};
          t.depthRandom = mp::RandomWalk{true, 10.0, 4.6, 50, 50.0};
        }
        mp::dsp::TremulantLfo framewise, blockwise;
        framewise.reset(48000.0);
        blockwise.reset(48000.0);
        const std::string what = std::to_string(block) + "-frame blocks" + (drifting ? ", drifting" : "");
        int differ = 0;
        // Two seconds engaged, one cancelled, one engaged again.
        for (int b = 0; b * block < 4 * 48000; ++b) {
          const bool engaged = b * block < 2 * 48000 || b * block >= 3 * 48000;
          if (t.rateRandom.active() || t.depthRandom.active()) {
            framewise.drift(t, block);
            blockwise.drift(t, block);
          }
          float a = framewise.nextSample(t, engaged, full);
          const float s = blockwise.nextSample(t, engaged, full);
          for (int f = 1; f < block; ++f) a = framewise.nextSample(t, engaged, full);
          const float e = block > 1 ? blockwise.advance(t, engaged, full, block - 1) : s;
          if (!same(a, e) || !same(framewise.phase01(), blockwise.phase01()) ||
              !same(framewise.currentDepth(), blockwise.currentDepth()) ||
              !same(framewise.currentRateHz(), blockwise.currentRateHz()))
            ++differ;
        }
        MP_CHECK(differ == 0, what + ": " + std::to_string(differ) + " blocks differ from frame by frame");
      }
    // Bypassed, it answers nothing, as nextSample does.
    mp::EngineSwitch off;
    off.enableTremulant = false;
    mp::dsp::TremulantLfo lfo;
    lfo.reset(48000.0);
    MP_CHECK(lfo.advance(mp::Tremulant{}, true, off, 255) == 0.0f, "a bypassed tremulant answers zero");
  }
};
static TremulantAdvanceTest g_tremulantAdvance;

}  // namespace
