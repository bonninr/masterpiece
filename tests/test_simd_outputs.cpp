// The vector runs into two outputs, the layout nearly every player has, give
// the same samples to the bit as the same runs into more outputs, whose first
// two channels take the same values. Each vector unit, each resident width,
// mono and stereo samples, at pitch and off it, with and without per-frame
// steps and levels. And the two-output runs of every unit, AVX2 among them
// where the processor has it, the same to the bit as SSE2 and as the scalar
// path frame by frame.
#include "MpTest.h"
#include "../src/mp_sampler/SimdRun.h"
#include "../src/mp_sampler/VoiceEngine.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {

using mp::test::Category;

template <typename T>
std::vector<T> makeFrames(int frames, int channels);

template <>
std::vector<float> makeFrames<float>(int frames, int channels) {
  std::vector<float> v(static_cast<size_t>(frames * channels));
  for (size_t i = 0; i < v.size(); ++i) v[i] = 0.7f * std::sin(0.0137f * static_cast<float>(i) * (1 + i % 3));
  return v;
}

template <>
std::vector<int16_t> makeFrames<int16_t>(int frames, int channels) {
  std::vector<int16_t> v(static_cast<size_t>(frames * channels));
  for (size_t i = 0; i < v.size(); ++i)
    v[i] = static_cast<int16_t>(23000.0 * std::sin(0.0137 * static_cast<double>(i) * (1 + i % 3)));
  return v;
}

template <>
std::vector<mp::Pcm24> makeFrames<mp::Pcm24>(int frames, int channels) {
  // Sixteen bytes of slack: the 24-bit load reads past the last frame.
  std::vector<mp::Pcm24> v(static_cast<size_t>(frames * channels) + 6);
  for (size_t i = 0; i < v.size(); ++i) {
    const auto x = static_cast<int32_t>(6000000.0 * std::sin(0.0137 * static_cast<double>(i) * (1 + i % 3)));
    v[i].b[0] = static_cast<unsigned char>(x & 0xff);
    v[i].b[1] = static_cast<unsigned char>((x >> 8) & 0xff);
    v[i].b[2] = static_cast<unsigned char>((x >> 16) & 0xff);
  }
  return v;
}

template <typename T>
std::string compare(mp::simd::Isa isa, int channels, double ratio, bool perFrame) {
  constexpr int kFrames = 4000;
  constexpr int kRun = 203;  // not a multiple of four or eight: the scalar tail too
  const std::vector<T> data = makeFrames<T>(kFrames, channels);
  std::vector<double> ratios(kRun);
  std::vector<float> envs(kRun);
  for (int j = 0; j < kRun; ++j) {
    ratios[static_cast<size_t>(j)] = ratio * (1.0 + 0.001 * std::sin(0.05 * j));
    envs[static_cast<size_t>(j)] = 0.4f + 0.2f * std::cos(0.03f * static_cast<float>(j));
  }
  std::vector<float> two(2 * 256, 0.01f), three(3 * 256, 0.01f);
  float* outTwo[2] = {two.data(), two.data() + 256};
  float* outThree[3] = {three.data(), three.data() + 256, three.data() + 512};
  double cursor = 10.25;
  double endTwo = 0, endThree = 0;
  for (int pass = 0; pass < 6; ++pass) {
    const int start = 7 + pass * 3;
    if (perFrame) {
      endTwo = mp::simd::renderRunPerFrame(isa, data.data(), channels, cursor, ratios.data(), envs.data(), outTwo,
                                           2, start, kRun);
      endThree = mp::simd::renderRunPerFrame(isa, data.data(), channels, cursor, ratios.data(), envs.data(),
                                             outThree, 3, start, kRun);
    } else {
      endTwo = mp::simd::renderRun(isa, data.data(), channels, cursor, ratio, 0.37f, outTwo, 2, start, kRun);
      endThree = mp::simd::renderRun(isa, data.data(), channels, cursor, ratio, 0.37f, outThree, 3, start, kRun);
    }
    if (std::memcmp(&endTwo, &endThree, sizeof(double)) != 0) return "the cursors part";
    cursor = endTwo;
  }
  for (int c = 0; c < 2; ++c)
    if (std::memcmp(outTwo[c], outThree[c], 256 * sizeof(float)) != 0)
      return "channel " + std::to_string(c) + " differs";
  return {};
}

// Two outputs from one unit, six runs one after another.
template <typename T>
std::vector<float> renderTwo(mp::simd::Isa isa, const std::vector<T>& data, int channels, double ratio,
                             bool perFrame, double* end) {
  constexpr int kRun = 203;
  std::vector<double> ratios(kRun);
  std::vector<float> envs(kRun);
  for (int j = 0; j < kRun; ++j) {
    ratios[static_cast<size_t>(j)] = ratio * (1.0 + 0.001 * std::sin(0.05 * j));
    envs[static_cast<size_t>(j)] = 0.4f + 0.2f * std::cos(0.03f * static_cast<float>(j));
  }
  std::vector<float> two(2 * 256, 0.01f);
  float* outTwo[2] = {two.data(), two.data() + 256};
  double cursor = 10.25;
  for (int pass = 0; pass < 6; ++pass) {
    const int start = 7 + pass * 3;
    cursor = perFrame ? mp::simd::renderRunPerFrame(isa, data.data(), channels, cursor, ratios.data(), envs.data(),
                                                    outTwo, 2, start, kRun)
                      : mp::simd::renderRun(isa, data.data(), channels, cursor, ratio, 0.37f, outTwo, 2, start, kRun);
  }
  *end = cursor;
  return two;
}

// Each unit's two-output run against the scalar path: the same cursor and
// the same samples to the bit.
template <typename T>
std::string acrossUnits(mp::simd::Isa isa, int channels, double ratio, bool perFrame) {
  const std::vector<T> data = makeFrames<T>(4000, channels);
  double endPlain = 0, endUnit = 0;
  const std::vector<float> plain = renderTwo(mp::simd::Isa::None, data, channels, ratio, perFrame, &endPlain);
  const std::vector<float> unit = renderTwo(isa, data, channels, ratio, perFrame, &endUnit);
  if (std::memcmp(&endPlain, &endUnit, sizeof(double)) != 0) return "the cursor differs from the scalar path's";
  if (std::memcmp(plain.data(), unit.data(), plain.size() * sizeof(float)) != 0)
    return "the samples differ from the scalar path's";
  return {};
}

class SimdTwoOutputsTest final : public mp::test::Test {
public:
  SimdTwoOutputsTest() : Test("functional.voice.simd-two-outputs", Category::Functional) {}
  void run() override {
    for (const auto isa : mp::simd::available()) {
      std::printf("        vector unit: %s\n", mp::simd::isaName(isa));
      if (isa == mp::simd::Isa::None) continue;
      for (int channels = 1; channels <= 2; ++channels)
        for (const double ratio : {1.0, 0.99731, 1.4142, 2.5})
          for (const bool perFrame : {false, true}) {
            const std::string what = std::string(mp::simd::isaName(isa)) + " " + std::to_string(channels) +
                                     "ch ratio " + std::to_string(ratio) + (perFrame ? " per frame" : "");
            std::string f = compare<float>(isa, channels, ratio, perFrame);
            MP_CHECK(f.empty(), what + " float: " + f);
            f = compare<int16_t>(isa, channels, ratio, perFrame);
            MP_CHECK(f.empty(), what + " 16-bit: " + f);
            f = compare<mp::Pcm24>(isa, channels, ratio, perFrame);
            MP_CHECK(f.empty(), what + " 24-bit: " + f);
            f = acrossUnits<float>(isa, channels, ratio, perFrame);
            MP_CHECK(f.empty(), what + " float: " + f);
            f = acrossUnits<int16_t>(isa, channels, ratio, perFrame);
            MP_CHECK(f.empty(), what + " 16-bit: " + f);
            f = acrossUnits<mp::Pcm24>(isa, channels, ratio, perFrame);
            MP_CHECK(f.empty(), what + " 24-bit: " + f);
          }
    }
  }
};
static SimdTwoOutputsTest g_simdTwoOutputs;

// A step that moves in a straight line across the run, as under a tremulant:
// every unit against the scalar path, which adds one step after another. The
// same samples and the same cursor to the bit, for one to three outputs.
class SimdSweepTest final : public mp::test::Test {
public:
  SimdSweepTest() : Test("functional.voice.simd-sweep", Category::Functional) {}

  template <typename T>
  static std::string sweep(mp::simd::Isa isa, int channels, int outputs, double cursor, double ratio, double grow) {
    constexpr int kRun = 203;
    static const std::vector<T> data[2] = {makeFrames<T>(1200, 1), makeFrames<T>(1200, 2)};
    float envs[kRun];
    for (int j = 0; j < kRun; ++j) envs[j] = 0.4f + 0.2f * std::cos(0.03f * static_cast<float>(j));
    std::vector<float> a(static_cast<size_t>(outputs) * 256, 0.01f), b = a;
    float *pa[3] = {}, *pb[3] = {};
    for (int c = 0; c < outputs; ++c) {
      pa[c] = a.data() + c * 256;
      pb[c] = b.data() + c * 256;
    }
    const T* const d = data[channels - 1].data();
    const double endScalar =
        mp::simd::renderRunSweep(mp::simd::Isa::None, d, channels, cursor, ratio, grow, envs, pa, outputs, 5, kRun);
    const double endUnit = mp::simd::renderRunSweep(isa, d, channels, cursor, ratio, grow, envs, pb, outputs, 5, kRun);
    if (endScalar != mp::simd::sweepAt(cursor, ratio, grow, kRun)) return "the scalar path ends elsewhere than the sweep";
    if (endUnit != endScalar) return "the cursor differs from the scalar path's";
    if (std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) != 0) return "the samples differ from the scalar path's";
    return {};
  }

  void run() override {
    struct Case {
      double cursor, ratio, grow;
    };
    std::vector<Case> cases;
    const double g = 1.0 / 1048576.0;
    // The step passes the recorded pitch inside a group of eight: from a whole
    // frame the second position stands on the first one's frame, and the
    // eighth is seven frames on all the same.
    for (int at = 0; at < 8; ++at) cases.push_back({20.0 + at, 1.0 - 3.0 * g, g});
    cases.push_back({20.0, 1.0, 0.0});
    cases.push_back({20.25, 1.0, 0.0});
    uint32_t seed = 12345;
    const auto random = [&seed] {
      seed = seed * 1664525u + 1013904223u;
      return static_cast<double>(seed >> 8) / 16777216.0;
    };
    for (const double centre : {1.0, 0.99731, 0.5, 1.4142, 2.5})
      for (int k = 0; k < 60; ++k) {
        const double swing = k % 3 == 0 ? 0.00002 : k % 3 == 1 ? 0.002 : 0.06;
        const double from = centre * (1.0 + swing * (2.0 * random() - 1.0));
        const double to = centre * (1.0 + swing * (2.0 * random() - 1.0));
        cases.push_back({mp::simd::onGrid(k % 4 == 0 ? std::floor(5.0 + 90.0 * random()) : 5.0 + 90.0 * random()),
                         mp::simd::onGrid(from), mp::simd::growOnGrid((to - from) / 203.0)});
      }
    int done = 0;
    for (const auto isa : mp::simd::available())
      for (const Case& c : cases)
        for (int channels = 1; channels <= 2; ++channels)
          for (int outputs = 1; outputs <= 3; ++outputs) {
            const std::string what = std::string(mp::simd::isaName(isa)) + " " + std::to_string(channels) + "ch to " +
                                     std::to_string(outputs) + ", from " + std::to_string(c.cursor) + " at " +
                                     std::to_string(c.ratio) + " growing " + std::to_string(c.grow * 1.0e6) + "e-6: ";
            std::string f = sweep<float>(isa, channels, outputs, c.cursor, c.ratio, c.grow);
            MP_CHECK(f.empty(), what + "float: " + f);
            f = sweep<int16_t>(isa, channels, outputs, c.cursor, c.ratio, c.grow);
            MP_CHECK(f.empty(), what + "16-bit: " + f);
            f = sweep<mp::Pcm24>(isa, channels, outputs, c.cursor, c.ratio, c.grow);
            MP_CHECK(f.empty(), what + "24-bit: " + f);
            done += 3;
          }
    std::printf("        %d sweeps the same to the bit\n", done);
  }
};
static SimdSweepTest g_simdSweep;

// The levels of a voice under a tremulant: every unit gives the bits of the
// plain loop, at every length, down to silence and never under it.
class LevelsTest final : public mp::test::Test {
public:
  LevelsTest() : Test("functional.voice.simd-levels", Category::Functional) {}

  void run() override {
    uint32_t seed = 9;
    const auto random = [&seed] {
      seed = seed * 1664525u + 1013904223u;
      return static_cast<float>(seed >> 8) / 16777216.0f;
    };
    for (int round = 0; round < 4000; ++round) {
      const int n = round % 100, first = static_cast<int>(random() * 900.0f);
      const float base = random(), depth = round % 5 == 0 ? 0.0f : 3.0f * random(), scale = round % 3 == 0 ? 1.0f : random();
      const float phase = 2.0f * random() - 1.0f, step = 0.004f * random() - 0.002f;
      std::vector<float> plain(static_cast<size_t>(n) + 8, 7.0f);
      mp::simd::fillLevels(mp::simd::Isa::None, base, depth, phase, step, first, n, scale, plain.data());
      for (int k = 0; k < n; ++k) {
        const double e = 1.0 + static_cast<double>(depth) * (static_cast<double>(phase) + (first + k) * static_cast<double>(step));
        const double want = static_cast<double>(base) * std::max(0.0, e) * static_cast<double>(scale);
        MP_CHECK(std::fabs(static_cast<double>(plain[static_cast<size_t>(k)]) - want) < 2.0e-6 && plain[static_cast<size_t>(k)] >= 0.0f,
                 "frame " + std::to_string(k) + ": the level is " + std::to_string(plain[static_cast<size_t>(k)]) + ", not " +
                     std::to_string(want));
      }
      for (const auto isa : mp::simd::available()) {
        std::vector<float> got(plain.size(), 7.0f);
        mp::simd::fillLevels(isa, base, depth, phase, step, first, n, scale, got.data());
        MP_CHECK(std::memcmp(got.data(), plain.data(), got.size() * sizeof(float)) == 0,
                 std::string(mp::simd::isaName(isa)) + ", " + std::to_string(n) + " frames: the plain loop's bits");
      }
    }
  }
};
static LevelsTest g_levels;

}  // namespace
