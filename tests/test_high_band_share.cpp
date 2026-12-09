// Masterpiece tests -- the share of a sample's energy above a split (#1592).
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO
#include "../src/mp_audio/HighBandShare.h"

#include <cmath>
#include <random>
#include <vector>

using mp::test::Category;

namespace {

constexpr double kRate = 48000.0;
constexpr double kSplit = 0.225 * kRate;

std::vector<float> tones(int channels, int frames, double hzLow, double ampLow, double hzHigh, double ampHigh) {
  std::vector<float> v(static_cast<size_t>(frames) * channels);
  for (int f = 0; f < frames; ++f)
    for (int c = 0; c < channels; ++c)
      v[static_cast<size_t>(f) * channels + c] = static_cast<float>(
          ampLow * std::sin(2.0 * 3.14159265358979323846 * hzLow * f / kRate) +
          ampHigh * std::sin(2.0 * 3.14159265358979323846 * hzHigh * f / kRate));
  return v;
}

class HighBandShareTest : public mp::test::Test {
public:
  HighBandShareTest() : Test("functional.samples.high-band-share", Category::Functional) {}
  void run() override {
    constexpr int frames = 96000;
    for (int channels = 1; channels <= 2; ++channels) {
      const auto low = tones(channels, frames, 100.0, 0.5, 100.0, 0.0);
      const double lowDb = mp::highBandShare(low.data(), channels, frames, kRate, kSplit);
      MP_CHECK(lowDb < -100.0, "a 100 Hz sine holds nothing above the split: " + std::to_string(lowDb));

      const auto high = tones(channels, frames, 15000.0, 0.0, 15000.0, 0.5);
      const double highDb = mp::highBandShare(high.data(), channels, frames, kRate, kSplit);
      MP_CHECK(highDb > -0.5 && highDb <= 0.01, "a 15 kHz sine is all above the split: " + std::to_string(highDb));

      const auto mix = tones(channels, frames, 100.0, 0.5, 15000.0, 0.0005);
      const double mixDb = mp::highBandShare(mix.data(), channels, frames, kRate, kSplit);
      MP_CHECK(std::abs(mixDb + 60.0) < 2.0, "a 15 kHz tone 60 dB down reads about -60 dB: " + std::to_string(mixDb));

      std::mt19937 gen(7);
      std::normal_distribution<float> dist(0.0f, 0.2f);
      std::vector<float> noise(static_cast<size_t>(frames) * channels);
      for (float& x : noise) x = dist(gen);
      const double noiseDb = mp::highBandShare(noise.data(), channels, frames, kRate, kSplit);
      MP_CHECK(noiseDb > -4.0 && noiseDb < -2.0, "white noise reads about -2.6 dB: " + std::to_string(noiseDb));

      const std::vector<float> silence(static_cast<size_t>(frames) * channels, 0.0f);
      MP_CHECK(mp::highBandShare(silence.data(), channels, frames, kRate, kSplit) == -200.0,
               "silence reads -200 dB");
    }
  }
};
static HighBandShareTest g_highBandShare;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
