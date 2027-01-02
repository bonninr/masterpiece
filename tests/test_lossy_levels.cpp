// The lossy levels of the sample compression (#1477).
//
// What is checked here: None codes as lossless compression always has;
// Light and Max add noise under each block's floor less their margin, Light
// removing fewer bits than Max; a loop's seam takes one shift on both sides;
// every decoder path shifts back what the encoder shifted down; the sample
// cache keeps the lossy level and is written again when it changes; a
// 24-bit set with a -80 dB noise floor shrinks by at least 1.5x at Light.
#include "MpTest.h"

#ifdef MP_TEST_HAS_SAMPLER

#include "../src/mp_sampler/NoiseFloor.h"
#include "../src/mp_sampler/SplitRice.h"
#include "../src/mp_sampler/VoiceEngine.h"
#ifdef MP_TEST_HAS_AUDIO
#include "../src/mp_audio/SampleLibrary.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using mp::test::Category;

namespace {

constexpr double kRate = 48000.0;
constexpr double kFull = 8388607.0;

// A pipe-like tone at -6 dB with three partials over white noise of
// `noiseDb` (rms, against full scale); with `louderFrom`, the noise rises by
// `louderDb` from that frame on. The channels differ.
std::vector<int32_t> noisyTone(int frames, int channels, double noiseDb, uint32_t seed,
                               int louderFrom = -1, double louderDb = 0.0) {
  std::vector<int32_t> out(static_cast<size_t>(frames) * static_cast<size_t>(channels));
  uint32_t state = seed;
  const auto uniform = [&state] {
    state = state * 1664525u + 1013904223u;
    return (static_cast<double>(state >> 8) + 0.5) / 16777216.0;
  };
  const double sigma = std::pow(10.0, noiseDb / 20.0) * kFull;
  const double louder = std::pow(10.0, louderDb / 20.0);
  for (int f = 0; f < frames; ++f)
    for (int c = 0; c < channels; ++c) {
      const double x = 2.0 * 3.141592653589793 * 196.0 * f / kRate + 0.4 * c;
      // Gaussian noise from two uniforms.
      const double g = std::sqrt(-2.0 * std::log(uniform())) * std::cos(2.0 * 3.141592653589793 * uniform());
      const double n = g * sigma * (louderFrom >= 0 && f >= louderFrom ? louder : 1.0);
      const double v = (0.3 * std::sin(x) + 0.15 * std::sin(2.0 * x) + 0.05 * std::sin(3.0 * x + 1.0)) * kFull + n;
      out[static_cast<size_t>(f) * static_cast<size_t>(channels) + static_cast<size_t>(c)] =
          static_cast<int32_t>(std::clamp(std::lround(v), -8388608L, 8388607L));
    }
  return out;
}

mp::SampleBuffer bufferOf(const std::vector<int32_t>& values, int channels) {
  mp::SampleBuffer b;
  b.numChannels = channels;
  b.sampleRate = kRate;
  b.numFrames = static_cast<int64_t>(values.size() / static_cast<size_t>(channels));
  b.pcm24.resize(values.size());
  for (size_t i = 0; i < values.size(); ++i) {
    const int32_t v = values[i];
    b.pcm24[i].b[0] = static_cast<unsigned char>(v & 0xFF);
    b.pcm24[i].b[1] = static_cast<unsigned char>((v >> 8) & 0xFF);
    b.pcm24[i].b[2] = static_cast<unsigned char>((v >> 16) & 0xFF);
  }
  b.pcmScale = 1.0f / 8388607.0f;
  return b;
}

std::vector<int32_t> decodedOf(const mp::SampleBuffer& b) {
  std::vector<int32_t> out(static_cast<size_t>(b.numFrames) * static_cast<size_t>(b.numChannels));
  MP_CHECK(b.coded != nullptr, "the buffer is coded");
  MP_CHECK(mp::decodeSplitRiceFrames(*b.coded, 0, static_cast<uint64_t>(b.numFrames), out.data()),
           "the stream decodes");
  return out;
}

mp::SampleBuffer coded(const std::vector<int32_t>& values, int channels, mp::LossyLevel lossy,
                       int64_t loopStart = -1, int64_t loopEnd = -1) {
  mp::SampleBuffer b = bufferOf(values, channels);
  b.loopStart = loopStart;
  b.loopEnd = loopEnd;
  MP_CHECK(mp::codeSampleBuffer(b, mp::kLossyCodecLevel, lossy), "the buffer codes");
  return b;
}

double meanShift(const mp::SplitRiceStream& s) {
  if (s.shifts.empty()) return 0.0;
  double sum = 0;
  for (size_t i = 0; i < s.shifts.size(); ++i) {
    const uint64_t first = i * mp::kSplitRiceShiftFrames;
    sum += static_cast<double>(s.shifts[i]) *
           static_cast<double>(std::min<uint64_t>(mp::kSplitRiceShiftFrames, s.numFrames - first));
  }
  return sum / static_cast<double>(s.numFrames);
}

} // namespace

// None: the stream split Rice always made, no shifts, every count back; the
// settings numbers of the lossless levels as they were.
class LossyNoneBitExactTest final : public mp::test::Test {
public:
  LossyNoneBitExactTest() : Test("functional.samples.lossy-none-bit-exact", Category::Functional) {}
  void run() override {
    for (const int channels : {1, 2}) {
      const auto values = noisyTone(30000, channels, -80.0, 7u + static_cast<uint32_t>(channels));
      for (const auto level : {mp::SplitRiceLevel::UltraLight, mp::SplitRiceLevel::Light,
                               mp::SplitRiceLevel::Medium}) {
        const std::string label = std::to_string(channels) + " channel(s), " + mp::splitRiceLevelName(level);
        mp::SampleBuffer before = bufferOf(values, channels);
        MP_CHECK(mp::codeSampleBuffer(before, level), label + ": codes as before");
        mp::SampleBuffer none = bufferOf(values, channels);
        MP_CHECK(mp::codeSampleBuffer(none, level, mp::LossyLevel::None), label + ": codes at None");
        MP_CHECK(none.coded->shifts.empty(), label + ": no shifts at None");
        MP_CHECK(none.coded->data == before.coded->data && none.coded->blockOffsets == before.coded->blockOffsets,
                 label + ": the same bytes");
        MP_CHECK(decodedOf(none) == values, label + ": every count back");
      }
    }
    // The numbers in the settings file and the cache's tag.
    MP_CHECK(mp::compressSetting(mp::SplitRiceLevel::Medium) == 1 &&
                 mp::compressSetting(mp::SplitRiceLevel::Light) == 2 &&
                 mp::compressSetting(mp::SplitRiceLevel::High) == 3 &&
                 mp::compressSetting(mp::SplitRiceLevel::Max) == 4 &&
                 mp::compressSetting(mp::SplitRiceLevel::UltraLight) == 5 &&
                 mp::compressSetting(mp::SplitRiceLevel::Adaptive) == 8,
             "the lossless levels keep their numbers");
    MP_CHECK(mp::compressSetting(mp::kLossyCodecLevel, mp::LossyLevel::Light) == 6 &&
                 mp::compressSetting(mp::kLossyCodecLevel, mp::LossyLevel::Max) == 7,
             "the lossy levels number 6 and 7");
    for (int n = 0; n <= 7; ++n) {
      const auto level = mp::levelFromCompressSetting(n);
      const auto lossy = mp::lossyFromCompressSetting(n);
      // 5, the Light of 0.11, comes back as 8, adaptive.
      if (n >= 1)
        MP_CHECK(mp::compressSetting(level, lossy) == (n == 5 ? 8 : n), "setting " + std::to_string(n) + " comes back");
      MP_CHECK((lossy != mp::LossyLevel::None) == (n >= 6), "only 6 and 7 are lossy");
    }
    // The presets in the list: the three lossless ones as they were, the two
    // lossy ones after them.
    MP_CHECK(static_cast<int>(mp::CompressPreset::Adaptive) == 0 && static_cast<int>(mp::CompressPreset::Medium) == 1 &&
                 static_cast<int>(mp::CompressPreset::Maximum) == 2 &&
                 static_cast<int>(mp::CompressPreset::LossyLight) == 3 &&
                 static_cast<int>(mp::CompressPreset::LossyMax) == 4,
             "the presets keep their order");
    for (const auto p : {mp::CompressPreset::Adaptive, mp::CompressPreset::Medium, mp::CompressPreset::Maximum,
                         mp::CompressPreset::LossyLight})
      MP_CHECK(mp::compressPreset(mp::presetLevel(p), mp::presetLossy(p)) == p, "every preset comes back");
    MP_CHECK(mp::compressPreset(mp::kLossyCodecLevel, mp::LossyLevel::Max) == mp::CompressPreset::LossyLight,
             "an organ saved at lossy max shows as lossy");
  }
};
static LossyNoneBitExactTest g_lossyNone;

// Light and Max: in every block the noise added stays under the block's
// floor less the level's margin; Light removes fewer bits than Max, both
// more than none.
class LossyNoiseUnderFloorTest final : public mp::test::Test {
public:
  LossyNoiseUnderFloorTest() : Test("functional.samples.lossy-noise-under-floor", Category::Functional) {}
  void run() override {
    const int channels = 2;
    const auto values = noisyTone(96000, channels, -80.0, 11u);
    const auto frames = static_cast<uint64_t>(values.size() / channels);
    double mean[2] = {};
    int at = 0;
    for (const auto lossy : {mp::LossyLevel::Light, mp::LossyLevel::Max}) {
      const std::string label = mp::lossyLevelName(lossy);
      const auto plan = mp::planNoiseFloor(values.data(), frames, channels, 24, kRate, mp::lossyMarginDb(lossy), {});
      const auto b = coded(values, channels, lossy);
      MP_CHECK(b.coded->shifts == plan.shifts, label + ": the stream holds the plan's shifts");
      const auto got = decodedOf(b);
      const double gain = std::pow(10.0, -mp::lossyMarginDb(lossy) / 10.0);
      double worstDb = -1e9;
      for (size_t blk = 0; blk < plan.shifts.size(); ++blk) {
        if (plan.shifts[blk] == 0) continue;
        const size_t f0 = blk * mp::kNoiseFloorBlock;
        const size_t f1 = std::min<size_t>(frames, f0 + mp::kNoiseFloorBlock);
        double sum = 0;
        for (size_t i = f0 * channels; i < f1 * channels; ++i) {
          const double e = static_cast<double>(got[i]) - static_cast<double>(values[i]);
          sum += e * e;
        }
        const double noise = sum / static_cast<double>((f1 - f0) * channels);
        const double limit = plan.floor[blk] * gain;
        worstDb = std::max(worstDb, 10.0 * std::log10(noise / limit));
        MP_CHECK(noise <= limit, label + ": block " + std::to_string(blk) + " adds " + std::to_string(noise) +
                                     " against a limit of " + std::to_string(limit));
      }
      mean[at] = meanShift(*b.coded);
      std::printf("  %s: %.2f bits removed per sample, noise at most %.1f dB against the floor less %.0f dB\n",
                  label.c_str(), mean[at], worstDb, mp::lossyMarginDb(lossy));
      ++at;
    }
    MP_CHECK(mean[0] > 0.0 && mean[1] > 0.0, "both levels remove bits");
    MP_CHECK(mean[0] < mean[1], "Light removes fewer bits than Max");
  }
};
static LossyNoiseUnderFloorTest g_lossyNoise;

// A loop from a quiet part into a noisy one: the floor would give the two
// sides different shifts; the seam takes one, and the jump across it is the
// recorded jump within one step either side. No neighbouring shifts differ
// by more than two.
class LossyLoopSeamTest final : public mp::test::Test {
public:
  LossyLoopSeamTest() : Test("functional.samples.lossy-loop-seam", Category::Functional) {}
  void run() override {
    const int channels = 2;
    const int frames = 96000;
    const auto values = noisyTone(frames, channels, -100.0, 23u, 48000, 40.0);
    const int64_t loopStart = 10001, loopEnd = 90007;
    const auto loose = mp::planNoiseFloor(values.data(), frames, channels, 24, kRate,
                                          mp::lossyMarginDb(mp::LossyLevel::Max), {});
    const size_t a = static_cast<size_t>(loopStart / mp::kNoiseFloorBlock);
    const size_t z = static_cast<size_t>((loopEnd - 1) / mp::kNoiseFloorBlock);
    MP_CHECK(loose.shifts[a] != loose.shifts[z], "without the seam the two sides differ: " +
                                                     std::to_string(loose.shifts[a]) + " and " +
                                                     std::to_string(loose.shifts[z]));
    for (const auto lossy : {mp::LossyLevel::Light, mp::LossyLevel::Max}) {
      const std::string label = mp::lossyLevelName(lossy);
      const auto b = coded(values, channels, lossy, loopStart, loopEnd);
      const auto& s = b.coded->shifts;
      MP_CHECK(!s.empty(), label + ": bits are removed");
      MP_CHECK(s[a] == s[z], label + ": one shift on both sides of the seam: " + std::to_string(s[a]) + " and " +
                                 std::to_string(s[z]));
      for (size_t i = 1; i < s.size(); ++i)
        MP_CHECK(std::abs(static_cast<int>(s[i]) - static_cast<int>(s[i - 1])) <= mp::kNoiseFloorMaxStep,
                 label + ": shifts change by at most two");
      const auto got = decodedOf(b);
      const int64_t step = int64_t{1} << s[a];
      for (int c = 0; c < channels; ++c) {
        const size_t last = static_cast<size_t>(loopEnd - 1) * channels + c;
        const size_t first = static_cast<size_t>(loopStart) * channels + c;
        const int64_t jump = static_cast<int64_t>(got[first]) - got[last];
        const int64_t recorded = static_cast<int64_t>(values[first]) - values[last];
        std::printf("  %s, channel %d: shift %d at the seam, jump %lld against %lld recorded\n", label.c_str(), c,
                    static_cast<int>(s[a]), static_cast<long long>(jump), static_cast<long long>(recorded));
        MP_CHECK(std::llabs(jump - recorded) <= 2 * step, label + ": the jump at the seam is the recorded one");
      }
    }
  }
};
static LossyLoopSeamTest g_lossySeam;

// Every decoder path gives the same values: frames, whole blocks, and blocks
// straight into a voice's storage at each width.
class LossyDecodePathsTest final : public mp::test::Test {
public:
  LossyDecodePathsTest() : Test("functional.samples.lossy-decode-paths", Category::Functional) {}
  void run() override {
    for (const int channels : {1, 2}) {
      const auto values = noisyTone(20000, channels, -80.0, 31u);
      const auto b = coded(values, channels, mp::LossyLevel::Max);
      const auto& s = *b.coded;
      MP_CHECK(!s.shifts.empty(), "bits are removed");
      const auto frames = decodedOf(b);
      mp::SplitRiceScratch scratch;
      std::vector<int32_t> block(mp::kSplitRiceBlockFrames * static_cast<size_t>(channels));
      for (size_t i = 0; i < s.blockCount(); ++i) {
        const size_t n = s.framesInBlock(i) * static_cast<size_t>(channels);
        const size_t from = i * mp::kSplitRiceBlockFrames * static_cast<size_t>(channels);
        MP_CHECK(mp::decodeSplitRiceBlock(s, i, block.data(), scratch), "the block decodes");
        MP_CHECK(std::equal(block.begin(), block.begin() + static_cast<std::ptrdiff_t>(n), frames.begin() + static_cast<std::ptrdiff_t>(from)),
                 "the block is the frames");
        for (const auto form : {mp::ValueForm::I24, mp::ValueForm::F32}) {
          std::vector<unsigned char> into(n * mp::valueBytes(form) + 16);
          MP_CHECK(mp::decodeSplitRiceBlockInto(s, i, form, into.data(), scratch), "the block decodes into storage");
          std::vector<unsigned char> want(n * mp::valueBytes(form) + 16);
          mp::storeSplitRiceValues(frames.data() + from, n, form, want.data());
          MP_CHECK(std::equal(into.begin(), into.begin() + static_cast<std::ptrdiff_t>(n * mp::valueBytes(form)), want.begin()),
                   "the stored values are the frames'");
        }
      }
    }
  }
};
static LossyDecodePathsTest g_lossyPaths;

// A 24-bit set with a -80 dB noise floor: Light at least 1.5x smaller than
// None.
class LossySizeTest final : public mp::test::Test {
public:
  LossySizeTest() : Test("functional.samples.lossy-size", Category::Functional) {}
  void run() override {
    size_t bytes[3] = {}, plain = 0;
    double shift[3] = {};
    int at = 0;
    for (const auto lossy : {mp::LossyLevel::None, mp::LossyLevel::Light, mp::LossyLevel::Max}) {
      for (const int channels : {1, 2})
        for (const uint32_t seed : {41u, 42u}) {
          const auto values = noisyTone(144000, channels, -80.0, seed + static_cast<uint32_t>(channels * 7));
          const auto b = coded(values, channels, lossy, 20011, 140003);
          bytes[at] += b.coded->data.size();
          shift[at] += meanShift(*b.coded) / 4.0;
          if (at == 0) plain += values.size() * 3;
        }
      std::printf("  %s: %zu bytes, %.2fx 24-bit, %.2f bits removed per sample\n", mp::lossyLevelName(lossy),
                  bytes[at], static_cast<double>(plain) / static_cast<double>(bytes[at]), shift[at]);
      ++at;
    }
    const double light = static_cast<double>(bytes[0]) / static_cast<double>(bytes[1]);
    const double max = static_cast<double>(bytes[0]) / static_cast<double>(bytes[2]);
    std::printf("  against None: Light %.2fx smaller, Max %.2fx\n", light, max);
    MP_CHECK(light >= 1.5, "Light at least 1.5x smaller than None: " + std::to_string(light));
    MP_CHECK(max >= light, "Max no larger than Light");
  }
};
static LossySizeTest g_lossySize;

#ifdef MP_TEST_HAS_AUDIO

namespace {

void writeNoisyWav(const juce::File& file, int frames, int channels, uint32_t seed) {
  file.getParentDirectory().createDirectory();
  file.deleteFile();
  juce::WavAudioFormat format;
  std::unique_ptr<juce::FileOutputStream> os(file.createOutputStream());
  MP_CHECK(os != nullptr, "the wav file is writable");
  juce::StringPairArray meta;
  meta.set("NumSampleLoops", "1");
  meta.set("Loop0Start", "3001");
  meta.set("Loop0End", "40007");
  std::unique_ptr<juce::AudioFormatWriter> writer(
      format.createWriterFor(os.release(), kRate, static_cast<unsigned>(channels), 24, meta, 0));
  MP_CHECK(writer != nullptr, "the wav writer is made");
  const auto values = noisyTone(frames, channels, -80.0, seed);
  juce::AudioBuffer<float> buf(channels, frames);
  for (int c = 0; c < channels; ++c)
    for (int i = 0; i < frames; ++i)
      buf.setSample(c, i, static_cast<float>(values[static_cast<size_t>(i) * channels + c] / 8388608.0));
  writer->writeFromAudioSampleBuffer(buf, 0, frames);
}

} // namespace

// The cache keeps the lossy level: the same level reads it back, the same
// values; another level writes it again; None reads back every count.
class LossyCacheTest final : public mp::test::Test {
public:
  LossyCacheTest() : Test("functional.samples.lossy-cache", Category::Functional) {}
  void run() override {
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_lossy_cache");
    root.deleteRecursively();
    root.createDirectory();
    const auto cacheDir = root.getChildFile("cache");
    cacheDir.createDirectory();
    mp::OrganModel model;
    for (int id = 1; id <= 2; ++id) {
      const auto name = "s" + std::to_string(id) + ".wav";
      writeNoisyWav(root.getChildFile(name), 48000, id, 50u + static_cast<uint32_t>(id));
      mp::SampleRef ref;
      ref.sampleId = id;
      ref.fileName = name;
      model.samples[id] = ref;
    }
    const auto load = [&](bool code, mp::LossyLevel lossy) {
      auto lib = std::make_unique<mp::SampleLibrary>();
      lib->setLoadThreads(1);
      lib->setStorage(mp::SampleStorage::Int24);
      lib->setCodeSamples(code);
      lib->setCodeLevel(mp::SplitRiceLevel::Medium);
      lib->setCodeLossy(lossy);
      lib->setCacheDir(cacheDir.getFullPathName().toStdString());
      lib->setCacheMode(mp::SampleLibrary::CacheMode::Single);
      lib->setCacheIdentity("lossy", "stamp");
      mp::LoadProgress progress;
      progress.resetBudget(0);
      const auto report =
          lib->loadAll(model, root.getFullPathName().toStdString(), 0, mp::LoopSelection::Longest, &progress);
      MP_CHECK(report.loaded == 2, "the samples load");
      lib->finishCacheWrite(false);
      return lib;
    };
    const auto valuesOf = [](const mp::SampleLibrary& lib) {
      std::vector<float> out;
      auto of = lib.provider();
      for (int id = 1; id <= 2; ++id) {
        const mp::SampleBuffer* b = of(id);
        MP_CHECK(b != nullptr, "resident");
        for (int64_t f = 0; f < b->numFrames; ++f)
          for (int c = 0; c < b->numChannels; ++c) out.push_back(b->sample(f, c));
      }
      return out;
    };
    const auto lossyCount = [](const mp::SampleLibrary& lib) {
      int n = 0;
      auto of = lib.provider();
      for (int id = 1; id <= 2; ++id)
        if (const mp::SampleBuffer* b = of(id); b != nullptr && b->coded != nullptr && !b->coded->shifts.empty()) ++n;
      return n;
    };

    const auto plain = load(false, mp::LossyLevel::None);
    const auto plainValues = valuesOf(*plain);
    cacheDir.deleteRecursively();
    cacheDir.createDirectory();

    std::vector<float> previous;
    for (const auto lossy : {mp::LossyLevel::Light, mp::LossyLevel::Max, mp::LossyLevel::None}) {
      const std::string label = mp::lossyLevelName(lossy);
      const auto first = load(true, lossy);
      MP_CHECK(first->cacheBytesRead() == 0, label + ": a change of level writes the cache again");
      const auto second = load(true, lossy);
      MP_CHECK(second->cacheBytesRead() > 0, label + ": the same level reads the cache");
      MP_CHECK(valuesOf(*first) == valuesOf(*second), label + ": the cache gives back what was coded");
      if (lossy == mp::LossyLevel::None) {
        MP_CHECK(lossyCount(*second) == 0, "None: no shifts");
        MP_CHECK(valuesOf(*second) == plainValues, "None: every count, from the cache");
        MP_CHECK(valuesOf(*first) == plainValues, "None: every count, in memory");
      } else {
        MP_CHECK(lossyCount(*first) == 2 && lossyCount(*second) == 2, label + ": both samples lossy");
        MP_CHECK(valuesOf(*second) != plainValues, label + ": the counts changed");
        MP_CHECK(valuesOf(*second) != previous, label + ": not the other level's");
      }
      previous = valuesOf(*second);
    }
    root.deleteRecursively();
  }
};
static LossyCacheTest g_lossyCache;

#endif  // MP_TEST_HAS_AUDIO

#endif  // MP_TEST_HAS_SAMPLER
