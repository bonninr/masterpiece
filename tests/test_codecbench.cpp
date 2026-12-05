// The codec benchmark's codecs (#1469): the lossless paths come back to the
// bit; each lossy codec meets its expected SNR on a sine and on noise; a
// decode started at a random frame matches the full decode.
#include "MpTest.h"

#ifdef MP_TEST_HAS_CODECBENCH

#include "../tools/codecbench/Codec.h"
#include "../tools/codecbench/RateStage.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace {

using mp::test::Category;

constexpr int kRate = 48000;
constexpr int64_t kFrames = 72000;  // 1.5 s

// A stereo sine at half scale, the channels a phase apart.
std::vector<int32_t> sineSignal() {
  std::vector<int32_t> v(static_cast<size_t>(kFrames) * 2);
  for (int64_t i = 0; i < kFrames; ++i)
    for (int c = 0; c < 2; ++c)
      v[static_cast<size_t>(i * 2 + c)] = static_cast<int32_t>(
          std::lround(0.5 * 8388607.0 * std::sin(2.0 * 3.14159265358979 * 440.0 * static_cast<double>(i) / kRate + 0.7 * c)));
  return v;
}

// White noise at -20 dBFS rms, uniform, both channels independent.
std::vector<int32_t> noiseSignal() {
  std::mt19937 rng(7);
  std::uniform_real_distribution<double> d(-1.0, 1.0);
  std::vector<int32_t> v(static_cast<size_t>(kFrames) * 2);
  for (auto& x : v) x = static_cast<int32_t>(std::lround(0.17 * 8388607.0 * d(rng)));
  return v;
}

// A decaying tone over a decaying noise floor: a release tail.
std::vector<int32_t> tailSignal() {
  std::mt19937 rng(11);
  std::uniform_real_distribution<double> d(-1.0, 1.0);
  std::vector<int32_t> v(static_cast<size_t>(kFrames) * 2);
  for (int64_t i = 0; i < kFrames; ++i) {
    const double t = static_cast<double>(i) / kRate;
    for (int c = 0; c < 2; ++c) {
      const double x = 0.4 * std::exp(-2.0 * t) * std::sin(2.0 * 3.14159265358979 * 220.0 * t + c) +
                       0.05 * std::exp(-1.0 * t) * d(rng);
      v[static_cast<size_t>(i * 2 + c)] = static_cast<int32_t>(std::lround(x * 8388607.0));
    }
  }
  return v;
}

double snrDb(const std::vector<int32_t>& a, const std::vector<int32_t>& b) {
  double s = 0, e = 0;
  for (size_t i = 0; i < a.size(); ++i) {
    const double d = static_cast<double>(a[i]) - static_cast<double>(b[i]);
    s += static_cast<double>(a[i]) * a[i];
    e += d * d;
  }
  return e <= 0 ? 999.0 : 10.0 * std::log10(s / e);
}

double rmsDb(const std::vector<int32_t>& a) {
  double s = 0;
  for (const int32_t x : a) s += static_cast<double>(x) * x;
  return 10.0 * std::log10(s / static_cast<double>(a.size()) + 1e-9);
}

std::vector<int32_t> roundTrip(const cb::Codec& c, const std::vector<int32_t>& in, double q, size_t* bytes = nullptr) {
  const cb::Bytes enc = c.encode(in.data(), kFrames, 2, kRate, q);
  if (bytes) *bytes = enc.size();
  if (enc.empty()) return {};
  return c.decodeAll(enc);
}

class CodecBenchLossless final : public mp::test::Test {
public:
  CodecBenchLossless() : Test("functional.codecbench.lossless-bit-exact", Category::Functional) {}
  void run() override {
    const std::vector<std::vector<int32_t>> signals = {sineSignal(), noiseSignal(), tailSignal()};
    struct Case {
      const char* name;
      double q;
    };
    for (const Case cs : {Case{"none", 0}, Case{"pcm24", 0}, Case{"srice", 0}, Case{"bfp", 24}, Case{"bfp16", 24}, Case{"lowbit", 24}}) {
      const auto c = cb::makeCodec(cs.name);
      MP_CHECK(c != nullptr, std::string("the codec exists: ") + cs.name);
      MP_CHECK(c->lossless(cs.q), std::string("it claims to be lossless: ") + cs.name);
      for (const auto& s : signals) {
        const auto back = roundTrip(*c, s, cs.q);
        MP_CHECK(back == s, std::string("bit-exact: ") + cs.name);
      }
    }
  }
};
static CodecBenchLossless g_lossless;

class CodecBenchSnr final : public mp::test::Test {
public:
  CodecBenchSnr() : Test("functional.codecbench.snr-on-sine-and-noise", Category::Functional) {}
  void run() override {
    const auto sine = sineSignal();
    const auto noise = noiseSignal();
    struct Case {
      const char* name;
      double q, sineDb, noiseDb;
    };
    // Block floating point and low-bit removal: 6 dB a bit, less 12 dB for
    // the block's peak against its rms, the codec's own bound.
    std::vector<Case> cases;
    for (const char* n : {"bfp", "bfp16", "lowbit"})
      for (const double q : {8.0, 12.0}) cases.push_back({n, q, 6.02 * (q - 2) + 4, 6.02 * (q - 2) + 4});
    cases.push_back({"adpcm", 4, 20, 10});
    cases.push_back({"adpcm", 3, 12, 5});
    cases.push_back({"qoa", 0, 30, 12});
    cases.push_back({"wavpack", 4, 20, 10});
    cases.push_back({"wavpack", 3, 12, 5});
    cases.push_back({"pcm16", 0, 85, 80});
    for (const auto& cs : cases) {
      const auto c = cb::makeCodec(cs.name);
      MP_CHECK(c != nullptr, std::string("the codec exists: ") + cs.name);
      const auto a = roundTrip(*c, sine, cs.q);
      MP_CHECK(a.size() == sine.size(), std::string("the sine comes back whole: ") + cs.name);
      const double sa = snrDb(sine, a);
      MP_CHECK(sa >= cs.sineDb, std::string(cs.name) + " " + std::to_string(cs.q) + " on a sine: " +
                                    std::to_string(sa) + " dB, wanted " + std::to_string(cs.sineDb));
      const auto b = roundTrip(*c, noise, cs.q);
      MP_CHECK(b.size() == noise.size(), std::string("the noise comes back whole: ") + cs.name);
      const double sb = snrDb(noise, b);
      MP_CHECK(sb >= cs.noiseDb, std::string(cs.name) + " " + std::to_string(cs.q) + " on noise: " +
                                     std::to_string(sb) + " dB, wanted " + std::to_string(cs.noiseDb));
    }
    // Opus is perceptual: a sine is held to its waveform, noise to its level.
    const auto opus = cb::makeCodec("opus");
    MP_CHECK(opus != nullptr, "opus exists");
    for (const double q : {96.0, 160.0}) {
      const auto a = roundTrip(*opus, sine, q);
      MP_CHECK(a.size() == sine.size(), "the sine comes back whole: opus");
      MP_CHECK(snrDb(sine, a) >= 15.0, "opus holds a sine's waveform: " + std::to_string(snrDb(sine, a)));
      const auto b = roundTrip(*opus, noise, q);
      MP_CHECK(b.size() == noise.size(), "the noise comes back whole: opus");
      MP_CHECK(std::fabs(rmsDb(b) - rmsDb(noise)) < 3.0, "opus keeps noise at its level");
    }
    // More bits, higher SNR, bigger stream.
    const auto bfp = cb::makeCodec("bfp");
    size_t b8 = 0, b12 = 0;
    const auto t = tailSignal();
    const double s8 = snrDb(t, roundTrip(*bfp, t, 8, &b8));
    const double s12 = snrDb(t, roundTrip(*bfp, t, 12, &b12));
    MP_CHECK(s12 > s8 && b12 > b8, "bfp 12 is better and larger than bfp 8");
  }
};
static CodecBenchSnr g_snr;

class CodecBenchRandomStart final : public mp::test::Test {
public:
  CodecBenchRandomStart() : Test("functional.codecbench.block-at-random-start", Category::Functional) {}
  void run() override {
    const auto sig = tailSignal();
    struct Case {
      const char* name;
      double q;
    };
    std::mt19937 rng(5);
    for (const Case cs : {Case{"none", 0}, Case{"srice", 0}, Case{"bfp", 10}, Case{"bfp16", 10}, Case{"lowbit", 10},
                          Case{"adpcm", 4}, Case{"adpcm", 3}, Case{"qoa", 0}, Case{"opus", 128}, Case{"wavpack", 4},
                          Case{"nfloor", 0}, Case{"nfloor-delta", 0}, Case{"nfloor-delta64", -6}, Case{"nfloor-packed", 0}, Case{"nfloor-packed64", -6}, Case{"bfp-ns", 9},
                          Case{"lowbit-ns", 9}, Case{"pcm16", 0}}) {
      const auto c = cb::makeCodec(cs.name);
      MP_CHECK(c != nullptr, std::string("the codec exists: ") + cs.name);
      const cb::Bytes enc = c->encode(sig.data(), kFrames, 2, kRate, cs.q);
      MP_CHECK(!enc.empty(), std::string("it encodes: ") + cs.name);
      const auto full = c->decodeAll(enc);
      MP_CHECK(full.size() == sig.size(), std::string("the whole decode has every frame: ") + cs.name);
      const bool exact = std::string(cs.name) != "opus";
      for (int k = 0; k < 150; ++k) {
        const int64_t start = static_cast<int64_t>(rng() % static_cast<uint64_t>(kFrames - 64));
        std::vector<int32_t> part(64 * 2);
        const int64_t got = c->decodeBlock(enc.data(), enc.size(), start, 64, part.data());
        MP_CHECK(got == 64, std::string("64 frames come back: ") + cs.name);
        const std::vector<int32_t> ref(full.begin() + start * 2, full.begin() + (start + 64) * 2);
        if (exact)
          MP_CHECK(part == ref, std::string("a decode at frame ") + std::to_string(start) + " matches the whole: " + cs.name);
        else
          MP_CHECK(snrDb(ref, part) > 18.0 || rmsDb(ref) < -60.0,
                   "a decode after the 80 ms pre-roll matches the whole to 18 dB: " + std::to_string(snrDb(ref, part)));
      }
    }
  }
};
static CodecBenchRandomStart g_randomStart;


class CodecBenchNoiseFloor final : public mp::test::Test {
public:
  CodecBenchNoiseFloor() : Test("functional.codecbench.noise-floor-and-packing", Category::Functional) {}
  void run() override {
    // A tone over a noise floor: the floor sets how many bits may go.
    const auto sig = tailSignal();
    const auto nf = cb::makeCodec("nfloor");
    const auto packed = cb::makeCodec("nfloor-packed");
    const auto packed64 = cb::makeCodec("nfloor-packed64");
    MP_CHECK(nf && packed && packed64, "the codecs exist");
    size_t bytesHigh = 0, bytesLow = 0;
    const auto high = roundTrip(*nf, sig, 6, &bytesHigh);
    const auto low = roundTrip(*nf, sig, -10, &bytesLow);
    MP_CHECK(high.size() == sig.size() && low.size() == sig.size(), "nfloor returns every frame");
    MP_CHECK(snrDb(sig, high) > snrDb(sig, low), "a larger margin under the floor is closer to the original");
    MP_CHECK(bytesLow < bytesHigh, "a smaller margin takes fewer bytes");
    // Packed has nfloor's bit decision, so it plays the same values.
    for (const double m : {6.0, 0.0, -10.0}) {
      const auto a = roundTrip(*nf, sig, m);
      const auto b = roundTrip(*packed, sig, m);
      const auto c = roundTrip(*packed64, sig, m);
      MP_CHECK(a == b, "nfloor-packed plays what nfloor plays, margin " + std::to_string(m));
      MP_CHECK(a == c, "nfloor-packed64 plays what nfloor plays, margin " + std::to_string(m));
    }
    // Shaped noise: the same bits, the noise moved up the spectrum, so a lower SNR but not by much.
    for (const char* n : {"bfp", "lowbit"}) {
      const auto plain = cb::makeCodec(n);
      const auto shaped = cb::makeCodec(std::string(n) + "-ns");
      MP_CHECK(shaped != nullptr, "the shaped codec exists");
      const auto sine = sineSignal();
      const double a = snrDb(sine, roundTrip(*plain, sine, 10));
      const double b = snrDb(sine, roundTrip(*shaped, sine, 10));
      MP_CHECK(b < a + 1.0 && b > a - 14.0, std::string("shaped ") + n + " SNR " + std::to_string(b) + " against " + std::to_string(a));
    }
  }
};
static CodecBenchNoiseFloor g_noiseFloor;

class CodecBenchRate final : public mp::test::Test {
public:
  CodecBenchRate() : Test("functional.codecbench.rate-stage", Category::Functional) {}
  void run() override {
    const auto sine = sineSignal();
    MP_CHECK(cb::chooseRate(sine.data(), kFrames, 2, 90.0) == 12000, "a 440 Hz sine needs 12 kHz");
    const auto noise = noiseSignal();
    MP_CHECK(cb::chooseRate(noise.data(), kFrames, 2, 90.0) == 48000, "white noise needs 48 kHz");
    for (const int rate : {32000, 24000, 16000, 12000}) {
      int64_t outFrames = 0;
      const auto r = cb::resample(sine.data(), kFrames, 2, rate, outFrames);
      MP_CHECK(outFrames == (kFrames * rate + 47999) / 48000, "the output length follows the rate");
      // The same sine at the new rate, away from the edges.
      double s = 0, e = 0;
      for (int64_t m = 2000; m < outFrames - 2000; ++m)
        for (int c = 0; c < 2; ++c) {
          const double want = 0.5 * 8388607.0 *
                              std::sin(2.0 * 3.14159265358979 * 440.0 * static_cast<double>(m) / rate + 0.7 * c);
          const double got = r[static_cast<size_t>(m * 2 + c)];
          s += want * want;
          e += (want - got) * (want - got);
        }
      MP_CHECK(10.0 * std::log10(s / e) > 80.0, "the resampled sine at " + std::to_string(rate) + " Hz is clean");
    }
  }
};
static CodecBenchRate g_rate;

class CodecBenchDelta final : public mp::test::Test {
public:
  CodecBenchDelta() : Test("functional.codecbench.delta-stereo-and-width", Category::Functional) {}
  void run() override {
    // The same signal in both channels: mid and side coding is exact, the
    // channels come back equal, and the stream is smaller than for two
    // different channels.
    auto sig = tailSignal();
    for (int64_t i = 0; i < kFrames; ++i) sig[static_cast<size_t>(i * 2 + 1)] = sig[static_cast<size_t>(i * 2)];
    const auto diff = tailSignal();
    for (const char* name : {"nfloor-delta", "nfloor-delta64"}) {
      const auto c = cb::makeCodec(name);
      MP_CHECK(c != nullptr, "the codec exists");
      size_t same = 0, other = 0;
      const auto back = roundTrip(*c, sig, 0, &same);
      MP_CHECK(back.size() == sig.size(), "every frame comes back");
      for (int64_t i = 0; i < kFrames; ++i)
        MP_CHECK(back[static_cast<size_t>(i * 2)] == back[static_cast<size_t>(i * 2 + 1)],
                 std::string(name) + ": equal channels stay equal");
      roundTrip(*c, diff, 0, &other);
      MP_CHECK(same < other, std::string(name) + ": equal channels take fewer bytes");
      MP_CHECK(snrDb(sig, back) > 20.0, std::string(name) + ": the tail comes back close");
      // A silent signal is nearly free.
      const std::vector<int32_t> silence(static_cast<size_t>(kFrames) * 2, 0);
      size_t bytes = 0;
      const auto z = roundTrip(*c, silence, 0, &bytes);
      MP_CHECK(z == silence && bytes < 6000, std::string(name) + ": silence is silent and small");
    }
  }
};
static CodecBenchDelta g_delta;
}  // namespace

#endif  // MP_TEST_HAS_CODECBENCH
