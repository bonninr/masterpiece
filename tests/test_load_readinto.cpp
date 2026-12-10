// Storing samples at load (#1570): the counts a sample file holds reach the
// stored buffer unchanged, the rounding helper agrees with roundf on every
// half and its neighbours, and a load of a 24-bit file reports its speed.
#include "MpTest.h"

#include "../src/mp_audio/BakeResampler.h"
#include "../src/mp_audio/SampleRound.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#ifdef MP_TEST_HAS_AUDIO
#include "../src/mp_audio/SampleLibrary.h"
#include "../src/mp_core/LoadProgress.h"

#include <chrono>
#include <memory>
#endif

using mp::test::Category;

namespace {

// What the program did before: roundf, then the clamp, 0 for a value that is not finite.
int32_t referenceCounts(float x, int32_t lo, int32_t hi) {
  const float r = std::round(x);
  return static_cast<int32_t>(std::isfinite(r) ? std::clamp(r, static_cast<float>(lo), static_cast<float>(hi)) : 0.0f);
}

} // namespace

class RoundIdentityTest final : public mp::test::Test {
public:
  RoundIdentityTest() : Test("functional.samples.round-identity", Category::Functional) {}

  static void expectSame(float x, int32_t lo, int32_t hi, long& checked) {
    const int32_t want = referenceCounts(x, lo, hi);
    const int32_t got = mp::roundToCounts(x, lo, hi);
    ++checked;
    MP_CHECK(got == want, "roundToCounts(" + std::to_string(x) + ", " + std::to_string(lo) + ", " +
                              std::to_string(hi) + ") is " + std::to_string(got) + ", roundf gives " +
                              std::to_string(want));
  }

  void run() override {
    constexpr float inf = std::numeric_limits<float>::infinity();
    long checked = 0;
    struct Range {
      int32_t lo, hi;
    };
    for (const Range r : {Range{-8388608, 8388607}, Range{-524288, 524287}, Range{-32767, 32767}}) {
      for (int64_t k = r.lo; k <= r.hi; k += 1021) {
        const float c = static_cast<float>(k);
        for (const float x : {c, c - 0.5f, c + 0.5f})
          for (const float y : {x, std::nextafter(x, -inf), std::nextafter(x, inf)}) expectSame(y, r.lo, r.hi, checked);
      }
      // The ends, and past them.
      for (const int64_t k : {static_cast<int64_t>(r.lo), static_cast<int64_t>(r.hi)}) {
        const float c = static_cast<float>(k);
        for (const float x : {c, c - 1.0f, c + 1.0f, c - 0.5f, c + 0.5f, c - 1.5f, c + 1.5f})
          for (const float y : {x, std::nextafter(x, -inf), std::nextafter(x, inf)}) expectSame(y, r.lo, r.hi, checked);
      }
      // Small values around zero and the float just under a half.
      for (const float x : {0.0f, -0.0f, 0.25f, -0.25f, 0.49999997f, -0.49999997f, 0.5f, -0.5f, 0.50000006f,
                            -0.50000006f, 1.5f, -1.5f, 2.5f, -2.5f, 1.0e-30f, -1.0e-30f})
        expectSame(x, r.lo, r.hi, checked);
      // Far outside, and not a number.
      for (const float x : {1.0e9f, -1.0e9f, 3.0e38f, -3.0e38f, inf, -inf, std::numeric_limits<float>::quiet_NaN(),
                            std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest()})
        expectSame(x, r.lo, r.hi, checked);
    }
    MP_CHECK(checked > 100000, "the sweep covered the range");
  }
};
static RoundIdentityTest g_roundIdentity;

// The retune filter: the vector sums of a machine that has them return the
// bits of the plain loop, at the ratios a set takes (a rate change, a few
// cents, a half tone), over a signal that fills the range.
class ResampleIdentityTest final : public mp::test::Test {
public:
  ResampleIdentityTest() : Test("functional.samples.resample-identity", Category::Functional) {}

  void run() override {
    constexpr int kFrames = 20000;
    std::vector<float> in(kFrames);
    uint32_t s = 12345;
    for (int i = 0; i < kFrames; ++i) {
      s = s * 1664525u + 1013904223u;
      in[static_cast<size_t>(i)] = static_cast<float>(static_cast<int32_t>(s)) / 2147483648.0f;
    }
    for (const double step : {1.0, 0.9189, 1.0293, 1.4983, 0.6674, 1.0907}) {
      const mp::BakeResampler resampler(step);
      int64_t outFrames = 0;
      const auto knots = mp::BakeResampler::knots(kFrames, step, {1000, 15000}, outFrames);
      std::vector<float> fast(static_cast<size_t>(outFrames)), plain(static_cast<size_t>(outFrames));
      resampler.process(in.data(), kFrames, knots, fast.data());
      resampler.process(in.data(), kFrames, knots, plain.data(), false);
      MP_CHECK(std::memcmp(fast.data(), plain.data(), fast.size() * sizeof(float)) == 0,
               "step " + std::to_string(step) + ": the vector sums return the bits of the plain loop");
    }
  }
};
static ResampleIdentityTest g_resampleIdentity;

#ifdef MP_TEST_HAS_AUDIO

namespace {

// A stereo file of whole counts. Frame 0 to 3 hold the extremes, the rest a
// ramp over the full range in both directions and a second, faster ramp.
std::vector<int32_t> countsFor(int bits, int frames, int channel) {
  const int64_t lo = -(int64_t{1} << (bits - 1));
  const int64_t hi = (int64_t{1} << (bits - 1)) - 1;
  const int64_t span = hi - lo + 1;
  std::vector<int32_t> v(static_cast<size_t>(frames));
  for (int i = 0; i < frames; ++i) {
    int64_t x;
    if (i == 0) x = lo;
    else if (i == 1) x = hi;
    else if (i == 2) x = 0;
    else if (i == 3) x = channel == 0 ? -1 : 1;
    else if (channel == 0) x = lo + (static_cast<int64_t>(i) * (span / frames + 1)) % span;
    else x = hi - (static_cast<int64_t>(i) * 4099 + 17) % span;
    v[static_cast<size_t>(i)] = static_cast<int32_t>(std::clamp(x, lo, hi));
  }
  return v;
}

bool writeCountsWav(const juce::File& f, int bits, const std::vector<std::vector<int32_t>>& channels) {
  f.getParentDirectory().createDirectory();
  f.deleteFile();
  juce::WavAudioFormat wav;
  std::unique_ptr<juce::FileOutputStream> os(f.createOutputStream());
  if (os == nullptr) return false;
  std::unique_ptr<juce::AudioFormatWriter> w(
      wav.createWriterFor(os.get(), 48000.0, static_cast<unsigned>(channels.size()), bits, juce::StringPairArray(), 0));
  if (w == nullptr) return false;
  os.release();
  const int frames = static_cast<int>(channels[0].size());
  std::vector<std::vector<int32_t>> left(channels.size());
  std::vector<const int*> ptrs;
  for (size_t c = 0; c < channels.size(); ++c) {
    left[c].resize(channels[c].size());
    for (size_t i = 0; i < channels[c].size(); ++i) left[c][i] = static_cast<int32_t>(static_cast<uint32_t>(channels[c][i]) << (32 - bits));
    ptrs.push_back(left[c].data());
  }
  return w->write(ptrs.data(), frames);
}

// What the file holds, as the float the reader makes of a count and the
// program scaled it before this change: count, times 2^-31, times the full scale.
float readerFloat(int32_t count, int bits) {
  const int32_t left = static_cast<int32_t>(static_cast<uint32_t>(count) << (32 - bits));
  return static_cast<float>(left) * (1.0f / static_cast<float>(0x7fffffff));
}

struct Loaded {
  std::unique_ptr<mp::SampleLibrary> lib;
  const mp::SampleBuffer* buf = nullptr;
};

Loaded loadOne(const juce::File& root, const std::string& name, mp::SampleStorage storage) {
  mp::OrganModel model;
  mp::SampleRef ref;
  ref.sampleId = 1;
  ref.fileName = name;
  model.samples[1] = ref;
  Loaded l;
  l.lib = std::make_unique<mp::SampleLibrary>();
  l.lib->setLoadThreads(1);
  l.lib->setStorage(storage);
  mp::LoadProgress progress;
  progress.resetBudget(0);
  l.lib->loadAll(model, root.getFullPathName().toStdString(), 0, mp::LoopSelection::Longest, &progress);
  l.buf = l.lib->provider()(1);
  return l;
}

} // namespace

class LoadIdentityTest final : public mp::test::Test {
public:
  LoadIdentityTest() : Test("functional.samples.load-identity", Category::Functional) {}

  // The stored value of sample i of channel c, as a fraction of full scale.
  static double stored(const mp::SampleBuffer& b, size_t i) {
    if (!b.pcm24.empty()) return static_cast<double>(static_cast<float>(b.pcm24[i])) * static_cast<double>(b.pcmScale);
    if (!b.pcm16.empty()) return static_cast<double>(b.pcm16[i]) * static_cast<double>(b.pcmScale);
    if (!b.pcm20.empty()) return static_cast<double>(mp::pcm20At(b.pcm20.data(), i)) * static_cast<double>(b.pcmScale);
    return static_cast<double>(b.frames[i]);
  }

  void run() override {
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_load_identity");
    root.deleteRecursively();
    root.createDirectory();
    constexpr int kFrames = 30011;
    for (const int bits : {24, 16}) {
      std::vector<std::vector<int32_t>> ch = {countsFor(bits, kFrames, 0), countsFor(bits, kFrames, 1)};
      const std::string name = "counts" + std::to_string(bits) + ".wav";
      MP_CHECK(writeCountsWav(root.getChildFile(name), bits, ch), "the file is written");
      const double full = static_cast<double>(int64_t{1} << (bits - 1));

      // Held at the width of the file's counts: each stored count is the file's.
      for (const mp::SampleStorage storage : {mp::SampleStorage::Int24, mp::SampleStorage::Int20}) {
        if (storage == mp::SampleStorage::Int20 && bits == 24) continue;
        const Loaded l = loadOne(root, name, storage);
        MP_CHECK(l.buf != nullptr && l.buf->numFrames == kFrames && l.buf->numChannels == 2, "the file is loaded");
        int mismatches = 0;
        for (int i = 0; i < kFrames; ++i)
          for (int c = 0; c < 2; ++c) {
            const int32_t file = ch[static_cast<size_t>(c)][static_cast<size_t>(i)];
            // The formula of the load before this change.
            const float f = readerFloat(file, bits) * (bits == 24 ? 8388608.0f : 32768.0f);
            const int32_t before = referenceCounts(f, bits == 24 ? -8388608 : -32768, bits == 24 ? 8388607 : 32767);
            const double got = stored(*l.buf, static_cast<size_t>(i) * 2 + static_cast<size_t>(c));
            if (before != file || got != static_cast<double>(file) / full) ++mismatches;
          }
        MP_CHECK(mismatches == 0, std::to_string(bits) + "-bit file: every stored count is the file's (" +
                                      std::to_string(mismatches) + " differ)");
      }

      // The widths that scale to the file's peak or hold floats: the formula of the load before this change.
      for (const mp::SampleStorage storage : {mp::SampleStorage::Int16, mp::SampleStorage::Float32}) {
        const Loaded l = loadOne(root, name, storage);
        MP_CHECK(l.buf != nullptr && l.buf->numFrames == kFrames, "the file is loaded");
        float peak = 0.0f;
        std::vector<float> fl;
        for (int i = 0; i < kFrames; ++i)
          for (int c = 0; c < 2; ++c) {
            const float f = readerFloat(ch[static_cast<size_t>(c)][static_cast<size_t>(i)], bits);
            fl.push_back(f);
            peak = std::max(peak, std::fabs(f));
          }
        constexpr float kFull = 32767.0f;
        const float toCounts = peak > 0.0f ? kFull / peak : 0.0f;
        int mismatches = 0;
        for (size_t i = 0; i < fl.size(); ++i) {
          if (storage == mp::SampleStorage::Int16) {
            const int32_t before = referenceCounts(fl[i] * toCounts, -32767, 32767);
            if (static_cast<int32_t>(l.buf->pcm16[i]) != before) ++mismatches;
          } else if (l.buf->frames[i] != fl[i]) {
            ++mismatches;
          }
        }
        MP_CHECK(mismatches == 0, std::to_string(bits) + "-bit file, " +
                                      (storage == mp::SampleStorage::Int16 ? "16-bit" : "float") +
                                      " storage: the samples equal the earlier formula (" +
                                      std::to_string(mismatches) + " differ)");
      }
    }
    root.deleteRecursively();
  }
};
static LoadIdentityTest g_loadIdentity;

class LoadReadIntoPerfTest final : public mp::test::Test {
public:
  LoadReadIntoPerfTest() : Test("perf.samples.load-readinto", Category::Perf) {}

  void run() override {
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_load_readinto");
    root.deleteRecursively();
    root.createDirectory();
    constexpr int kFrames = 480000;
    std::vector<std::vector<int32_t>> ch = {countsFor(24, kFrames, 0), countsFor(24, kFrames, 1)};
    MP_CHECK(writeCountsWav(root.getChildFile("big.wav"), 24, ch), "the file is written");
    constexpr int kLoads = 200;
    const auto begin = std::chrono::steady_clock::now();
    for (int i = 0; i < kLoads; ++i) {
      const Loaded l = loadOne(root, "big.wav", mp::SampleStorage::Int24);
      MP_CHECK(l.buf != nullptr && l.buf->numFrames == kFrames, "the file is loaded");
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
    const double megabytes = static_cast<double>(kLoads) * kFrames * 2 * 3 / 1.0e6;
    std::printf("    %d loads of a %.1f MB 24-bit stereo file: %.2f s, %.0f MB/s\n", kLoads,
                static_cast<double>(kFrames) * 2 * 3 / 1.0e6, seconds, megabytes / seconds);
    root.deleteRecursively();
  }
};
static LoadReadIntoPerfTest g_loadReadIntoPerf;

#endif // MP_TEST_HAS_AUDIO
