// The short ways a load takes: whole blocks of counts in and out, a WAV file
// read straight from its stream, the packer's smallest group, a cache read by
// every thread at once and one written while the samples are read. Each gives
// what the plain way gives.
#include "MpTest.h"

#include "../src/mp_sampler/AdaptivePack.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using mp::test::Category;

namespace {

// The bytes the smallest group for these frames has: for each order, the head,
// the frames before the lanes and each run at the bits its largest value needs.
size_t smallestGroup(const int32_t* v, int channels) {
  const int run = 64 * channels, steps = 64 * channels;  // values of a run; steps of a lane
  const auto at = [&](int lane, int step) -> int64_t {
    if (channels == 2) return v[2 * (step + (lane >= 2 ? 128 : 0)) + (lane & 1)];
    return v[step + lane * 64];
  };
  size_t best = SIZE_MAX;
  for (int order = 0; order <= mp::kAdaptiveOrder; ++order) {
    size_t bytes = 5 + static_cast<size_t>(order) * 12;
    bool fits = true;
    for (int r = 0; r < 4; ++r) {
      int64_t low = 0, high = 0;
      for (int t = r * steps / 4; t < (r + 1) * steps / 4; ++t)
        for (int lane = 0; lane < 4; ++lane) {
          // The difference of this order: the binomials of the steps before.
          int64_t d = 0, times = 1;
          for (int k = 0; k <= order; ++k) {
            d += (k % 2 == 0 ? times : -times) * at(lane, t - k);
            times = times * (order - k) / (k + 1);
          }
          low = std::min(low, d);
          high = std::max(high, d);
        }
      int bits = 0;
      while (low < -(int64_t{1} << bits >> 1) || high > (int64_t{1} << bits >> 1) - 1) {
        if (low == 0 && high == 0) break;
        ++bits;
      }
      fits = fits && bits <= 25;
      bytes += static_cast<size_t>(bits * run / 8);
    }
    if (fits) best = std::min(best, bytes);
  }
  return best;
}

class PackedGroupTest final : public mp::test::Test {
public:
  PackedGroupTest() : Test("functional.codec.packed-group", Category::Functional) {}

  void run() override {
    std::mt19937 random(7);
    int groups = 0;
    double over = 0.0;
    for (const int channels : {1, 2})
      for (int kind = 0; kind < 9; ++kind)
        for (int round = 0; round < 40; ++round) {
          const auto each = static_cast<size_t>(mp::kAdaptiveFrames * channels);
          const auto before = static_cast<size_t>(mp::kAdaptiveOrder * channels);
          std::vector<int32_t> v(before + each, 0);
          const double loud = std::pow(2.0, static_cast<double>(random() % 23u));
          const double pitch = 0.001 + 0.0001 * static_cast<double>(random() % 20000u);
          for (size_t i = round % 3 == 0 ? before : 0; i < v.size(); ++i) {
            const double t = static_cast<double>(i / static_cast<size_t>(channels));
            double x = 0.0;
            if (kind == 1) x = loud * std::sin(pitch * t);
            else if (kind == 2) x = loud * (static_cast<double>(random() % 2001u) / 1000.0 - 1.0);
            else if (kind == 3) x = i % 2 == 0 ? 8388607.0 : -8388608.0;                   // as wide as it goes
            else if (kind == 4) x = i == before + static_cast<size_t>(round) * 5 ? -1.0 : 0.0;  // one count, below
            else if (kind == 5) x = i == before + static_cast<size_t>(round) * 5 ? 1.0 : 0.0;   // and above
            else if (kind == 6) x = 100.0 * t + 0.01 * t * t;                              // a slope
            else if (kind == 7) x = random() % 2u == 0 ? -8388608.0 : 8388607.0;
            else if (kind == 8) x = -1.0;
            v[i] = static_cast<int32_t>(std::clamp(std::floor(x), -8388608.0, 8388607.0));
          }
          mp::SampleBytes bytes;
          bytes.resize(3, 0x5A);  // a group follows what is there
          mp::adaptivePack(v.data() + before, channels, bytes);
          const size_t size = bytes.size() - 3;
          const size_t least = smallestGroup(v.data() + before, channels);
          const std::string what = std::to_string(channels) + " channel(s), sound " + std::to_string(kind) + ", round " +
                                   std::to_string(round);
          MP_CHECK(bytes[0] == 0x5A && bytes[2] == 0x5A, what + ": what was there stays");
          // A higher order has to save more than it costs to undo.
          MP_CHECK(size >= least && size <= least + 5 * 12 + 60,
                   what + ": " + std::to_string(size) + " bytes, the least " + std::to_string(least));
          over += static_cast<double>(size) / static_cast<double>(least);
          bytes.resize(bytes.size() + mp::kAdaptiveTail, 0xEE);
          std::vector<int32_t> back(each, 0x7F7F7F7F);
          const size_t took = mp::adaptiveUnpack(bytes.data() + 3, size, channels, 4, reinterpret_cast<unsigned char*>(back.data()),
                                                 mp::AdaptiveCode::Plain);
          MP_CHECK(took == size, what + ": the group is read to its end");
          MP_CHECK(std::equal(back.begin(), back.end(), v.begin() + static_cast<std::ptrdiff_t>(before)),
                   what + ": every count comes back");
          ++groups;
        }
    MP_CHECK(over / groups < 1.02, "the groups are 2 % over the least at most: " + std::to_string(over / groups));
  }
};
static PackedGroupTest g_packedGroup;

}  // namespace

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/BakeResampler.h"
#include "../src/mp_audio/SampleLibrary.h"
#include "../src/mp_audio/SampleRound.h"

#include <functional>
#include <limits>
#include <map>
#include <thread>

namespace {

// Blocks of counts, in and out: what one count at a time gives, at every
// length around the vectors' own and with nothing written past the end.
class CountBlocksTest final : public mp::test::Test {
public:
  CountBlocksTest() : Test("functional.samples.count-blocks", Category::Functional) {}

  void run() override {
    std::mt19937 random(11);
    std::vector<int> lengths;
    for (int n = 0; n < 40; ++n) lengths.push_back(n);
    for (const int n : {511, 512, 513, 1023, 1024, 1025, 5000}) lengths.push_back(n);
    constexpr float kInf = std::numeric_limits<float>::infinity();
    const float odd[] = {0.0f, -0.0f, 0.5f, -0.5f, 1.5f, -1.5f, 0.49999997f, 8388607.0f, 8388608.0f, -8388608.0f, -8388609.0f,
                         3.0e38f, -3.0e38f, kInf, -kInf, std::numeric_limits<float>::quiet_NaN()};
    for (const int channels : {1, 2, 3})
      for (const int n : lengths) {
        std::vector<std::vector<float>> planes(static_cast<size_t>(channels), std::vector<float>(static_cast<size_t>(n)));
        std::vector<const float*> in;
        for (auto& p : planes) {
          for (auto& x : p)
            x = random() % 4u == 0 ? odd[random() % 16u]
                                   : (static_cast<float>(random()) / 4294967296.0f * 2.2f - 1.1f) * 8388608.0f;
          in.push_back(p.data());
        }
        const auto count = static_cast<size_t>(n * channels);
        const std::string what = std::to_string(channels) + " channel(s), " + std::to_string(n) + " frames";
        std::vector<int32_t> want(count), got(count + 4, 77);
        for (int f = 0; f < n; ++f)
          for (int c = 0; c < channels; ++c)
            want[static_cast<size_t>(f * channels + c)] =
                mp::roundToCounts(planes[static_cast<size_t>(c)][static_cast<size_t>(f)], -8388608, 8388607);
        mp::roundFrames(in.data(), channels, n, 1.0f, -8388608, 8388607, got.data());
        MP_CHECK(std::equal(want.begin(), want.end(), got.begin()), what + ": rounded as one by one");
        MP_CHECK(got[count] == 77 && got[count + 3] == 77, what + ": nothing written past the end");

        std::vector<unsigned char> bytes(count * 3 + 8, 0x5A), direct(count * 3 + 8, 0x5A);
        mp::packCounts24(want.data(), count, bytes.data());
        mp::storeCounts24(in.data(), channels, n, 1.0f, direct.data());
        bool same = true;
        for (size_t i = 0; i < count; ++i)
          for (int b = 0; b < 3; ++b)
            same = same && bytes[3 * i + static_cast<size_t>(b)] ==
                               static_cast<unsigned char>(static_cast<uint32_t>(want[i]) >> (8 * b));
        MP_CHECK(same, what + ": three bytes a count");
        MP_CHECK(bytes == direct, what + ": rounded and packed at once, the same");
        for (int b = 0; b < 8; ++b) MP_CHECK(bytes[count * 3 + static_cast<size_t>(b)] == 0x5A, what + ": and no more bytes");

        // Back in: 24 bits, and 16.
        for (const int bits : {24, 16}) {
          if (channels > 2) break;
          const auto width = static_cast<size_t>(bits / 8);
          std::vector<unsigned char> file(count * width);
          for (auto& x : file) x = static_cast<unsigned char>(random());
          std::vector<std::vector<float>> out(2, std::vector<float>(static_cast<size_t>(n) + 4, 5.0f));
          float* const to[2] = {out[0].data(), out[1].data()};
          // A block of its own size: nothing past it may be read either.
          std::vector<unsigned char> exact(file);
          mp::floatsOfCounts(exact.data(), bits, channels, n, to);
          bool right = true;
          for (int f = 0; f < n; ++f)
            for (int c = 0; c < channels; ++c) {
              const unsigned char* const p = file.data() + static_cast<size_t>(f * channels + c) * width;
              const uint32_t top = bits == 24 ? static_cast<uint32_t>(p[0]) << 8 | static_cast<uint32_t>(p[1]) << 16 |
                                                    static_cast<uint32_t>(p[2]) << 24
                                              : static_cast<uint32_t>(p[0]) << 16 | static_cast<uint32_t>(p[1]) << 24;
              const float x = static_cast<float>(static_cast<int32_t>(top)) * (1.0f / static_cast<float>(0x7fffffff));
              right = right && out[static_cast<size_t>(c)][static_cast<size_t>(f)] == x;
            }
          MP_CHECK(right, what + ", " + std::to_string(bits) + " bits: the floats the format reader makes");
          MP_CHECK(out[0][static_cast<size_t>(n)] == 5.0f && out[1][static_cast<size_t>(n)] == 5.0f,
                   what + ": and none past the end");
        }
      }
  }
};
static CountBlocksTest g_countBlocks;

// The retuning filter where its 64 taps reach past the sound: sounds shorter
// than they are, both ends, one channel and two. Two at once are each as alone.
class ResampleEndsTest final : public mp::test::Test {
public:
  ResampleEndsTest() : Test("functional.samples.resample-ends", Category::Functional) {}

  void run() override {
    std::mt19937 random(5);
    for (const double step : {0.51, 0.9437, 0.99963, 1.00037, 1.0594, 1.93})
      for (const int frames : {1, 2, 3, 31, 32, 33, 63, 64, 65, 66, 127, 129, 200, 777, 4001}) {
        std::vector<float> l(static_cast<size_t>(frames)), r(l);
        for (auto* p : {&l, &r})
          for (auto& x : *p) x = static_cast<float>(random()) / 2147483648.0f - 1.0f;
        const mp::BakeResampler filter(step);
        int64_t n = 0;
        std::vector<int64_t> keep;
        if (frames > 100) keep = {frames / 3, frames / 2, frames - 20};
        const auto knots = mp::BakeResampler::knots(frames, step, keep, n);
        const auto size = static_cast<size_t>(n);
        std::vector<float> plain[2], one[2], two[2];
        for (auto* set : {plain, one, two})
          for (int c = 0; c < 2; ++c) set[c].assign(size + 8, 9.0f);
        const float* const in[2] = {l.data(), r.data()};
        for (int c = 0; c < 2; ++c) {
          filter.process(in[c], frames, knots, plain[c].data(), false);
          filter.process(in[c], frames, knots, one[c].data());
        }
        float* const out[2] = {two[0].data(), two[1].data()};
        filter.process(in, 2, frames, knots, out);
        const std::string what = "step " + std::to_string(step) + ", " + std::to_string(frames) + " frames";
        for (int c = 0; c < 2; ++c) {
          MP_CHECK(std::memcmp(plain[c].data(), one[c].data(), (size + 8) * sizeof(float)) == 0, what + ": one channel, as the plain loop");
          MP_CHECK(std::memcmp(plain[c].data(), two[c].data(), (size + 8) * sizeof(float)) == 0, what + ": two channels, as the plain loop");
          MP_CHECK(plain[c][size] == 9.0f && plain[c][size + 7] == 9.0f, what + ": nothing past the end");
          for (size_t i = 0; i < size; ++i) MP_CHECK(std::isfinite(plain[c][i]) && std::fabs(plain[c][i]) < 4.0f, what + ": in range");
        }
      }
  }
};
static ResampleEndsTest g_resampleEnds;

void put(std::string& s, uint64_t v, int bytes) {
  for (int i = 0; i < bytes; ++i) s += static_cast<char>(v >> (8 * i));
}

// A WAV file by hand: `ahead` between its format and its sound, `behind` after
// it, `says` the size its data claims (-1 the true one).
struct Wav {
  int bits = 24, channels = 2, frames = 3000;
  std::string ahead, behind;
  int64_t says = -1;
  int cut = 0;         // bytes missing at the end of the file
  bool extended = false;
  std::string data(uint32_t seed) const {
    std::mt19937 random(seed);
    std::string d(static_cast<size_t>(frames * channels * bits / 8), '\0');
    for (auto& c : d) c = static_cast<char>(random());
    return d;
  }
  std::string file(uint32_t seed) const {
    std::string s = "WAVEfmt ";
    const int frame = channels * bits / 8;
    put(s, extended ? 40 : 16, 4);
    put(s, extended ? 0xFFFE : 1, 2);
    put(s, static_cast<uint64_t>(channels), 2);
    put(s, 48000, 4);
    put(s, static_cast<uint64_t>(48000 * frame), 4);
    put(s, static_cast<uint64_t>(frame), 2);
    put(s, static_cast<uint64_t>(bits), 2);
    if (extended) {
      put(s, 22, 2);
      put(s, static_cast<uint64_t>(bits), 2);
      put(s, channels == 2 ? 3 : 4, 4);
      const unsigned char pcm[16] = {1, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71};
      s.append(reinterpret_cast<const char*>(pcm), 16);
    }
    s += ahead;
    s += "data";
    const std::string d = data(seed);
    put(s, says >= 0 ? static_cast<uint64_t>(says) : d.size(), 4);
    s += d;
    s += behind;
    std::string whole = "RIFF";
    put(whole, s.size(), 4);
    whole += s;
    whole.resize(whole.size() - static_cast<size_t>(cut));
    return whole;
  }
};

std::string chunk(const char* id, const std::string& body) {
  std::string s = id;
  put(s, body.size(), 4);
  s += body;
  if (body.size() % 2 != 0) s += '\0';
  return s;
}

struct Folder {
  juce::File root, cache;
  mp::OrganModel model;
  explicit Folder(const char* name) {
    root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
    root.deleteRecursively();
    root.createDirectory();
    cache = root.getChildFile("cache");
  }
  ~Folder() { root.deleteRecursively(); }
  void name(int id, const std::string& file) {
    mp::SampleRef ref;
    ref.sampleId = id;
    ref.fileName = file;
    model.samples[id] = ref;
  }
  void add(int id, const std::string& bytes) {
    const std::string file = "s" + std::to_string(id) + ".wav";
    MP_CHECK(root.getChildFile(file).replaceWithData(bytes.data(), bytes.size()), "a file is written");
    name(id, file);
  }
  mp::SampleLoadReport load(mp::SampleLibrary& lib, mp::LoadProgress* progress = nullptr, int threads = 4) {
    lib.setLoadThreads(threads);
    lib.setCacheDir(cache.getFullPathName().toStdString());
    lib.setCacheIdentity("Quick-1", "definition 01|100");
    return lib.loadAll(model, root.getFullPathName().toStdString(), 0, mp::LoopSelection::Longest, progress);
  }
};

// What the format reader has of a file, count by count: nothing of one whose
// header claims more than the file holds.
std::vector<int> readerCounts(const juce::File& f, int& channels, int64_t& frames) {
  juce::WavAudioFormat format;
  std::unique_ptr<juce::AudioFormatReader> reader(format.createReaderFor(f.createInputStream().release(), true));
  MP_CHECK(reader != nullptr, "the format reader opens the file");
  channels = static_cast<int>(reader->numChannels);
  frames = reader->lengthInSamples;
  std::vector<std::vector<int>> planes(static_cast<size_t>(channels), std::vector<int>(static_cast<size_t>(frames)));
  std::vector<int*> to;
  for (auto& p : planes) to.push_back(p.data());
  reader->read(to.data(), channels, 0, static_cast<int>(frames), false);
  std::vector<int> all;
  for (int64_t i = 0; i < frames; ++i)
    for (auto& p : planes) all.push_back(p[static_cast<size_t>(i)] >> 8);
  return all;
}

// A file read straight from its stream holds what the format reader finds in
// it, whatever chunks it has and whatever its sizes say.
class WavReadTest final : public mp::test::Test {
public:
  WavReadTest() : Test("functional.samples.wav-read", Category::Functional) {}

  void run() override {
    std::vector<std::pair<std::string, Wav>> files;
    const std::string odd = chunk("LIST", std::string(33, 'x')), text = chunk("bext", std::string(700, 'b'));
    for (const int bits : {16, 24})
      for (const int channels : {1, 2}) {
        const std::string base = std::to_string(bits) + " bits, " + std::to_string(channels) + " channel(s), ";
        Wav w;
        w.bits = bits;
        w.channels = channels;
        files.emplace_back(base + "plain", w);
        w.ahead = odd;
        files.emplace_back(base + "a chunk of odd size ahead", w);
        w.ahead = text + odd;
        w.behind = odd + text;
        files.emplace_back(base + "chunks on both sides", w);
        w.extended = true;
        files.emplace_back(base + "the longer format", w);
        w = Wav{};
        w.bits = bits;
        w.channels = channels;
        w.cut = 1000;
        files.emplace_back(base + "cut short", w);
        w.cut = 0;
        w.says = 0x7FFFFFF0;
        files.emplace_back(base + "a size too large", w);
        w.says = -1;
        for (const int frames : {2, 3, 5, 959, 960, 961, 90000}) {
          w.frames = frames;
          files.emplace_back(base + std::to_string(frames) + " frames", w);
        }
      }
    Folder folder("mp_wav_read");
    int id = 0;
    for (const auto& [what, wav] : files) folder.add(++id, wav.file(static_cast<uint32_t>(id)));
    for (const auto storage : {mp::SampleStorage::Int24, mp::SampleStorage::Float32}) {
      mp::SampleLibrary lib;
      lib.setCacheMode(mp::SampleLibrary::CacheMode::Off);
      lib.setStorage(storage);
      auto report = folder.load(lib);
      id = 0;
      for (const auto& [what, wav] : files) {
        ++id;
        int channels = 0;
        int64_t frames = 0;
        const auto want = readerCounts(folder.root.getChildFile("s" + std::to_string(id) + ".wav"), channels, frames);
        const mp::SampleBuffer* const buf = lib.provider()(id);
        const std::string why = report.failedWhy["s" + std::to_string(id) + ".wav"];
        if (frames == 0) {
          MP_CHECK(buf == nullptr && !why.empty(), what + ": not loaded, and the reason given");
          continue;
        }
        MP_CHECK(buf != nullptr, what + ": loads: " + why);
        MP_CHECK(buf->numFrames == frames && buf->numChannels == channels, what + ": as long as the format reader says");
        size_t wrong = 0;
        for (size_t i = 0; i < want.size(); ++i) {
          const double got = !buf->pcm24.empty()   ? static_cast<double>(static_cast<float>(buf->pcm24[i])) * buf->pcmScale
                             : !buf->pcm16.empty() ? static_cast<double>(buf->pcm16[i]) * buf->pcmScale
                                                   : static_cast<double>(buf->frames[i]);
          if (std::fabs(got * 8388608.0 - static_cast<double>(want[i])) > (storage == mp::SampleStorage::Float32 ? 1.0 : 0.0)) ++wrong;
        }
        MP_CHECK(wrong == 0, what + ": every count is the format reader's, " + std::to_string(wrong) + " are not");
      }
    }
  }
};
static WavReadTest g_wavRead;

struct Lines final : juce::Logger {
  Lines() : previous(juce::Logger::getCurrentLogger()) { juce::Logger::setCurrentLogger(this); }
  ~Lines() override { juce::Logger::setCurrentLogger(previous); }
  void logMessage(const juce::String& message) override {
    const juce::ScopedLock hold(lock);
    lines.add(message);
  }
  bool has(const juce::String& text) {
    const juce::ScopedLock hold(lock);
    for (const auto& line : lines)
      if (line.contains(text)) return true;
    return false;
  }
  std::string all() { const juce::ScopedLock hold(lock); return lines.joinIntoString(" | ").toStdString(); }
  juce::Logger* previous;
  juce::CriticalSection lock;
  juce::StringArray lines;
};

template <typename T>
bool sameBytes(const T& a, const T& b) {
  return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(*a.data())) == 0);
}
bool sameSample(const mp::SampleBuffer* a, const mp::SampleBuffer* b) {
  if (a == nullptr || b == nullptr) return a == b;
  if (a->numFrames != b->numFrames || a->numChannels != b->numChannels || a->pcmScale != b->pcmScale ||
      a->loopStart != b->loopStart || a->loopEnd != b->loopEnd || (a->coded == nullptr) != (b->coded == nullptr))
    return false;
  if (a->coded != nullptr && (!sameBytes(a->coded->data, b->coded->data) || !sameBytes(a->coded->blockOffsets, b->coded->blockOffsets)))
    return false;
  return sameBytes(a->pcm16, b->pcm16) && sameBytes(a->pcm24, b->pcm24) && sameBytes(a->pcm20, b->pcm20) &&
         sameBytes(a->frames, b->frames);
}

// A cache written while the samples are read, and read by every thread at
// once: the same samples as from their files. One that is not to be kept
// leaves nothing behind.
class CacheBesideTest final : public mp::test::Test {
public:
  CacheBesideTest() : Test("functional.load.cache-beside", Category::Functional) {}

  using L = mp::SampleLibrary;
  static L::CachePace always() {
    L::CachePace pace;
    pace.besideFrom = 0;
    pace.besideAfter = 1;
    pace.besideRate = 0.0;
    pace.readTrial = 1;
    pace.fastDisk = 0.0;
    return pace;
  }
  static int files(const Folder& f, const char* pattern) {
    return f.cache.findChildFiles(juce::File::findFiles, false, pattern).size();
  }
  static void same(Folder& f, L& a, L& b, const std::string& what) {
    for (const auto& [id, ref] : f.model.samples) {
      (void)ref;
      MP_CHECK(a.provider()(id) != nullptr && sameSample(a.provider()(id), b.provider()(id)),
               what + ": sample " + std::to_string(id) + " is the same");
    }
  }

  void run() override {
    Folder f("mp_cache_beside");
    for (int id = 1; id <= 70; ++id) {
      Wav w;
      w.bits = id % 3 == 0 ? 16 : 24;
      w.channels = 1 + id % 2;
      w.frames = 2000 + 531 * id;
      if (id == 70) w.frames = 1500000;  // over the 8 MB of a thread's own buffer
      f.add(id, w.file(static_cast<uint32_t>(id)));
    }
    f.name(100, "s5.wav");  // two samples of one file share it
    f.name(101, "s5.wav");
    const int count = static_cast<int>(f.model.samples.size());

    const std::pair<const char*, std::function<void(L&)>> forms[] = {
        {"as recorded", [](L&) {}},
        {"compressed", [](L& l) { l.setCodeSamples(true); l.setCodeLevel(mp::SplitRiceLevel::Adaptive); }},
        {"20-bit", [](L& l) { l.setStorage(mp::SampleStorage::Int20); }},
        {"32-bit float", [](L& l) { l.setStorage(mp::SampleStorage::Float32); }},
    };
    for (const auto& [name, form] : forms) {
      f.cache.deleteRecursively();
      f.cache.createDirectory();
      L plain, beside, back;
      for (L* l : {&plain, &beside, &back}) form(*l);
      plain.setCacheMode(L::CacheMode::Off);
      MP_CHECK(f.load(plain).loaded == count, std::string(name) + ": the files load");
      {
        Lines log;
        beside.setCachePace(always());
        MP_CHECK(f.load(beside).loaded == count, std::string(name) + ": and with the cache beside");
        beside.finishCacheWrite(false);
        MP_CHECK(log.has("while the samples were read"), std::string(name) + ": it is written meanwhile: " + log.all());
        MP_CHECK(files(f, "*.mpcache") == 1 && files(f, "*.part") == 0, std::string(name) + ": one cache, whole");
        MP_CHECK(!beside.cacheWriting() && beside.cacheBytesWritten() > 0, std::string(name) + ": and said to be over");
      }
      same(f, plain, beside, name);
      {
        Lines log;
        back.setCachePace(always());
        MP_CHECK(f.load(back).loaded == count, std::string(name) + ": the cache reads");
        MP_CHECK(!log.has("cache: not read"), std::string(name) + ": it, and not the files: " + log.all());
      }
      same(f, plain, back, std::string(name) + ", from the cache");
      MP_CHECK(back.provider()(100) == back.provider()(5) && back.provider()(101) == back.provider()(5),
               std::string(name) + ": samples of one file share it");
    }

    // A cache of the plain samples, compressed anew: read and written at once.
    {
      f.cache.deleteRecursively();
      f.cache.createDirectory();
      L plain, coded, fresh, back;
      f.load(plain);
      plain.finishCacheWrite(false);
      for (L* l : {&coded, &fresh, &back}) forms[1].second(*l);
      Lines log;
      coded.setCachePace(always());
      MP_CHECK(f.load(coded).loaded == count, "compressed anew: the cache reads");
      coded.finishCacheWrite(false);
      MP_CHECK(log.has("compressed anew from the cache") && log.has("while the samples were read"),
               "compressed anew: written meanwhile: " + log.all());
      fresh.setCacheMode(L::CacheMode::Off);
      f.load(fresh);
      same(f, fresh, coded, "compressed anew");
      f.load(back);
      same(f, fresh, back, "compressed anew, read again");
      MP_CHECK(files(f, "*.mpcache") == 1 && files(f, "*.part") == 0, "compressed anew: one cache, whole");
    }

    // One byte wrong in the middle: found with every thread reading.
    {
      const auto cache = f.cache.findChildFiles(juce::File::findFiles, false, "*.mpcache")[0];
      juce::MemoryBlock all;
      cache.loadFileAsData(all);
      static_cast<char*>(all.getData())[all.getSize() / 2] ^= 0x40;
      cache.replaceWithData(all.getData(), all.getSize());
      L again, fresh;
      for (L* l : {&again, &fresh}) forms[1].second(*l);
      Lines log;
      again.setCachePace(always());
      MP_CHECK(f.load(again).loaded == count, "a damaged cache: every sample loads all the same");
      again.finishCacheWrite(false);
      MP_CHECK(log.has("cache: not read") || log.has("is damaged on the disk"), "a damaged cache: the log says so: " + log.all());
      fresh.setCacheMode(L::CacheMode::Off);
      f.load(fresh);
      same(f, fresh, again, "a damaged cache");
    }

    // Cancelled half way: neither a cache nor a part of one. The cancel may
    // come after the load's last look at it, and the cache is then whole and
    // rightly kept: that load is made again. The log tells which it was, as the
    // samples already in hand come in after a cancel too.
    bool cut = false;
    for (int attempt = 0; attempt < 50 && !cut; ++attempt) {
      f.cache.deleteRecursively();
      f.cache.createDirectory();
      L lib;
      lib.setCachePace(always());
      mp::LoadProgress progress;
      progress.resetBudget(0);
      std::thread cancel([&progress] {
        while (progress.done.load() < 20) std::this_thread::yield();
        progress.cancelled.store(true);
      });
      Lines log;
      f.load(lib, &progress);
      cancel.join();
      lib.finishCacheWrite(false);
      cut = log.has("the load stopped short");
      if (cut) MP_CHECK(files(f, "*") == files(f, "*.txt"), "cancelled: no cache is left, nor a part of one");
    }
    MP_CHECK(cut, "a load is cancelled half way");

    // A file that cannot be read: a cache holds the whole organ or is none.
    {
      f.cache.deleteRecursively();
      f.cache.createDirectory();
      f.add(60, "not a sound at all, and longer than the head of a file would be");
      L lib;
      lib.setCachePace(always());
      const auto report = f.load(lib);
      lib.finishCacheWrite(false);
      MP_CHECK(report.failed == 1, "one file fails");
      MP_CHECK(files(f, "*") == files(f, "*.txt"), "a file that fails: no cache is left, nor a part of one");
    }
  }
};
static CacheBesideTest g_cacheBeside;

// Files of more channels than an organ's samples have, as a damaged header
// claims, among ordinary ones: each loads as it does alone, whatever its
// thread read before it.
class ManyChannelsTest final : public mp::test::Test {
public:
  ManyChannelsTest() : Test("functional.samples.many-channels", Category::Functional) {}

  void run() override {
    Folder f("mp_many_channels");
    int id = 0;
    for (const int channels : {31, 32, 33, 40, 64, 200})
      for (const int bits : {16, 24}) {
        // The stereo files take the most memory. By size on the disk the two
        // kinds mix, so one of many channels follows a stereo one in any order.
        Wav w;
        w.bits = bits;
        w.frames = 6000;
        f.add(++id, w.file(static_cast<uint32_t>(id)));
        w.channels = channels;
        w.frames = 9000 / channels;
        f.add(++id, w.file(static_cast<uint32_t>(id)));
      }
    using L = mp::SampleLibrary;
    const auto form = [](L& l) {
      l.setCacheMode(L::CacheMode::Off);
      l.setLoadSampleRate(44100.0);
    };
    L all;
    form(all);
    MP_CHECK(f.load(all, nullptr, 1).loaded == id, "every file loads");
    const auto samples = f.model.samples;
    for (const auto& [one, ref] : samples) {
      L alone;
      form(alone);
      f.model.samples = {{one, ref}};
      f.load(alone, nullptr, 1);
      const auto* const buf = alone.provider()(one);
      MP_CHECK(buf != nullptr && sameSample(buf, all.provider()(one)), "sample " + std::to_string(one) + " loads as it does alone");
    }
  }
};
static ManyChannelsTest g_manyChannels;

// Samples held as 32-bit floats are never compressed: their cache serves at
// every compression and is not written again.
class FloatCacheTest final : public mp::test::Test {
public:
  FloatCacheTest() : Test("functional.cache.float-any-compression", Category::Functional) {}

  void run() override {
    using L = mp::SampleLibrary;
    Folder f("mp_float_cache");
    for (int id = 1; id <= 9; ++id) {
      Wav w;
      w.bits = id % 3 == 0 ? 16 : 24;
      w.channels = 1 + id % 2;
      f.add(id, w.file(static_cast<uint32_t>(id)));
    }
    const std::pair<const char*, std::function<void(L&)>> choices[] = {
        {"none", [](L&) {}},
        {"Adaptive", [](L& l) { l.setCodeSamples(true); l.setCodeLevel(mp::SplitRiceLevel::Adaptive); }},
        {"Medium", [](L& l) { l.setCodeSamples(true); l.setCodeLevel(mp::SplitRiceLevel::Medium); }},
        {"lossy", [](L& l) { l.setCodeSamples(true); l.setCodeLossy(mp::LossyLevel::Light); }},
    };
    for (const auto& [was, before] : choices)
      for (const auto& [is, now] : choices) {
        const std::string what = std::string("compression ") + was + ", then " + is;
        f.cache.deleteRecursively();
        f.cache.createDirectory();
        L first, then;
        for (L* l : {&first, &then}) l->setStorage(mp::SampleStorage::Float32);
        before(first);
        now(then);
        f.load(first);
        first.finishCacheWrite(false);
        Lines log;
        MP_CHECK(f.load(then).loaded == 9, what + ": every sample loads");
        then.finishCacheWrite(false);
        MP_CHECK(then.cacheBytesRead() > 0 && !log.has("cache: saved"), what + ": the cache serves and stays: " + log.all());
        CacheBesideTest::same(f, first, then, what);
      }
  }
};
static FloatCacheTest g_floatCache;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
