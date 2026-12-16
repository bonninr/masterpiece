// A compression level saved with an organ comes back as itself (#1343): the
// sample cache carries the level's number, so an organ saved at a level the
// settings box no longer offers (high, max) keeps its cache and loads without
// rebuilding it. Those levels still decode.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/SampleLibrary.h"

#include <string>

using mp::test::Category;

namespace {

class CompressSettingTest final : public mp::test::Test {
public:
  CompressSettingTest() : Test("functional.load.compress-setting-kept", Category::Functional) {}

  void run() override {
    for (int setting = 1; setting <= 5; ++setting)
      MP_CHECK(mp::compressSetting(mp::levelFromCompressSetting(setting)) == setting,
               "setting " + std::to_string(setting) + " comes back as " +
                   std::to_string(mp::compressSetting(mp::levelFromCompressSetting(setting))));
    // The box shows an organ at high or max as Maximum.
    MP_CHECK(mp::compressPreset(mp::levelFromCompressSetting(3)) == mp::CompressPreset::Maximum, "high shows as Maximum");
    MP_CHECK(mp::compressPreset(mp::levelFromCompressSetting(4)) == mp::CompressPreset::Maximum, "max shows as Maximum");
  }
};
static CompressSettingTest g_compressSetting;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
