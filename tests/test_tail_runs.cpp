// What a tail at the recorded pitch is played with (TailRun): packed groups and
// plain samples added straight into a sum. Every number that goes in is the one
// unpacking, scaling and adding it by itself gives, to the bit, with the code
// of every processor this machine can stand for; and bytes that are no groups
// are refused before anything is added.
#include "MpTest.h"

#ifdef MP_TEST_HAS_SAMPLER

#include "../src/mp_sampler/AdaptivePack.h"
#include "../src/mp_sampler/SimdRun.h"
#include "../src/mp_sampler/SplitRice.h"
#include "../src/mp_sampler/VoiceEngine.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace {

using mp::test::Category;

// sum + value * level in two roundings, whatever the compiler would make of it.
float added(float sum, float value, float level) {
  volatile float part = value * level;
  return sum + part;
}

// The packed kernel's own sum: ARM's processors do both in one instruction, with one rounding.
float addedPacked(float sum, float value, float level) {
#if defined(__aarch64__) || defined(_M_ARM64)
  return std::fma(value, level, sum);
#else
  return added(sum, value, level);
#endif
}

std::vector<float> anySum(size_t count, std::mt19937& random) {
  std::vector<float> v(count);
  for (float& x : v) x = (static_cast<float>(random() % 2001) - 1000.0f) * 0.001f;
  return v;
}

bool sameBits(const std::vector<float>& a, const std::vector<float>& b) {
  return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

class AdaptiveAddTest final : public mp::test::Test {
public:
  AdaptiveAddTest() : Test("functional.codec.adaptive-add", Category::Functional) {}

  void run() override {
    std::vector<mp::AdaptiveCode> codes = {mp::AdaptiveCode::Plain};
    if (mp::splitRiceVectorKernels()) codes.push_back(mp::AdaptiveCode::Vector);
    if (mp::splitRiceAvx2Kernels()) codes.push_back(mp::AdaptiveCode::Avx2);
    bool orders[mp::kAdaptiveOrder + 1] = {};
    int widest = 0;
    std::mt19937 random(11);
    for (const int bits : {16, 24})
      for (const int channels : {1, 2})
        for (int kind = 0; kind < 6; ++kind) {
          const Packed p = packed(bits, channels, kind, random);
          for (size_t g = 0; g + 1 < p.at.size(); ++g) {
            orders[p.bytes[p.at[g]]] = true;
            for (int r = 1; r <= 4; ++r) widest = std::max(widest, int{p.bytes[p.at[g] + static_cast<size_t>(r)]});
          }
          for (const mp::AdaptiveCode code : codes) checkAdds(p, code, random);
          checkReach(p, kind >= 1 && kind <= 3);
        }
    for (const bool seen : orders) MP_CHECK(seen, "groups of every order were among them");
    MP_CHECK(widest == 25, "and the widest runs");
    checkRefusals(codes, random);
  }

private:
  static constexpr int kGroups = 40;
  struct Packed {
    std::string what;
    int channels = 1;
    std::vector<int32_t> values;  // kAdaptiveOrder frames of nothing first
    std::vector<uint8_t> bytes;
    std::vector<size_t> at;       // of each group, and of the end
    size_t end() const { return at.back(); }
    size_t each() const { return static_cast<size_t>(mp::kAdaptiveFrames * channels); }
    const int32_t* group(size_t g) const {
      return values.data() + static_cast<size_t>(mp::kAdaptiveOrder * channels) + g * each();
    }
  };

  // 0 nothing, 1 a quiet tone, 2 a loud one that rises from the lowest pipe's
  // pitch to the highest's, 3 noise as loud as it goes, 4 a slow swell with
  // steps in it, 5 all of them in turn.
  static Packed packed(int bits, int channels, int kind, std::mt19937& random) {
    Packed p;
    p.channels = channels;
    p.what = std::to_string(bits) + " bits, " + std::to_string(channels) + (channels == 1 ? " channel, " : " channels, ") +
             "sound " + std::to_string(kind);
    const double top = bits == 16 ? 32767.0 : 8388607.0;
    const int frames = kGroups * mp::kAdaptiveFrames;
    p.values.assign(static_cast<size_t>((frames + mp::kAdaptiveOrder) * channels), 0);
    for (int i = 0; i < frames; ++i)
      for (int c = 0; c < channels; ++c) {
        const int k = kind < 5 ? kind : (i / 700) % 5;
        double x = 0.0;
        if (k == 1) x = 0.0008 * std::sin(0.021 * i + c);
        else if (k == 2) x = 0.9 * std::sin(0.0021 * 2000.0 * (std::exp(i / 2000.0) - 1.0) + 0.7 * c);
        else if (k == 3) x = (static_cast<double>(random() % 65537) / 32768.0) - 1.0;
        else if (k == 4) x = 0.4 * std::sin(0.0002 * i) + ((i / 97) % 3 == 0 ? 0.3 : -0.2);
        p.values[static_cast<size_t>((i + mp::kAdaptiveOrder) * channels + c)] =
            static_cast<int32_t>(std::lround(std::clamp(x, -1.0, 1.0) * top));
      }
    for (size_t g = 0; g < static_cast<size_t>(kGroups); ++g) {
      p.at.push_back(p.bytes.size());
      mp::adaptivePack(p.group(g), channels, p.bytes);
    }
    p.at.push_back(p.bytes.size());
    p.bytes.resize(p.bytes.size() + mp::kAdaptiveTail, 0xEE);
    return p;
  }

  static void checkAdds(const Packed& p, mp::AdaptiveCode code, std::mt19937& random) {
    bool same = true, next = true;
    for (int round = 0; round < 60; ++round) {
      const int count = 1 + static_cast<int>(random() % static_cast<unsigned>(mp::kAdaptiveMostGroups));
      const size_t g = random() % static_cast<unsigned>(kGroups - count + 1);
      const float level = 1.0f / 8388608.0f * static_cast<float>(1 + random() % 999) * 0.01f;
      const size_t values = p.each() * static_cast<size_t>(count);
      // Eight numbers past the end that have to stay as they are.
      std::vector<float> sum = anySum(values + 8, random), want = sum;
      for (size_t i = 0; i < values; ++i) want[i] = addedPacked(want[i], static_cast<float>(p.group(g)[i]), level);
      const uint8_t* const to = mp::adaptiveAdd(p.bytes.data() + p.at[g], p.bytes.data() + p.end(), count, p.channels,
                                                level, sum.data(), code);
      next = next && to == p.bytes.data() + p.at[g + static_cast<size_t>(count)];
      same = same && sameBits(sum, want);
    }
    const std::string label = p.what + ", code " + std::to_string(static_cast<int>(code));
    bool held = true;
    for (int round = 0; round < 30; ++round) {
      const int count = 1 + static_cast<int>(random() % 5u);
      const size_t g = random() % static_cast<unsigned>(kGroups - count + 1);
      const auto frames = static_cast<size_t>(count * mp::kAdaptiveFrames);
      // The two channels in one place, some frames apart, and eight frames that stay.
      std::vector<float> room = anySum(2 * frames + 24, random), want = room;
      const size_t right = frames + 13;
      for (size_t i = 0; i < frames; ++i) {
        want[i] = static_cast<float>(p.group(g)[i * static_cast<size_t>(p.channels)]);
        if (p.channels == 2) want[right + i] = static_cast<float>(p.group(g)[2 * i + 1]);
      }
      const uint8_t* starts[5] = {};
      const uint8_t* const to = mp::adaptiveHold(p.bytes.data() + p.at[g], p.bytes.data() + p.end(), count, p.channels,
                                                 room.data(), room.data() + right, starts, code);
      held = held && sameBits(room, want) && to == p.bytes.data() + p.at[g + static_cast<size_t>(count)];
      for (int k = 0; k < count; ++k) held = held && starts[k] == p.bytes.data() + p.at[g + static_cast<size_t>(k)];
    }
    MP_CHECK(held, label + ": held as floats, a channel each");
    MP_CHECK(same, label + ": every number is the one adding it alone gives");
    MP_CHECK(next, label + ": and the next group begins where it says");
  }

  // What the heads say a stretch reaches is reached in it, the frames just
  // before it among them; and of a sound that goes on they say at least an
  // eighth.
  static void checkReach(const Packed& p, bool goesOn) {
    bool reached = true;
    for (size_t g = 0; g < static_cast<size_t>(kGroups); ++g)
      for (int count = 1; count <= 4 && g + static_cast<size_t>(count) <= static_cast<size_t>(kGroups); ++count) {
        const int32_t said = mp::adaptiveReaches(p.bytes.data() + p.at[g], count, p.channels);
        int32_t most = 0;
        const int32_t* const from = p.group(g) - mp::kAdaptiveOrder * p.channels;
        const size_t values = p.each() * static_cast<size_t>(count) + static_cast<size_t>(mp::kAdaptiveOrder * p.channels);
        for (size_t i = 0; i < values; ++i) most = std::max(most, std::abs(from[i]));
        reached = reached && said <= most && (!goesOn || said * 8 > most);
      }
    MP_CHECK(reached, p.what + ": the level the heads give is one it reaches");
  }

  static void checkRefusals(const std::vector<mp::AdaptiveCode>& codes, std::mt19937& random) {
    const Packed p = packed(24, 2, 2, random);
    const std::vector<float> before = anySum(4 * p.each(), random);
    const auto refused = [&](std::vector<uint8_t> bytes, size_t end, int count, int channels, mp::AdaptiveCode code) {
      std::vector<float> sum = before;
      bytes.resize(std::max(bytes.size(), end + mp::kAdaptiveTail), 0);
      const uint8_t* const to = mp::adaptiveAdd(bytes.data(), bytes.data() + end, count, channels, 1.0f, sum.data(), code);
      return to == nullptr && sameBits(sum, before);
    };
    for (const mp::AdaptiveCode code : codes) {
      const std::string label = "code " + std::to_string(static_cast<int>(code));
      MP_CHECK(refused(p.bytes, p.at[3] - 1, 3, 2, code), label + ": groups that end past the bytes");
      MP_CHECK(refused(p.bytes, 3, 1, 2, code), label + ": bytes too few for a head");
      MP_CHECK(refused(p.bytes, 0, 1, 2, code), label + ": no bytes");
      std::vector<uint8_t> bad = p.bytes;
      bad[p.at[1]] = mp::kAdaptiveOrder + 1;
      MP_CHECK(refused(bad, p.end(), 2, 2, code), label + ": an order there is none of");
      bad = p.bytes;
      bad[p.at[1] + 2] = 26;
      MP_CHECK(refused(bad, p.end(), 2, 2, code), label + ": a run wider than any");
      MP_CHECK(refused(p.bytes, p.end(), 0, 2, code) && refused(p.bytes, p.end(), mp::kAdaptiveMostGroups + 1, 2, code) &&
                   refused(p.bytes, p.end(), 1, 3, code),
               label + ": counts and channels out of range");
    }
  }
};
static AdaptiveAddTest g_adaptiveAdd;

// The same of samples as they are stored without packing.
class AddPlainTest final : public mp::test::Test {
public:
  AddPlainTest() : Test("functional.voice.add-plain", Category::Functional) {}

  void run() override {
    constexpr size_t kValues = 1500;
    std::mt19937 random(4);
    std::vector<int32_t> counts(kValues);
    for (size_t i = 0; i < kValues; ++i)
      counts[i] = i % 97 == 0 ? 0x7FFFFF : i % 89 == 0 ? -0x800000 : static_cast<int32_t>(random() % 0x1000000) - 0x800000;
    std::vector<float> floats(kValues);
    std::vector<int16_t> sixteen(kValues);
    std::vector<mp::Pcm24> wide(kValues);
    std::vector<mp::Pcm20> twenty(mp::pcm20Bytes(kValues));
    for (size_t i = 0; i < kValues; ++i) {
      floats[i] = static_cast<float>(counts[i]) / 8388608.0f;
      sixteen[i] = static_cast<int16_t>(counts[i] >> 8);
      std::memcpy(&wide[i], &counts[i], 3);
      mp::pcm20Put(twenty.data(), i, counts[i] >> 4);
    }
    std::vector<mp::simd::Isa> units = mp::simd::available();
    units.push_back(mp::simd::Isa::None);
    for (const mp::simd::Isa isa : units) {
      const std::string unit = std::string(mp::simd::isaName(isa)) + ", ";
      check(isa, unit + "floats", floats.data(), [&](size_t i) { return floats[i]; }, random);
      check(isa, unit + "16 bits", sixteen.data(), [&](size_t i) { return static_cast<float>(sixteen[i]); }, random);
      check(isa, unit + "20 bits", twenty.data(), [&](size_t i) { return static_cast<float>(counts[i] >> 4); }, random);
      check(isa, unit + "24 bits", wide.data(), [&](size_t i) { return static_cast<float>(counts[i]); }, random);
    }
  }

private:
  template <class T, class Value>
  static void check(mp::simd::Isa isa, const std::string& what, const T* data, Value value, std::mt19937& random) {
    bool same = true;
    for (int round = 0; round < 400; ++round) {
      const size_t first = random() % 40, count = round < 40 ? static_cast<size_t>(round) : random() % 1400;
      const float level = 0.0001f * static_cast<float>(1 + random() % 9999);
      std::vector<float> sum = anySum(count + 8, random), want = sum;
      for (size_t i = 0; i < count; ++i) want[i] = added(want[i], value(first + i), level);
      mp::simd::addPlain(isa, data, static_cast<int64_t>(first), static_cast<int>(count), level, sum.data());
      same = same && sameBits(sum, want);
    }
    MP_CHECK(same, what + ": every number is the one adding it alone gives");
  }
};
static AddPlainTest g_addPlain;

// A tail between the recorded pitches (addShifted): the code of every
// processor gives what the plain code gives, with four taps the formula in
// doubles too, and writes only what it was asked for. The eight taps
// themselves: test_eight_taps.cpp.
class AddShiftedTest final : public mp::test::Test {
public:
  AddShiftedTest() : Test("functional.voice.add-shifted", Category::Functional) {}

  void run() override {
    constexpr double kOne = 4294967296.0;  // a frame, as a position counts it
    constexpr int kFrames = 4200;
    std::vector<float> x[2];
    for (int c = 0; c < 2; ++c) {
      x[c].resize(static_cast<size_t>(kFrames) + 1);  // one before the first, which it reads
      for (int i = 0; i < kFrames; ++i)
        x[c][static_cast<size_t>(i) + 1] = static_cast<float>(0.6 * std::sin(0.13 * i + c) + 0.001 * (i * 7919 % 101));
    }
    const float* const from[2] = {x[0].data() + 1, x[1].data() + 1};
    const auto four = [&](int c, uint64_t at) {
      const float* const f = from[c] + (at >> 32) + mp::simd::kShiftBefore;
      const double t = static_cast<double>(at & 0xFFFFFFFFu) / kOne;
      const double a = f[-1], b = f[0], d = f[1], e = f[2];
      return b + 0.5 * t * (d - a + t * (2.0 * a - 5.0 * b + 4.0 * d - e + t * (3.0 * (b - d) + e - a)));
    };
    for (const mp::simd::Isa isa : mp::simd::available())
      for (const mp::simd::Taps taps : {mp::simd::Taps::Four, mp::simd::Taps::Eight})
        for (const int channels : {1, 2}) {
          double apart = 0.0, off = 0.0;
          bool kept = true, whole = true;
          for (const double ratio : {0.26, 0.51, 0.94, 0.9998, 1.0, 1.0002, 1.03, 1.1224, 1.26, 1.5, 1.98, 2.3, 3.7})
            for (const double start : {0.0, 0.0001, 0.5, 0.9999, 11.73})
              for (const int count : {1, 7, 8, 9, 255, 256, 1000}) {
                // Where the engine keeps them.
                const auto at = static_cast<uint64_t>(mp::simd::onGrid(start) * kOne);
                const auto step = static_cast<uint64_t>(mp::simd::onGrid(ratio) * kOne);
                std::vector<float> plain[2], sum[2];
                float *toPlain[2], *to[2];
                for (int c = 0; c < 2; ++c) {
                  plain[c].assign(static_cast<size_t>(count) + 1, 0.25f);
                  sum[c] = plain[c];
                  toPlain[c] = plain[c].data();
                  to[c] = sum[c].data();
                }
                mp::simd::addShifted(mp::simd::Isa::None, from, channels, at, step, count, 0.5f, toPlain, taps);
                mp::simd::addShifted(isa, from, channels, at, step, count, 0.5f, to, taps);
                // Cut anywhere, each part from its own whole frame: the same to the bit.
                const int cut = count / 3;
                const uint64_t mid = at + step * static_cast<uint64_t>(cut);
                std::vector<float> parts[2];
                float *head[2], *tail[2];
                const float* later[2];
                for (int c = 0; c < 2; ++c) {
                  parts[c].assign(static_cast<size_t>(count) + 1, 0.25f);
                  head[c] = parts[c].data();
                  tail[c] = head[c] + cut;
                  later[c] = from[c] + (mid >> 32);
                }
                mp::simd::addShifted(isa, from, channels, at, step, cut, 0.5f, head, taps);
                mp::simd::addShifted(isa, later, channels, mid & 0xFFFFFFFFu, step, count - cut, 0.5f, tail, taps);
                for (int c = 0; c < 2; ++c) whole = whole && sameBits(parts[c], sum[c]);
                for (int c = 0; c < 2; ++c) {
                  kept = kept && sum[c][static_cast<size_t>(count)] == 0.25f;
                  for (int i = 0; i < count; ++i) {
                    const auto n = static_cast<size_t>(i);
                    if (c >= channels) {
                      kept = kept && sum[c][n] == 0.25f;
                      continue;
                    }
                    const uint64_t pos = at + step * static_cast<uint64_t>(i);
                    apart = std::max(apart, std::abs(static_cast<double>(sum[c][n]) - plain[c][n]));
                    if (taps == mp::simd::Taps::Four)
                      off = std::max(off, std::abs(sum[c][n] - (0.25 + 0.5 * four(c, pos))));
                  }
                }
              }
          const std::string what = "code " + std::to_string(static_cast<int>(isa)) + ", " +
                                   (taps == mp::simd::Taps::Four ? "four" : "eight") + " taps, " +
                                   std::to_string(channels) + " channels";
#if defined(__arm__) || defined(_M_ARM64)
          // A 32-bit ARM's vector unit takes the smallest numbers as nothing.
          MP_CHECK(apart < 1.0e-6, what + ": as the plain code, apart " + std::to_string(apart * 1e6) + " millionths");
#else
          MP_CHECK(apart == 0.0, what + ": as the plain code to the bit, apart " + std::to_string(apart * 1e6) + " millionths");
#endif
          MP_CHECK(off < 1.0e-6, what + ": as the formula, apart " + std::to_string(off * 1e6) + " millionths");
          MP_CHECK(kept, what + ": nothing else is written");
          MP_CHECK(whole, what + ": a run cut in two gives the run in one, to the bit");
        }
  }
};
static AddShiftedTest g_addShifted;

}  // namespace

#endif  // MP_TEST_HAS_SAMPLER
