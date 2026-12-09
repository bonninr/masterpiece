// The buffer a first start picks: about 20 ms, from what the device offers.
#include "MpTest.h"
#include "../src/mp_audio/StartBuffer.h"

namespace {

using mp::test::Category;

class StartBufferTest final : public mp::test::Test {
public:
  StartBufferTest() : Test("functional.audio.start-buffer", Category::Functional) {}
  void run() override {
    const juce::Array<int> powers{64, 128, 256, 512, 1024, 2048};
    MP_CHECK(mp::safeStartBuffer(powers, 48000.0) == 1024, "48 kHz: 1024 frames, 21 ms");
    MP_CHECK(mp::safeStartBuffer(powers, 44100.0) == 1024, "44.1 kHz: 1024 frames, 23 ms");
    MP_CHECK(mp::safeStartBuffer(powers, 96000.0) == 2048, "96 kHz: 2048 frames, 21 ms");
    const juce::Array<int> any{480, 960, 1920};
    MP_CHECK(mp::safeStartBuffer(any, 48000.0) == 960, "a size of exactly 20 ms is taken");
    const juce::Array<int> small{64, 128, 256};
    MP_CHECK(mp::safeStartBuffer(small, 48000.0) == 256, "with none that large, the largest");
    MP_CHECK(mp::safeStartBuffer({}, 48000.0) == 0, "no sizes listed: the device's own");
    MP_CHECK(mp::safeStartBuffer(powers, 0.0) == 0, "no rate known: the device's own");
  }
};

StartBufferTest startBufferTest;

}  // namespace
