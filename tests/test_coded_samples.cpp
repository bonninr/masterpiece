// Samples held compressed (#447).
//
// A sample held split Rice coded is read by the voices through two small
// windows of decoded frames each (DecodedWindow.h). What is checked here: that
// the coder keeps every count, that a voice reading coded samples plays what
// the same voice plays from plain counts, to the bit, for every storage width,
// loop, crossfade, release, vector unit and thread count, and that the sample
// cache keeps coded samples coded.
#include "MpTest.h"

#ifdef MP_TEST_HAS_SAMPLER

#include "../src/mp_sampler/SimdRun.h"
#include "../src/mp_sampler/SplitRice.h"
#include "../src/mp_sampler/VoiceEngine.h"
#ifdef MP_TEST_HAS_AUDIO
#include "../src/mp_audio/SampleLibrary.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <future>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

using mp::test::Category;

namespace {

// How a test buffer holds its counts.
enum class Width { Int16, Int24, Int16In24 };

const char* widthName(Width w) {
  switch (w) {
    case Width::Int16: return "16-bit";
    case Width::Int24: return "24-bit";
    case Width::Int16In24: return "16-bit held at 24";
  }
  return "?";
}

// A pipe-like tone: a fundamental, two partials and a little noise, so the
// coder has residuals to work on. The channels differ.
std::vector<double> toneValues(int frames, int channels, double hz, double sr, uint32_t seed) {
  std::vector<double> out(static_cast<size_t>(frames) * static_cast<size_t>(channels));
  uint32_t state = seed;
  for (int f = 0; f < frames; ++f)
    for (int c = 0; c < channels; ++c) {
      const double x = 2.0 * 3.141592653589793 * hz * f / sr + 0.4 * c;
      state = state * 1664525u + 1013904223u;
      const double noise = (static_cast<double>(state >> 8) / 16777216.0 - 0.5) * 0.002;
      out[static_cast<size_t>(f) * static_cast<size_t>(channels) + static_cast<size_t>(c)] =
          0.5 * std::sin(x) + 0.2 * std::sin(2.0 * x) + 0.1 * std::sin(3.0 * x + 1.0) + noise;
    }
  return out;
}

void putPcm24(mp::Pcm24& p, int32_t v) {
  p.b[0] = static_cast<unsigned char>(v & 0xFF);
  p.b[1] = static_cast<unsigned char>((v >> 8) & 0xFF);
  p.b[2] = static_cast<unsigned char>((v >> 16) & 0xFF);
}

// A buffer of plain counts.
mp::SampleBuffer plainBuffer(Width width, int frames, int channels, double hz, uint32_t seed) {
  const auto values = toneValues(frames, channels, hz, 48000.0, seed);
  mp::SampleBuffer b;
  b.numChannels = channels;
  b.sampleRate = 48000.0;
  b.numFrames = frames;
  if (width == Width::Int16) {
    b.pcm16.resize(values.size());
    for (size_t i = 0; i < values.size(); ++i)
      b.pcm16[i] = static_cast<int16_t>(std::lround(values[i] * 32767.0));
    b.pcmScale = 1.0f / 32767.0f;
  } else {
    b.pcm24.resize(values.size());
    for (size_t i = 0; i < values.size(); ++i) {
      const int32_t v = width == Width::Int24
                            ? static_cast<int32_t>(std::lround(values[i] * 8388607.0))
                            : static_cast<int32_t>(std::lround(values[i] * 32767.0)) * 256;
      putPcm24(b.pcm24[i], v);
    }
    b.pcmScale = 1.0f / 8388607.0f;
  }
  return b;
}

mp::SampleBuffer codedCopy(const mp::SampleBuffer& plain,
                           mp::SplitRiceLevel level = mp::SplitRiceLevel::Medium) {
  mp::SampleBuffer b = plain;
  const bool ok = mp::codeSampleBuffer(b, level);
  MP_CHECK(ok, "the buffer codes");
  return b;
}

// The vector units to compare on: the per-frame path and every unit this
// machine runs.
std::vector<mp::simd::Isa> units() {
  std::vector<mp::simd::Isa> out = {mp::simd::Isa::None};
  for (const auto isa : mp::simd::available())
    if (std::find(out.begin(), out.end(), isa) == out.end()) out.push_back(isa);
  return out;
}

// One playing of a set of voices: each starts at block 0 at its own ratio,
// and is let go at `holdBlocks`.
struct Playing {
  const mp::SampleBuffer* attack = nullptr;
  const mp::SampleBuffer* release = nullptr;  // none: the voice fades
  std::vector<double> ratios = {1.0};
  int64_t loopStart = -1, loopEnd = -1;  // -1: the buffer's own
  int loopCrossfade = 0;
  bool oneShot = false;
  double releaseCrossfadeMs = 10.0;
  bool phaseAlign = false;
  int holdBlocks = 100;
  int totalBlocks = 160;
  int threads = 0;
  int settleMs = 0;  // before the first block, for a stream to run ahead
};

struct Played {
  std::vector<float> out;  // left then right, a block at a time
  uint64_t decoded = 0;
  uint64_t vectorFrames = 0;  // rendered by the vector code
  int started = 0;
  bool glances = true;  // the table beside the voices told the truth throughout
  double seconds = 0.0;  // the rendering, wall time
};

constexpr int kBlock = 256;

// Whether the frames between two of a sample's are made from eight of them.
bool g_eightTaps = false;

Played play(const Playing& p, bool windows, mp::simd::Isa isa) {
  const int voices = static_cast<int>(p.ratios.size());
  std::vector<mp::Pipe> pipes(static_cast<size_t>(voices));
  for (int i = 0; i < voices; ++i) {
    mp::Pipe& pipe = pipes[static_cast<size_t>(i)];
    pipe.pipeId = 100 + i;
    pipe.midiNote = 60 + i;
    mp::PipeLayer layer;
    layer.layerId = 1 + i;
    mp::AttackSample a;
    a.id = 11;
    a.sample.sampleId = 1;
    a.sample.resolvedPitchHz = 220.0;
    layer.attacks.push_back(a);
    if (p.release != nullptr) {
      mp::ReleaseSample r;
      r.id = 21;
      r.sample.sampleId = 2;
      r.sample.resolvedPitchHz = 220.0;
      r.releaseCrossfadeMs = p.releaseCrossfadeMs;
      r.phaseAlign = p.phaseAlign;
      layer.releases.push_back(r);
    }
    pipe.layers.push_back(std::move(layer));
  }
  const mp::SampleBuffer* attack = p.attack;
  const mp::SampleBuffer* release = p.release;
  mp::SampleProvider provider = [attack, release](mp::Id id) -> const mp::SampleBuffer* {
    return id == 1 ? attack : id == 2 ? release : nullptr;
  };

  mp::VoiceEngine engine;
  engine.setCodedWindows(windows);
  engine.prepare(48000.0, std::max(8, voices), 2, kBlock);
  engine.setSimdIsa(isa);
  engine.setEightTaps(g_eightTaps);
  engine.setReleasePhaseAlign(p.phaseAlign);
  engine.setSampleProvider(provider);
  if (p.threads > 0) engine.setRenderThreads(p.threads, 1);

  Played result;
  for (int i = 0; i < voices; ++i) {
    mp::VoiceStart start;
    start.pipe = &pipes[static_cast<size_t>(i)];
    start.layer = &pipes[static_cast<size_t>(i)].layers[0];
    start.gain = 0.25f;
    start.ratio = p.ratios[static_cast<size_t>(i)];
    start.loopStartOverride = p.loopStart;
    start.loopEndOverride = p.loopEnd;
    start.loopCrossfadeMs = p.loopCrossfade / 48.0;
    start.oneShot = p.oneShot;
    if (engine.startVoice(start, static_cast<uint64_t>(i + 1)) >= 0) ++result.started;
  }
  if (p.settleMs > 0) std::this_thread::sleep_for(std::chrono::milliseconds(p.settleMs));

  std::vector<float> left(kBlock), right(kBlock);
  float* planes[2] = {left.data(), right.data()};
  result.out.reserve(static_cast<size_t>(p.totalBlocks) * kBlock * 2);
  const auto t0 = std::chrono::steady_clock::now();
  for (int block = 0; block < p.totalBlocks; ++block) {
    if (block == p.holdBlocks)
      for (int i = 0; i < voices; ++i) engine.noteOff(static_cast<uint64_t>(i + 1), mp::NoteRelease{});
    std::fill(left.begin(), left.end(), 0.0f);
    std::fill(right.begin(), right.end(), 0.0f);
    result.glances = result.glances && engine.glancesTrue();
    engine.render(planes, 2, kBlock);
    result.glances = result.glances && engine.glancesTrue();
    result.out.insert(result.out.end(), left.begin(), left.end());
    result.out.insert(result.out.end(), right.begin(), right.end());
  }
  result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  result.decoded = engine.blocksDecoded();
  result.vectorFrames = engine.simdFrames();
  return result;
}

double worstDifference(const std::vector<float>& a, const std::vector<float>& b) {
  if (a.size() != b.size()) return 1e30;
  double worst = 0.0;
  for (size_t i = 0; i < a.size(); ++i)
    worst = std::max(worst, static_cast<double>(std::fabs(a[i] - b[i])));
  return worst;
}

double rms(const std::vector<float>& v) {
  if (v.empty()) return 0.0;
  double acc = 0.0;
  for (float x : v) acc += static_cast<double>(x) * x;
  return std::sqrt(acc / static_cast<double>(v.size()));
}

// The same to the bit. On ARM the compiler may fuse a multiply-add in the
// per-frame reader, which the vector code does not, and a coded voice moves
// between the two at other frames: there it is within a rounding.
bool same(double worst) {
#if defined(__aarch64__) || defined(__arm__) || defined(_M_ARM64)
  return worst < 1e-6;
#else
  return worst == 0.0;
#endif
}

// A coded buffer's own counts, packed adaptively.
mp::SampleBuffer recoded(const mp::SampleBuffer& coded) {
  mp::SampleBuffer b = coded;
  if (coded.coded == nullptr) return b;  // one side of the playing is held plain
  const auto& from = *coded.coded;
  std::vector<int32_t> v(static_cast<size_t>(from.numFrames) * static_cast<size_t>(from.channels));
  auto to = std::make_shared<mp::SplitRiceStream>();
  const bool ok = mp::decodeSplitRiceFrames(from, 0, from.numFrames, v.data()) &&
                  mp::encodeSplitRice(v.data(), from.numFrames, from.channels, from.bitDepth, *to, nullptr,
                                      mp::SplitRiceLevel::Adaptive);
  MP_CHECK(ok && mp::splitRiceIsAdaptive(*to), "packs adaptively");
  b.coded = std::move(to);
  return b;
}

// Compares the playing from plain counts with the same playing from coded
// ones, as they are and packed adaptively, on every vector unit. All of them
// play side by side, each on an engine of its own: setting up its decoded
// blocks is most of the time. A streamed sample needs the disk thread in time,
// so there they take turns.
void compareAs(const std::string& what, const Playing& plainPlaying, const Playing& codedPlaying,
               const std::vector<mp::simd::Isa>& on) {
  const auto packedAttack = recoded(*codedPlaying.attack);
  mp::SampleBuffer packedRelease;
  Playing packedPlaying = codedPlaying;
  packedPlaying.attack = &packedAttack;
  if (codedPlaying.release != nullptr) {
    packedRelease = recoded(*codedPlaying.release);
    packedPlaying.release = &packedRelease;
  }
  struct Three { std::future<Played> plain, coded, packed; };
  std::vector<Three> runs;
  const auto how = codedPlaying.settleMs > 0 ? std::launch::deferred : std::launch::async;
  for (const auto isa : on)
    runs.push_back({std::async(how, play, std::cref(plainPlaying), false, isa),
                    std::async(how, play, std::cref(codedPlaying), true, isa),
                    std::async(how, play, std::cref(packedPlaying), true, isa)});
  for (size_t i = 0; i < on.size(); ++i) {
    const std::string label = what + ", " + mp::simd::isaName(on[i]) + (g_eightTaps ? ", eight taps" : "");
    const Played a = runs[i].plain.get(), b = runs[i].coded.get();
    const double worst = worstDifference(a.out, b.out);
    const double off = worstDifference(a.out, runs[i].packed.get().out);
    MP_CHECK(same(off), label + ": packed adaptively it plays what plain plays (worst difference " +
                            std::to_string(off) + ")");
    MP_CHECK(a.glances && b.glances, label + ": the table beside the voices says what they say");
    MP_CHECK(b.started == static_cast<int>(codedPlaying.ratios.size()),
             label + ": every coded voice starts");
    // Adaptive ones unpack whole blocks in their loops alone.
    const auto& attack = codedPlaying.attack->coded;
    if (attack == nullptr || !mp::splitRiceIsAdaptive(*attack))
      MP_CHECK(b.decoded > 0, label + ": the coded voices decode");
    MP_CHECK(rms(a.out) > 0.01, label + ": the note sounds");
    MP_CHECK(same(worst), label + ": coded plays what plain plays (worst difference " +
                              std::to_string(worst) + ")");
  }
}

// With four taps on every unit, and with eight on the frame-by-frame path and
// on this machine's best.
void compare(const std::string& what, const Playing& plainPlaying, const Playing& codedPlaying) {
  const auto all = units();
  compareAs(what, plainPlaying, codedPlaying, all);
  g_eightTaps = true;
  compareAs(what, plainPlaying, codedPlaying, all.size() > 2 ? std::vector{all.front(), all.back()} : all);
  g_eightTaps = false;
}

} // namespace

// Notes struck and let go at random on a small pool, so voices are taken from
// others, end and start again on several buses and threads: the table beside
// the voices, which the audio thread's passes read, says what the voices say
// after every step.
class VoiceGlancesTest final : public mp::test::Test {
public:
  VoiceGlancesTest() : Test("functional.voice.glances", Category::Functional) {}

  void run() override {
    constexpr int kPipes = 48, kBuses = 3;
    mp::SampleBuffer attack, release;
    attack.numFrames = 6000;
    release.numFrames = 2500;
    for (auto* b : {&attack, &release}) {
      b->numChannels = 2;
      b->frames.resize(static_cast<size_t>(b->numFrames) * 2 + 16);
      for (size_t k = 0; k < static_cast<size_t>(b->numFrames) * 2; ++k)
        b->frames[k] = 0.1f * std::sin(static_cast<float>(k / 2) * 0.05f);
    }
    std::vector<mp::Pipe> pipes(kPipes);
    for (int i = 0; i < kPipes; ++i) {
      mp::Pipe& pipe = pipes[static_cast<size_t>(i)];
      pipe.pipeId = 100 + i;
      pipe.midiNote = 36 + i;
      mp::PipeLayer layer;
      layer.layerId = 1 + i;
      mp::AttackSample a;
      a.id = 11;
      a.sample.sampleId = 1;
      layer.attacks.push_back(a);
      if (i % 3 != 0) {  // the others have no release of their own
        mp::ReleaseSample r;
        r.id = 21;
        r.sample.sampleId = 2;
        r.releaseCrossfadeMs = 15;
        layer.releases.push_back(r);
      }
      pipe.layers.push_back(std::move(layer));
    }
    for (const int threads : {1, 4})
      for (const bool dynamic : {false, true}) {
        const std::string label = std::to_string(threads) + (dynamic ? " threads, chunks" : " threads");
        mp::VoiceEngine engine;
        engine.prepare(48000.0, 40, 2, kBlock);
        engine.setBusCount(kBuses);
        engine.setSampleProvider([&](mp::Id id) -> const mp::SampleBuffer* { return id == 1 ? &attack : &release; });
        mp::VoiceEngine::ParallelTuning tuning = engine.parallelTuning();
        tuning.dynamic = dynamic;
        tuning.chunk = 4;
        tuning.prefetch = 4;
        engine.setParallelTuning(tuning);
        engine.setRenderThreads(threads, 1);
        std::vector<float> sound(static_cast<size_t>(kBuses * 2 * kBlock));
        float* planes[kBuses][2];
        float* const* buses[kBuses];
        for (int b = 0; b < kBuses; ++b) {
          for (int c = 0; c < 2; ++c) planes[b][c] = sound.data() + (b * 2 + c) * kBlock;
          buses[b] = planes[b];
        }
        std::mt19937 rng(3);
        uint64_t note = 0;
        int wrong = 0, most = 0;
        float demand[4];
        for (int block = 0; block < 600; ++block) {
          for (int n = static_cast<int>(rng() % 5); n > 0; --n) {
            const auto p = static_cast<size_t>(rng() % kPipes);
            mp::VoiceStart start;
            start.pipe = &pipes[p];
            start.layer = &pipes[p].layers[0];
            start.gain = 0.1f;
            start.ratio = 1.0;
            start.busIndex = static_cast<int>(p % kBuses);
            start.windIndex = static_cast<int>(p % 4);
            start.windFlowKgPerSec = 1.0f;
            start.oneShot = p % 7 == 0;
            if (p % 2 == 0) {
              start.loopStartOverride = 1000;
              start.loopEndOverride = 5000;
            }
            engine.startVoice(start, ++note);
          }
          if (note > 0)
            for (int n = static_cast<int>(rng() % 5); n > 0; --n) engine.noteOff(1 + rng() % note, mp::NoteRelease{});
          wrong += engine.glancesTrue() ? 0 : 1;
          engine.gatherWindDemand(demand, 4, 0.005);
          float drawn = 0.0f;
          for (const float d : demand) drawn += d;
          const auto phases = engine.countPhases();
          wrong += std::abs(drawn - static_cast<float>(phases.attack + phases.loop)) < 0.01f ? 0 : 1;
          std::fill(sound.begin(), sound.end(), 0.0f);
          engine.renderBuses(buses, kBuses, 2, kBlock);
          wrong += engine.glancesTrue() ? 0 : 1;
          most = std::max(most, engine.activeVoiceCount());
        }
        MP_CHECK(wrong == 0, label + ": the table and the wind's demand follow the voices, " + std::to_string(wrong) + " wrong");
        MP_CHECK(most == 40, label + ": the pool was full, " + std::to_string(most) + " voices at most");
        engine.reset();
        MP_CHECK(engine.glancesTrue(), label + ": and after a reset");
      }
  }
};
static VoiceGlancesTest g_voiceGlances;

// The coder keeps every count, at every width, and a 16-bit recording held at
// 24 bits is coded at 16 with its scale taking the eight bits back.
class CodedBufferTest final : public mp::test::Test {
public:
  CodedBufferTest() : Test("functional.samples.coded-buffer", Category::Functional) {}

  void run() override {
    for (const auto level : {mp::SplitRiceLevel::Medium, mp::SplitRiceLevel::Light, mp::SplitRiceLevel::UltraLight,
                             mp::SplitRiceLevel::Adaptive})
    for (const Width width : {Width::Int16, Width::Int24, Width::Int16In24})
      for (const int channels : {1, 2}) {
        const std::string label = std::string(level == mp::SplitRiceLevel::Medium ? "" : mp::splitRiceLevelName(level)) +
                                  (level == mp::SplitRiceLevel::Medium ? "" : ", ") +
                                  std::string(widthName(width)) + ", " + std::to_string(channels) +
                                  " channels";
        const auto plain = plainBuffer(width, 9001, channels, 220.0, 7);
        const auto coded = codedCopy(plain, level);
        MP_CHECK(coded.coded != nullptr, label + ": held coded");
        MP_CHECK(coded.pcm16.empty() && coded.pcm24.empty(), label + ": the plain counts freed");
        MP_CHECK(coded.compact(), label + ": compact");
        // Ultra light keeps first differences: a loud 16-bit tone gains nothing.
        if (!(level == mp::SplitRiceLevel::UltraLight && width == Width::Int16))
        MP_CHECK(coded.residentBytes() < plain.residentBytes(),
                 label + ": " + std::to_string(coded.residentBytes()) + " bytes against " +
                     std::to_string(plain.residentBytes()));
        if (width == Width::Int16In24) {
          MP_CHECK(coded.coded->bitDepth == 16, label + ": coded at 16 bits");
          MP_CHECK(coded.pcmScale == plain.pcmScale * 256.0f, label + ": the scale takes the bits back");
          MP_CHECK(!coded.wide(), label + ": read as 16-bit counts");
        } else {
          MP_CHECK(coded.wide() == plain.wide(), label + ": read at the width it was held at");
        }
        bool all = true;
        for (int64_t f = 0; f < plain.numFrames && all; ++f)
          for (int c = 0; c < channels; ++c)
            all = all && coded.sample(f, c) == plain.sample(f, c);
        MP_CHECK(all, label + ": every value reads back the same");
        MP_CHECK(coded.coded->data.capacity() == coded.coded->data.size(),
                 label + ": the stream holds no room it does not use");
      }

    // What it leaves alone.
    mp::SampleBuffer floats;
    floats.numFrames = 100;
    floats.frames.assign(100, 0.25f);
    MP_CHECK(!mp::codeSampleBuffer(floats) && floats.coded == nullptr,
             "float samples are left as they are");
    auto wide = plainBuffer(Width::Int16, 100, 2, 220.0, 3);
    wide.numChannels = 4;
    wide.numFrames = 50;
    MP_CHECK(!mp::codeSampleBuffer(wide) && !wide.pcm16.empty(),
             "four channels are left as they are");
  }
};
static CodedBufferTest g_codedBuffer;

// A 16-bit recording read at the default 24 bits is held at the 16 it has,
// and plays the same to the bit (#676). A 24-bit one, and 16-bit storage, are
// left as they are.
class NarrowBufferTest final : public mp::test::Test {
public:
  NarrowBufferTest() : Test("functional.samples.sixteen-held-at-sixteen", Category::Functional) {}

  void run() override {
    for (const int channels : {1, 2}) {
      const std::string label = std::to_string(channels) + " channels";
      const auto plain = plainBuffer(Width::Int16In24, 9001, channels, 220.0, 11);
      auto narrow = plain;
      MP_CHECK(mp::narrowSampleBuffer(narrow), label + ": narrowed");
      MP_CHECK(narrow.pcm24.empty() && narrow.pcm16.size() == plain.pcm24.size(),
               label + ": held as 16-bit counts");
      MP_CHECK(narrow.pcmScale == plain.pcmScale * 256.0f, label + ": the scale takes the bits back");
      MP_CHECK(narrow.residentBytes() * 3 <= plain.residentBytes() * 2 + 64,
               label + ": " + std::to_string(narrow.residentBytes()) + " bytes against " +
                   std::to_string(plain.residentBytes()));
      bool all = true;
      for (int64_t f = 0; f < plain.numFrames && all; ++f)
        for (int c = 0; c < channels; ++c) all = all && narrow.sample(f, c) == plain.sample(f, c);
      MP_CHECK(all, label + ": every value reads back the same");

      Playing a, b;
      a.attack = &plain;
      b.attack = &narrow;
      a.ratios = b.ratios = {1.0, 0.749, 1.335};
      for (const auto isa : units()) {
        const Played pa = play(a, false, isa);
        const Played pb = play(b, false, isa);
        const double worst = worstDifference(pa.out, pb.out);
        MP_CHECK(rms(pa.out) > 0.01, label + ", " + mp::simd::isaName(isa) + ": the note sounds");
        MP_CHECK(same(worst), label + ", " + mp::simd::isaName(isa) +
                                  ": plays what 24-bit plays (worst difference " +
                                  std::to_string(worst) + ")");
      }
    }
    auto wide = plainBuffer(Width::Int24, 1000, 2, 220.0, 5);
    const auto wideBytes = wide.residentBytes();
    MP_CHECK(!mp::narrowSampleBuffer(wide) && !wide.pcm24.empty() && wide.residentBytes() == wideBytes,
             "a 24-bit recording stays at 24 bits");
    auto sixteen = plainBuffer(Width::Int16, 1000, 2, 220.0, 5);
    MP_CHECK(!mp::narrowSampleBuffer(sixteen) && !sixteen.pcm16.empty(),
             "16-bit storage is left as it is");
  }
};
static NarrowBufferTest g_narrowBuffer;

// A decoder's kept blocks and a window belong to the stream they were decoded
// from, and to no other stream that later has its address: other frames coded
// into the same object read as themselves.
class CodedScratchForgetsTest final : public mp::test::Test {
public:
  CodedScratchForgetsTest() : Test("functional.samples.coded-scratch-forgets", Category::Functional) {}

  void run() override {
    std::vector<int32_t> first(9000), second(9000);
    for (size_t i = 0; i < first.size(); ++i) {
      first[i] = static_cast<int32_t>(i % 1000) - 500;
      second[i] = 700 - static_cast<int32_t>(i % 777);
    }
    mp::SplitRiceStream stream;
    MP_CHECK(mp::encodeSplitRice(first.data(), first.size(), 1, 16, stream), "the first codes");
    mp::DecodeScratch scratch;
    std::vector<unsigned char> bytes(mp::kWindowBytes, 0);
    mp::DecodedWindow window;
    window.data = bytes.data();
    MP_CHECK(mp::holdFrames(window, stream, 5000, 5010, scratch), "a window holds the first");
    MP_CHECK(mp::codedValue(stream, nullptr, nullptr, 100, 0, scratch) == first[100],
             "the scratch reads the first");
    MP_CHECK(window.value(5005, 0) == first[5005], "and so does the window");

    MP_CHECK(mp::encodeSplitRice(second.data(), second.size(), 1, 16, stream),
             "the second codes into the same stream");
    MP_CHECK(!window.holds(&stream, 5000, 5010), "the window no longer holds it");
    MP_CHECK(mp::codedValue(stream, &window, nullptr, 5005, 0, scratch) == second[5005],
             "the window's frame is read as the second");
    MP_CHECK(mp::codedValue(stream, nullptr, nullptr, 100, 0, scratch) == second[100],
             "the scratch's block is read as the second");
  }
};
static CodedScratchForgetsTest g_codedScratchForgets;

// A voice with no windows to read a coded sample through does not start: the
// pool was made for plain samples.
class CodedNeedsWindowsTest final : public mp::test::Test {
public:
  CodedNeedsWindowsTest() : Test("functional.voice.coded-needs-windows", Category::Functional) {}

  void run() override {
    const auto coded = codedCopy(plainBuffer(Width::Int16, 4000, 1, 220.0, 1));
    Playing p;
    p.attack = &coded;
    p.oneShot = true;
    p.totalBlocks = 4;
    const Played without = play(p, false, mp::simd::Isa::None);
    MP_CHECK(without.started == 0, "without windows the coded voice does not start");
    MP_CHECK(rms(without.out) == 0.0, "and nothing sounds");
    const Played with = play(p, true, mp::simd::Isa::None);
    MP_CHECK(with.started == 1 && rms(with.out) > 0.01, "with windows it sounds");
  }
};
static CodedNeedsWindowsTest g_codedNeedsWindows;

// Held notes on looped samples: short loops that cross a block of the coder,
// long ones, one that ends on the file's last frame, with and without a
// crossfade at the wrap, at four speeds at once.
class CodedLoopsTest final : public mp::test::Test {
public:
  CodedLoopsTest() : Test("functional.voice.coded-loops", Category::Functional) {}

  void run() override {
    struct Loop { int64_t start, end; const char* name; };
    const Loop loops[] = {
        {4000, 4200, "a short loop across a coder block"},
        {1000, 15000, "a long loop"},
        {10000, 20000, "a loop to the last frame"},
    };
    for (const Width width : {Width::Int16, Width::Int24, Width::Int16In24})
      for (const int channels : {1, 2}) {
        const auto plain = plainBuffer(width, 20000, channels, 220.0, 11);
        const auto coded = codedCopy(plain);
        for (const auto& loop : loops)
          for (const int xfade : {0, 64}) {
            Playing a;
            a.attack = &plain;
            a.ratios = {1.0, 0.7491, 1.4983, 2.17};
            a.loopStart = loop.start;
            a.loopEnd = loop.end;
            a.loopCrossfade = xfade;
            a.holdBlocks = 300;
            a.totalBlocks = 340;
            Playing b = a;
            b.attack = &coded;
            compare(std::string(widthName(width)) + ", " + std::to_string(channels) + " ch, " +
                        loop.name + ", crossfade " + std::to_string(xfade),
                    a, b);
          }
      }
  }
};
static CodedLoopsTest g_codedLoops;

// A note let go into its release sample: the attack coded, the release
// coded, both, with the release in phase with the attack and without, and
// with no crossfade.
class CodedReleasesTest final : public mp::test::Test {
public:
  CodedReleasesTest() : Test("functional.voice.coded-releases", Category::Functional) {}

  void run() override {
    for (const Width width : {Width::Int16, Width::Int24, Width::Int16In24})
      for (const int channels : {1, 2}) {
        auto attackPlain = plainBuffer(width, 20000, channels, 220.0, 21);
        attackPlain.loopStart = 6000;
        attackPlain.loopEnd = 18000;
        const auto releasePlain = plainBuffer(width, 9000, channels, 220.0, 22);
        auto attackCoded = codedCopy(attackPlain);
        const auto releaseCoded = codedCopy(releasePlain);
        struct Mix { bool attack, release; const char* name; };
        const Mix mixes[] = {
            {true, true, "both coded"},
            {true, false, "the attack coded"},
            {false, true, "the release coded"},
        };
        for (const auto& mix : mixes)
          for (const bool align : {false, true})
            for (const double xfadeMs : {10.0, 0.0}) {
              Playing a;
              a.attack = &attackPlain;
              a.release = &releasePlain;
              a.ratios = {1.0, 0.7491, 1.4983};
              a.phaseAlign = align;
              a.releaseCrossfadeMs = xfadeMs;
              a.holdBlocks = 90;
              a.totalBlocks = 140;
              Playing b = a;
              b.attack = mix.attack ? &attackCoded : &attackPlain;
              b.release = mix.release ? &releaseCoded : &releasePlain;
              compare(std::string(widthName(width)) + ", " + std::to_string(channels) +
                          " ch, " + mix.name + (align ? ", in phase" : "") +
                          ", crossfade " + std::to_string(static_cast<int>(xfadeMs)) + " ms",
                      a, b);
            }
        // Let go during the attack, before the loop: the release crossfade
        // reads the attack where it has not looped yet.
        Playing early;
        early.attack = &attackPlain;
        early.release = &releasePlain;
        early.ratios = {1.0, 1.4983};
        early.phaseAlign = true;
        early.holdBlocks = 3;
        early.totalBlocks = 60;
        Playing earlyCoded = early;
        earlyCoded.attack = &attackCoded;
        earlyCoded.release = &releaseCoded;
        compare(std::string(widthName(width)) + ", " + std::to_string(channels) +
                    " ch, let go during the attack",
                early, earlyCoded);
        // The levels read by groups: only the groups the match reads are
        // unpacked, wherever in the attack or the loop the key is let go.
        for (const auto level : {mp::SplitRiceLevel::Adaptive, mp::SplitRiceLevel::UltraLight}) {
          const auto attackGroups = codedCopy(attackPlain, level), releaseGroups = codedCopy(releasePlain, level);
          for (const int hold : {1, 3, 16, 24, 70}) {
            Playing by = early;
            by.holdBlocks = hold;
            by.totalBlocks = hold + 50;
            Playing byGroups = by;
            byGroups.attack = &attackGroups;
            byGroups.release = &releaseGroups;
            compare(std::string(widthName(width)) + ", " + std::to_string(channels) + " ch, " +
                        (level == mp::SplitRiceLevel::Adaptive ? "adaptive" : "by groups") + ", let go at block " +
                        std::to_string(hold),
                    by, byGroups);
          }
        }
      }
  }
};
static CodedReleasesTest g_codedReleases;

// A note let go into a release held at another width than its attack: a
// 16-bit attack is held at 16 bits and its 24-bit release at 24 (#678), and
// the attack under the crossfade was read as if it were held as the release
// is. Kassel-Niederzwehren on 0.9.0 crashed on the first key let go (#565).
// The crossfade plays what it plays with both held at 24 bits.
class ReleaseOtherWidthTest final : public mp::test::Test {
public:
  ReleaseOtherWidthTest() : Test("functional.voice.release-other-width", Category::Functional) {}

  void run() override {
    for (const int channels : {1, 2})
      for (const bool attack16 : {true, false}) {
        auto attack16Buf = plainBuffer(Width::Int16, 20000, channels, 220.0, 41);
        auto attack24Buf = plainBuffer(Width::Int16In24, 20000, channels, 220.0, 41);
        const auto release16Buf = plainBuffer(Width::Int16, 9000, channels, 220.0, 42);
        const auto release24Buf = plainBuffer(Width::Int16In24, 9000, channels, 220.0, 42);
        for (auto* b : {&attack16Buf, &attack24Buf}) {
          b->loopStart = 6000;
          b->loopEnd = 18000;
        }
        for (const auto isa : units()) {
          const std::string label = std::string(attack16 ? "16-bit attack, 24-bit release" : "24-bit attack, 16-bit release") +
                                    ", " + std::to_string(channels) + " ch, " + mp::simd::isaName(isa);
          Playing mixed;
          mixed.attack = attack16 ? &attack16Buf : &attack24Buf;
          mixed.release = attack16 ? &release24Buf : &release16Buf;
          mixed.ratios = {1.0, 0.7491, 1.4983};
          mixed.releaseCrossfadeMs = 20.0;
          mixed.holdBlocks = 90;
          mixed.totalBlocks = 140;
          Playing even = mixed;
          even.attack = &attack24Buf;
          even.release = &release24Buf;
          const Played a = play(mixed, false, isa);
          const Played b = play(even, false, isa);
          MP_CHECK(a.started == 3, label + ": the voices start");
          // 16 bits scaled by 1/32767 against the same counts at 24 bits
          // scaled by 1/8388607: a few parts in a million.
          const double worst = worstDifference(a.out, b.out);
          MP_CHECK(worst < 1e-4, label + ": the crossfade plays as with both at 24 bits, worst " +
                                     std::to_string(worst));
          MP_CHECK(rms(a.out) > 0.01, label + ": and it sounds");
          // The crossfade goes to the vector code whatever each side is held at.
          MP_CHECK(a.vectorFrames == b.vectorFrames,
                   label + ": as much of it in vector code as with both at 24 bits, " +
                       std::to_string(a.vectorFrames) + " frames against " + std::to_string(b.vectorFrames));
          // And with one side coded, or both, it plays the same.
          const auto attackCoded = codedCopy(*mixed.attack);
          const auto releaseCoded = codedCopy(*mixed.release);
          for (const int coded : {1, 2, 3}) {
            Playing c = mixed;
            if ((coded & 1) != 0) c.attack = &attackCoded;
            if ((coded & 2) != 0) c.release = &releaseCoded;
            const Played d = play(c, true, isa);
            const double off = worstDifference(a.out, d.out);
            const std::string which = coded == 1 ? "attack coded" : coded == 2 ? "release coded" : "both coded";
            MP_CHECK(same(off), label + ", " + which + ": plays what plain plays, worst " + std::to_string(off));
          }
        }
      }
  }
};
static ReleaseOtherWidthTest g_releaseOtherWidth;

// Many voices across the render threads, each thread with its own decoder.
class CodedThreadsTest final : public mp::test::Test {
public:
  CodedThreadsTest() : Test("functional.voice.coded-threads", Category::Functional) {}

  void run() override {
    auto attackPlain = plainBuffer(Width::Int24, 20000, 2, 220.0, 31);
    attackPlain.loopStart = 6000;
    attackPlain.loopEnd = 18000;
    const auto releasePlain = plainBuffer(Width::Int24, 9000, 2, 220.0, 32);
    const auto attackCoded = codedCopy(attackPlain);
    const auto releaseCoded = codedCopy(releasePlain);
    Playing a;
    a.attack = &attackPlain;
    a.release = &releasePlain;
    a.ratios.clear();
    for (int i = 0; i < 24; ++i) a.ratios.push_back(0.6 + 0.071 * i);
    a.loopCrossfade = 64;
    a.phaseAlign = true;
    a.holdBlocks = 60;
    a.totalBlocks = 110;
    a.threads = 3;
    Playing b = a;
    b.attack = &attackCoded;
    b.release = &releaseCoded;
    compare("24 voices on 3 threads", a, b);
  }
};
static CodedThreadsTest g_codedThreads;

// What playing from coded samples costs against playing from plain ones: 256
// voices on one thread, each held two seconds on a long loop and let go into
// a release, at each storage width. Prints the render time of each and the
// blocks decoded against the blocks the voices play through.
class CodedPlaybackPerfTest final : public mp::test::Test {
public:
  CodedPlaybackPerfTest() : Test("perf.voice.coded-playback", Category::Perf) {}

  void run() override {
    const auto isa = units().back();
    for (const Width width : {Width::Int16, Width::Int24, Width::Int16In24}) {
      auto attackPlain = plainBuffer(width, 96000, 2, 220.0, 41);
      attackPlain.loopStart = 24000;
      attackPlain.loopEnd = 95000;
      const auto releasePlain = plainBuffer(width, 48000, 2, 220.0, 42);
      const auto attackCoded = codedCopy(attackPlain);
      const auto releaseCoded = codedCopy(releasePlain);
      const auto attackLight = codedCopy(attackPlain, mp::SplitRiceLevel::Light);
      const auto releaseLight = codedCopy(releasePlain, mp::SplitRiceLevel::Light);
      const auto attackUltra = codedCopy(attackPlain, mp::SplitRiceLevel::UltraLight);
      const auto releaseUltra = codedCopy(releasePlain, mp::SplitRiceLevel::UltraLight);
      Playing a;
      a.attack = &attackPlain;
      a.release = &releasePlain;
      a.ratios.clear();
      for (int i = 0; i < 256; ++i) a.ratios.push_back(0.5 + 1.5 * i / 255.0);
      a.loopCrossfade = 64;
      a.holdBlocks = 375;
      a.totalBlocks = 563;
      Playing b = a;
      b.attack = &attackCoded;
      b.release = &releaseCoded;
      Playing c = a;
      c.attack = &attackLight;
      c.release = &releaseLight;
      Playing u = a;
      u.attack = &attackUltra;
      u.release = &releaseUltra;
      const Played plain = play(a, false, isa);
      const Played coded = play(b, true, isa);
      const Played light = play(c, true, isa);
      const Played ultra = play(u, true, isa);
      // The blocks of the coder each voice reads through, at its ratio.
      double through = 0.0;
      for (const double r : a.ratios)
        through += r * kBlock * a.totalBlocks / static_cast<double>(mp::kSplitRiceBlockFrames);
      std::printf("    %s, %s: plain %.0f ms, coded %.0f ms (%.2fx); %llu blocks decoded, %.0f played through\n",
                  widthName(width), mp::simd::isaName(isa), plain.seconds * 1e3, coded.seconds * 1e3,
                  coded.seconds / plain.seconds, static_cast<unsigned long long>(coded.decoded), through);
      std::printf("    %s, light: %.0f ms (%.2fx), %zu bytes against %zu coded and %zu plain\n", widthName(width),
                  light.seconds * 1e3, light.seconds / plain.seconds, attackLight.residentBytes(),
                  attackCoded.residentBytes(), attackPlain.residentBytes());
      std::printf("    %s, ultra light: %.0f ms (%.2fx), %zu bytes\n", widthName(width), ultra.seconds * 1e3,
                  ultra.seconds / plain.seconds, attackUltra.residentBytes());
      MP_CHECK(same(worstDifference(plain.out, ultra.out)), std::string(widthName(width)) + ": ultra light plays what plain plays");
      MP_CHECK(coded.started == 256, std::string(widthName(width)) + ": every coded voice starts");
      MP_CHECK(same(worstDifference(plain.out, light.out)),
               std::string(widthName(width)) + ": light plays what plain plays");
      MP_CHECK(same(worstDifference(plain.out, coded.out)),
               std::string(widthName(width)) + ": coded plays what plain plays");
    }

    // A fade of 80 ms on every pass of a tenth of a second's loop, the most a
    // compact definition asks of a treble pipe: every voice decodes the frames
    // before its loop's start as well as the loop.
    for (const Width width : {Width::Int16, Width::Int24}) {
      auto attackPlain = plainBuffer(width, 24000, 2, 220.0, 41);
      attackPlain.loopStart = 12000;
      attackPlain.loopEnd = 16800;
      const auto attackCoded = codedCopy(attackPlain);
      Playing a;
      a.attack = &attackPlain;
      a.ratios.clear();
      for (int i = 0; i < 256; ++i) a.ratios.push_back(0.9 + 0.2 * i / 255.0);
      a.holdBlocks = 750;
      a.totalBlocks = 751;
      Playing b = a;
      b.attack = &attackCoded;
      Playing af = a, bf = b;
      af.loopCrossfade = 3840;
      bf.loopCrossfade = 3840;
      const Played plainHard = play(a, false, isa);
      const Played plainFade = play(af, false, isa);
      const Played codedHard = play(b, true, isa);
      const Played codedFade = play(bf, true, isa);
      std::printf("    %s, 80 ms fade on a 0.1 s loop: plain %.0f ms, faded %.0f ms; coded %.0f ms, "
                  "faded %.0f ms; %llu blocks decoded, %llu faded\n",
                  widthName(width), plainHard.seconds * 1e3, plainFade.seconds * 1e3,
                  codedHard.seconds * 1e3, codedFade.seconds * 1e3,
                  static_cast<unsigned long long>(codedHard.decoded),
                  static_cast<unsigned long long>(codedFade.decoded));
      MP_CHECK(same(worstDifference(plainFade.out, codedFade.out)),
               std::string(widthName(width)) + ": a coded fade plays what a plain one plays");
    }
  }
};
static CodedPlaybackPerfTest g_codedPlaybackPerf;

// The choices of the compression box side by side (#1343): for each, at 16
// and 24 bits, how many times smaller the samples are held and what 256
// voices cost to render against plain samples and against Medium compression,
// the median of three playings each. Adaptive and Medium have to stay lighter
// on the processor than the level above them, and each has to hold its size.
class CompressPresetsPerfTest final : public mp::test::Test {
public:
  CompressPresetsPerfTest() : Test("perf.voice.compress-presets", Category::Perf) {}

  void run() override {
    struct Choice {
      const char* name;
      mp::SplitRiceLevel level;
      mp::LossyLevel lossy;
      // The least size gain on this synthetic tone, at 16 and 24 bits: 90 %
      // of what each level reaches on it, a guard against a regression. The
      // box's text holds on recordings: Alessandria's demo reaches 1.41x and
      // 1.95x with Light, 2.56x and 2.99x with Medium, 3.22x and 3.74x with
      // Maximum.
      double leastSmaller16, leastSmaller24;
    };
    static constexpr Choice kChoices[] = {
        {"Adaptive compression", mp::SplitRiceLevel::Adaptive, mp::LossyLevel::None, 1.15, 1.05},
        {"Medium compression", mp::SplitRiceLevel::Light, mp::LossyLevel::None, 1.7, 1.3},
        {"Maximum compression", mp::SplitRiceLevel::Medium, mp::LossyLevel::None, 1.8, 1.35},
        {"Lossy light", mp::SplitRiceLevel::Medium, mp::LossyLevel::Light, 2.05, 2.7},
        {"Lossy max", mp::SplitRiceLevel::Medium, mp::LossyLevel::Max, 2.4, 3.1},
    };
    const auto isa = units().back();
    auto median = [](const Playing& p, bool windows, mp::simd::Isa unit) {
      double t[3];
      for (double& s : t) s = play(p, windows, unit).seconds;
      std::sort(std::begin(t), std::end(t));
      return t[1];
    };
    for (const Width width : {Width::Int16, Width::Int24}) {
      auto attackPlain = plainBuffer(width, 96000, 2, 220.0, 41);
      attackPlain.loopStart = 24000;
      attackPlain.loopEnd = 95000;
      const auto releasePlain = plainBuffer(width, 48000, 2, 220.0, 42);
      Playing a;
      a.attack = &attackPlain;
      a.release = &releasePlain;
      a.ratios.clear();
      for (int i = 0; i < 256; ++i) a.ratios.push_back(0.5 + 1.5 * i / 255.0);
      a.loopCrossfade = 64;
      a.holdBlocks = 375;
      a.totalBlocks = 563;
      const double plainSeconds = median(a, false, isa);
      const double plainBytes = static_cast<double>(attackPlain.residentBytes() + releasePlain.residentBytes());
      constexpr size_t kCount = std::size(kChoices);
      double seconds[kCount] = {}, smaller[kCount] = {};
      for (size_t i = 0; i < kCount; ++i) {
        const Choice& c = kChoices[i];
        mp::SampleBuffer attack = attackPlain, release = releasePlain;
        MP_CHECK(mp::codeSampleBuffer(attack, c.level, c.lossy) && mp::codeSampleBuffer(release, c.level, c.lossy),
                 std::string(c.name) + ": the buffers code");
        Playing b = a;
        b.attack = &attack;
        b.release = &release;
        seconds[i] = median(b, true, isa);
        smaller[i] = plainBytes / static_cast<double>(attack.residentBytes() + release.residentBytes());
      }
      for (size_t i = 0; i < kCount; ++i) {
        const Choice& c = kChoices[i];
        std::printf("    | %s | %s | %.2fx smaller | CPU %.2fx plain | %.2f of Medium |\n", c.name,
                    widthName(width), smaller[i], seconds[i] / plainSeconds, seconds[i] / seconds[1]);
        const double least = width == Width::Int16 ? c.leastSmaller16 : c.leastSmaller24;
        MP_CHECK(smaller[i] >= least, std::string(c.name) + ", " + widthName(width) + ": " +
                                                   std::to_string(smaller[i]) + "x smaller, under " +
                                                   std::to_string(least) + "x");
      }
      // Each lighter level is there for the processor time it saves; 10 %
      // of slack for a busy machine.
      MP_CHECK(seconds[0] < 1.1 * seconds[1], std::string(widthName(width)) + ": Adaptive costs no more than Medium");
      MP_CHECK(seconds[1] < 1.1 * seconds[2], std::string(widthName(width)) + ": Medium costs no more than Maximum");
    }
  }
};
static CompressPresetsPerfTest g_compressPresetsPerf;

// A sample whose head is resident and whose rest streams from the disk: the
// head coded, the rest arriving as it does for any sample.
class CodedStreamingTest final : public mp::test::Test {
public:
  CodedStreamingTest() : Test("functional.voice.coded-streaming", Category::Functional) {}

  void run() override {
    for (const Width width : {Width::Int16, Width::Int24})
      for (const int channels : {1, 2}) {
        const auto whole = plainBuffer(width, 30000, channels, 220.0, 41);
        auto all = std::make_shared<std::vector<float>>(
            static_cast<size_t>(whole.numFrames) * static_cast<size_t>(channels));
        for (int64_t f = 0; f < whole.numFrames; ++f)
          for (int c = 0; c < channels; ++c)
            (*all)[static_cast<size_t>(f) * static_cast<size_t>(channels) +
                   static_cast<size_t>(c)] = whole.sample(f, c);
        // The head: the first 5000 frames, the rest from the "disk".
        mp::SampleBuffer head = whole;
        head.numFrames = 5000;
        if (width == Width::Int16)
          head.pcm16.resize(static_cast<size_t>(5000 * channels));
        else
          head.pcm24.resize(static_cast<size_t>(5000 * channels));
        auto tail = std::make_shared<mp::SampleTail>();
        tail->totalFrames = whole.numFrames;
        const int fileChannels = channels;
        tail->read = [all, fileChannels](int64_t start, int n, float* dest, int ch) -> int64_t {
          for (int f = 0; f < n; ++f)
            for (int c = 0; c < ch; ++c) {
              const size_t idx = static_cast<size_t>(start + f) * static_cast<size_t>(fileChannels) +
                                 static_cast<size_t>(std::min(c, fileChannels - 1));
              dest[static_cast<size_t>(f) * static_cast<size_t>(ch) + static_cast<size_t>(c)] =
                  idx < all->size() ? (*all)[idx] : 0.0f;
            }
          return n;
        };
        head.tail = tail;
        const auto headCoded = codedCopy(head);
        MP_CHECK(headCoded.streams(), "the coded head still streams");
        Playing a;
        a.attack = &head;
        a.oneShot = true;
        a.ratios = {1.0};
        a.holdBlocks = 1000;
        a.totalBlocks = 100;
        a.settleMs = 150;
        Playing b = a;
        b.attack = &headCoded;
        compare(std::string(widthName(width)) + ", " + std::to_string(channels) +
                    " ch, a streamed sample",
                a, b);
      }
  }
};
static CodedStreamingTest g_codedStreaming;

#ifdef MP_TEST_HAS_AUDIO

namespace {

void writeWav(const juce::File& file, int frames, int channels, int bits, double sr) {
  file.getParentDirectory().createDirectory();
  file.deleteFile();
  juce::WavAudioFormat format;
  std::unique_ptr<juce::FileOutputStream> os(file.createOutputStream());
  MP_CHECK(os != nullptr, "the wav file is writable");
  juce::StringPairArray meta;
  meta.set("NumSampleLoops", "1");
  meta.set("Loop0Start", "1000");
  meta.set("Loop0End", "4000");
  std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(
      os.release(), sr, static_cast<unsigned>(channels), bits, meta, 0));
  MP_CHECK(writer != nullptr, "the wav writer is made");
  juce::AudioBuffer<float> buf(channels, frames);
  for (int c = 0; c < channels; ++c)
    for (int i = 0; i < frames; ++i)
      buf.setSample(c, i, static_cast<float>(0.5 * std::sin(2.0 * 3.141592653589793 * 130.81 * i / sr +
                                                            0.3 * c)));
  writer->writeFromAudioSampleBuffer(buf, 0, frames);
}

} // namespace

// The loader codes what it reads, the cache keeps it coded, and a load with
// compression off never reads a coded cache.
class CodedCacheTest final : public mp::test::Test {
public:
  CodedCacheTest() : Test("functional.samples.coded-cache", Category::Functional) {}

  void run() override {
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory)
                          .getChildFile("mp_coded_cache");
    root.deleteRecursively();
    root.createDirectory();
    const auto cacheDir = root.getChildFile("cache");
    cacheDir.createDirectory();

    mp::OrganModel model;
    int id = 1;
    for (const int bits : {16, 24})
      for (const int channels : {1, 2}) {
        const auto name = "s" + std::to_string(id) + ".wav";
        writeWav(root.getChildFile(name), 9600, channels, bits, 48000.0);
        mp::SampleRef ref;
        ref.sampleId = id;
        ref.fileName = name;
        model.samples[id] = ref;
        ++id;
      }
    const int count = id - 1;

    struct Load {
      std::unique_ptr<mp::SampleLibrary> lib;
      int loaded = 0;
    };
    const auto load = [&](bool code, mp::SampleStorage storage) {
      Load out;
      out.lib = std::make_unique<mp::SampleLibrary>();
      out.lib->setLoadThreads(1);
      out.lib->setStorage(storage);
      out.lib->setCodeSamples(code);
      out.lib->setCacheDir(cacheDir.getFullPathName().toStdString());
      out.lib->setCacheMode(mp::SampleLibrary::CacheMode::Single);
      out.lib->setCacheIdentity("coded", "stamp");
      mp::LoadProgress progress;
      progress.resetBudget(0);
      const auto report = out.lib->loadAll(model, root.getFullPathName().toStdString(), 0,
                                           mp::LoopSelection::Longest, &progress);
      out.loaded = report.loaded;
      return out;
    };

    for (const auto storage : {mp::SampleStorage::Int16, mp::SampleStorage::Int24}) {
      const std::string label = storage == mp::SampleStorage::Int16 ? "16-bit" : "24-bit";
      cacheDir.deleteRecursively();
      cacheDir.createDirectory();

      // Plain, for the values to compare against.
      Load plain = load(false, storage);
      MP_CHECK(plain.loaded == count, label + ": the samples load plain");
      MP_CHECK(plain.lib->codedCount() == 0, label + ": none held coded");
      // Its cache write finished before the folder goes: one still running
      // on a slow runner failed the coded load's write after it.
      plain.lib->finishCacheWrite(false);
      cacheDir.deleteRecursively();
      cacheDir.createDirectory();

      // Coded, from the files: the cache is written coded.
      Load first = load(true, storage);
      MP_CHECK(first.loaded == count, label + ": the samples load coded");
      MP_CHECK(first.lib->codedCount() == static_cast<size_t>(count), label + ": all held coded");
      MP_CHECK(first.lib->cacheBytesRead() == 0, label + ": none from a cache");
      MP_CHECK(first.lib->residentBytes() < plain.lib->residentBytes(),
               label + ": " + std::to_string(first.lib->residentBytes()) + " bytes against " +
                   std::to_string(plain.lib->residentBytes()));
      first.lib->finishCacheWrite(false);

      // Coded again: from the cache, still coded, the same values.
      Load second = load(true, storage);
      MP_CHECK(second.loaded == count, label + ": the samples are there");
      MP_CHECK(second.lib->cacheBytesRead() > 0, label + ": they come from the cache");
      MP_CHECK(second.lib->codedCount() == static_cast<size_t>(count),
               label + ": and they are still coded");
      auto plainOf = plain.lib->provider();
      auto codedOf = second.lib->provider();
      for (int s = 1; s <= count; ++s) {
        const mp::SampleBuffer* p = plainOf(s);
        const mp::SampleBuffer* c = codedOf(s);
        MP_CHECK(p != nullptr && c != nullptr, label + ": sample " + std::to_string(s) + " is resident");
        if (p == nullptr || c == nullptr) continue;
        MP_CHECK(c->coded != nullptr, label + ": sample " + std::to_string(s) + " is coded");
        MP_CHECK(p->numFrames == c->numFrames && p->loopStart == c->loopStart &&
                     p->loopEnd == c->loopEnd,
                 label + ": the same length and loop");
        bool all = true;
        for (int64_t f = 0; f < p->numFrames && all; ++f)
          for (int ch = 0; ch < p->numChannels; ++ch) all = all && p->sample(f, ch) == c->sample(f, ch);
        MP_CHECK(all, label + ": sample " + std::to_string(s) + " reads the same values");
      }
      second.lib->finishCacheWrite(false);

      // Compression off: the coded cache is not read.
      Load off = load(false, storage);
      MP_CHECK(off.loaded == count, label + ": the samples load plain again");
      MP_CHECK(off.lib->cacheBytesRead() == 0, label + ": the coded cache is not read");
      MP_CHECK(off.lib->codedCount() == 0, label + ": and nothing is coded");
      off.lib->finishCacheWrite(false);
    }
    root.deleteRecursively();
  }
};
static CodedCacheTest g_codedCache;

// Loaded at the default width, a 16-bit file is held at 16 bits and a 24-bit
// one at 24, each bit-for-bit what its file holds, from the files and from
// the cache (#676).
class HeldAsRecordedTest final : public mp::test::Test {
public:
  HeldAsRecordedTest() : Test("functional.samples.held-as-recorded", Category::Functional) {}

  void run() override {
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory)
                          .getChildFile("mp_held_as_recorded");
    root.deleteRecursively();
    root.createDirectory();
    const auto cacheDir = root.getChildFile("cache");
    cacheDir.createDirectory();

    mp::OrganModel model;
    const int bitsOf[] = {0, 16, 16, 24};
    const int channelsOf[] = {0, 1, 2, 2};
    for (int id = 1; id <= 3; ++id) {
      const auto name = "s" + std::to_string(id) + ".wav";
      writeWav(root.getChildFile(name), 9600, channelsOf[id], bitsOf[id], 48000.0);
      mp::SampleRef ref;
      ref.sampleId = id;
      ref.fileName = name;
      model.samples[id] = ref;
    }
    const auto load = [&](mp::SampleStorage storage, bool cache) {
      auto lib = std::make_unique<mp::SampleLibrary>();
      lib->setLoadThreads(1);
      lib->setStorage(storage);
      if (cache) {
        lib->setCacheDir(cacheDir.getFullPathName().toStdString());
        lib->setCacheMode(mp::SampleLibrary::CacheMode::Single);
        lib->setCacheIdentity("held", "stamp");
      }
      mp::LoadProgress progress;
      progress.resetBudget(0);
      const auto report = lib->loadAll(model, root.getFullPathName().toStdString(), 0,
                                       mp::LoopSelection::Longest, &progress);
      MP_CHECK(report.loaded == 3, "the samples load");
      return lib;
    };

    // The decoder's floats, which are exactly what each file holds.
    const auto exact = load(mp::SampleStorage::Float32, false);
    const auto check = [&](const mp::SampleLibrary& lib, const std::string& from) {
      auto of = lib.provider();
      auto exactOf = exact->provider();
      for (int id = 1; id <= 3; ++id) {
        const std::string label = from + ", " + std::to_string(bitsOf[id]) + "-bit " +
                                  std::to_string(channelsOf[id]) + " channel(s)";
        const mp::SampleBuffer* b = of(id);
        const mp::SampleBuffer* e = exactOf(id);
        MP_CHECK(b != nullptr && e != nullptr, label + ": resident");
        if (b == nullptr || e == nullptr) continue;
        if (bitsOf[id] == 16)
          MP_CHECK(!b->pcm16.empty() && b->pcm24.empty(), label + ": held at 16 bits");
        else
          MP_CHECK(!b->pcm24.empty() && b->pcm16.empty(), label + ": held at 24 bits");
        bool all = b->numFrames == e->numFrames;
        for (int64_t f = 0; f < b->numFrames && all; ++f)
          for (int c = 0; c < b->numChannels; ++c) all = all && b->sample(f, c) == e->sample(f, c);
        MP_CHECK(all, label + ": bit-for-bit what the file holds");
      }
    };

    const auto first = load(mp::SampleStorage::Int24, true);
    check(*first, "from the files");
    first->finishCacheWrite(false);
    const auto second = load(mp::SampleStorage::Int24, true);
    MP_CHECK(second->cacheBytesRead() > 0, "the second load reads the cache");
    check(*second, "from the cache");
    second->finishCacheWrite(false);
    root.deleteRecursively();
  }
};
static HeldAsRecordedTest g_heldAsRecorded;

#endif  // MP_TEST_HAS_AUDIO

#endif  // MP_TEST_HAS_SAMPLER
