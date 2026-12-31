// Tails that read between their frames at the same places (RunClock): added up
// as they are stored, and the sum read between its frames once. The order a
// thread takes its visits in is checked alone; then the same playing goes
// through the engine with every tail read by itself and with the shared
// reading, and sounds the same: every way a sample is held, block sizes,
// threads, the wind's darkening, the meters and tails that end early.
#include "MpTest.h"

#ifdef MP_TEST_HAS_SAMPLER

#include "../src/mp_sampler/SimdRun.h"
#include "../src/mp_sampler/SplitRice.h"
#include "../src/mp_sampler/TailsAhead.h"
#include "../src/mp_sampler/VoiceEngine.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace {

using mp::test::Category;

constexpr double kRate = 48000.0;
constexpr double kPi = 3.141592653589793;

// --- the order of the visits -----------------------------------------------------

class ClockOrderTest final : public mp::test::Test {
public:
  ClockOrderTest() : Test("functional.voice.clock-order", Category::Functional) {}

  void run() override {
    std::mt19937 random(3);
    const auto order = std::make_unique<mp::ClockOrder>();
    std::vector<mp::TailRun> runs(mp::ClockOrder::kMost);
    std::vector<uint32_t> spans(runs.size());
    bool once = true, together = true, right = true, few = true, asCame = true;
    int shared = 0, apart = 0;
    for (int round = 0; round < 400; ++round) {
      const size_t count = round < 4 ? static_cast<size_t>(round) : 1 + random() % mp::ClockOrder::kMost;
      // From one clock for all to one for each.
      const unsigned kinds = round % 5 == 0 ? 1u : 1u + random() % static_cast<unsigned>(count + 1);
      const auto clockOf = [&](size_t i) { return runs[i].form != mp::TailRun::Form::None && runs[i].step != 0; };
      const auto same = [&](size_t a, size_t b) {
        return clockOf(a) && clockOf(b) && runs[a].step == runs[b].step && runs[a].part == runs[b].part &&
               runs[a].channels == runs[b].channels && spans[a] == spans[b];
      };
      order->clear();
      for (size_t i = 0; i < count; ++i) {
        const unsigned k = random() % kinds;
        mp::TailRun& r = runs[i];
        r = mp::TailRun{};
        r.form = k % 7 == 6 ? mp::TailRun::Form::None : mp::TailRun::Form::I24;
        r.step = 1073741824u + 1000u * (k / 4);
        r.part = 77u * (k / 2 % 2);
        r.channels = static_cast<uint8_t>(1 + k % 2);
        spans[i] = k % 3 == 0 ? 1792u : (200u << 16 | 1792u);
        order->add(i, clockOf(i) ? &r : nullptr, spans[i]);
      }
      const bool any = order->sort(count);
      std::vector<int> seen(count, 0);
      for (size_t i = 0; i < count; ++i) {
        once = once && order->at[i] < count && ++seen[order->at[i]] == 1;
        if (!once) break;
      }
      MP_CHECK(once, "every visit comes once");
      bool some = false;
      for (size_t i = 0; i < count; ++i) {
        const size_t v = order->at[i];
        size_t like = 0;
        for (size_t k = 0; k < count; ++k) like += same(v, k) ? 1 : 0;
        const bool shares = order->runs[i] != 0;
        some = some || shares;
        few = few && shares == (like >= static_cast<size_t>(mp::RunClock::kFew));
        ++(shares ? shared : apart);
        if (i == 0) continue;
        const size_t before = order->at[i - 1];
        right = right && (!shares || order->runs[i - 1] == 0 || same(v, before) == (order->runs[i] == order->runs[i - 1]));
        together = together && (shares || order->runs[i - 1] == 0);
        // Those of one clock, and those of none, in the order they came.
        if (order->runs[i] == order->runs[i - 1]) asCame = asCame && before < v;
      }
      MP_CHECK(some == any, "and it says whether any share");
    }
    MP_CHECK(few, "four and more with one clock share it, fewer do not");
    MP_CHECK(together, "those that share none come first");
    MP_CHECK(right, "those of one clock one after another");
    MP_CHECK(asCame, "in the order they came");
    MP_CHECK(shared > 1000 && apart > 1000, "of both kinds there were many");
  }
};
static ClockOrderTest g_clockOrder;

// --- the engine ----------------------------------------------------------------

mp::SampleBuffer sound(int frames, int channels, double hz, double seconds, bool loops, bool coded, int bits) {
  mp::SampleBuffer b;
  b.numChannels = channels;
  b.sampleRate = kRate;
  b.numFrames = frames;
  const size_t count = static_cast<size_t>(frames) * static_cast<size_t>(channels);
  const double top = bits == 16 ? 32767.0 : bits == 20 ? 524287.0 : 8388607.0;
  if (bits == 16) b.pcm16.resize(count);
  else if (bits == 20) b.pcm20.resize(mp::pcm20Bytes(count));
  else if (bits == 24) b.pcm24.resize(count);
  else b.frames.resize(count);
  for (int i = 0; i < frames; ++i)
    for (int c = 0; c < channels; ++c) {
      const double w = 2.0 * kPi * hz * i / kRate + 0.4 * c;
      const double x = (0.5 * std::sin(w) + 0.2 * std::sin(2.0 * w) + 0.1 * std::sin(5.0 * w + 1.0)) *
                       (seconds > 0.0 ? std::exp(-i / (seconds * kRate)) : 1.0);
      const auto at = static_cast<size_t>(i * channels + c);
      const auto v = static_cast<int32_t>(std::lround(x * top));
      if (bits == 16) b.pcm16[at] = static_cast<int16_t>(v);
      else if (bits == 20) mp::pcm20Put(b.pcm20.data(), at, v);
      else if (bits == 24) std::memcpy(&b.pcm24[at], &v, 3);
      else b.frames[at] = static_cast<float>(x);
    }
  if (bits != 32) b.pcmScale = static_cast<float>(1.0 / top);
  if (loops) {
    b.loopStart = frames / 3;
    b.loopEnd = frames - 1200;
  }
  if (coded && (bits == 16 || bits == 24)) MP_CHECK(mp::codeSampleBuffer(b, mp::SplitRiceLevel::Adaptive), "the sample codes");
  return b;
}

// Pipes tuned as they were recorded on two chests, let go by the chord, so
// their tails read with their chest's clock; a few a semitone up, which are
// past it. Releases of many lengths, one over within a visit.
struct Organ {
  static constexpr int kPipes = 240, kChests = 2;
  std::vector<mp::SampleBuffer> attacks, releases;
  std::vector<mp::Pipe> pipes;

  explicit Organ(int bits) {
    for (int k = 0; k < 4; ++k)
      attacks.push_back(sound(14000 + 900 * k, 1 + k % 2, 210.0 + 61.0 * k, 0.0, true, k >= 2, bits));
    for (int k = 0; k < 8; ++k)
      releases.push_back(sound(1500 + 9000 * k + 37 * k * k, 1 + k % 2, 210.0 + 61.0 * (k % 4), 0.02 + 0.09 * k, false,
                               k % 4 < 2, bits));
    pipes.resize(kPipes);
    for (int p = 0; p < kPipes; ++p) {
      mp::Pipe& pipe = pipes[static_cast<size_t>(p)];
      pipe.pipeId = 100 + p;
      pipe.midiNote = 40 + p % 40;
      mp::PipeLayer layer;
      layer.layerId = 1 + p;
      mp::AttackSample a;
      a.id = 11;
      a.sample.sampleId = 1 + p % 4;
      a.sample.resolvedPitchHz = 210.0 + 61.0 * (p % 4);
      layer.attacks.push_back(a);
      mp::ReleaseSample r;
      r.id = 21;
      r.sample.sampleId = 11 + p % 8;
      r.sample.resolvedPitchHz = a.sample.resolvedPitchHz;
      r.releaseCrossfadeMs = 6.0 + 8.0 * (p % 3);
      r.phaseAlign = true;
      layer.releases.push_back(r);
      pipe.layers.push_back(std::move(layer));
    }
  }

  const mp::SampleBuffer* find(mp::Id id) const {
    if (id >= 1 && id <= 4) return &attacks[static_cast<size_t>(id - 1)];
    if (id >= 11 && id <= 18) return &releases[static_cast<size_t>(id - 11)];
    return nullptr;
  }

  mp::VoiceStart start(int p, bool ownDepths) const {
    mp::VoiceStart s;
    s.pipe = &pipes[static_cast<size_t>(p)];
    s.layer = &pipes[static_cast<size_t>(p)].layers[0];
    s.velocity = 100;
    s.gain = 0.01f + 0.003f * static_cast<float>(p % 5);
    s.ratio = p % 12 == 11 ? 1.0594630943592953 : 1.0;
    s.rankIndex = p % 3;
    s.windIndex = p / 4 % kChests;
    if (ownDepths) s.windPitchDepth = 0.2 + 0.003 * p;
    return s;
  }
};

const Organ& organ(int bits) {
  static const Organ made[] = {Organ(16), Organ(20), Organ(24), Organ(32)};
  return made[bits == 16 ? 0 : bits == 20 ? 1 : bits == 24 ? 2 : 3];
}

struct Playing {
  int bits = 24;
  int block = 256;
  int threads = 0;
  float dark = 0.0f;       // the wind's hold on the harmonics
  float cutoff = 0.0f;
  bool eight = true;       // the taps
  bool meters = false;
  bool ownDepths = false;  // every pipe with a wind of its own
};

struct Played {
  std::vector<float> out[2];
  std::vector<int> voices;
  uint64_t inRuns = 0, byClock = 0;
  double strips = 0.0;  // the levels the meters read, added up
};

Played play(const Playing& p, bool shared) {
  const Organ& o = organ(p.bits);
  mp::VoiceEngine engine;
  engine.setCodedWindows(true);
  engine.setTailStretches(true);
  engine.setSharedClocks(shared);
  engine.prepare(kRate, 2048, 2, p.block);
  engine.setSimd(true);
  engine.setEightTaps(p.eight);
  engine.setReleasePhaseAlign(true);
  engine.setReleaseCutoff(p.cutoff);
  engine.setWindBrightness(p.dark);
  engine.setSampleProvider([&o](mp::Id id) { return o.find(id); });
  engine.setBusCount(1);
  if (p.threads > 0) engine.setRenderThreads(p.threads, 1);
  engine.setTailsAhead(true);

  const auto frames = static_cast<int>(3.0 * kRate) / p.block * p.block;
  Played r;
  for (auto& x : r.out) x.assign(static_cast<size_t>(frames), 0.0f);
  std::vector<uint64_t> held(Organ::kPipes, 0);
  std::mt19937 random(41);
  uint64_t note = 0;
  mp::VoiceEngine::WindMod wind[Organ::kChests];
  int turn = 0;
  for (int at = 0, change = 0; at < frames; at += p.block) {
    const double t = at / kRate;
    if (p.meters) engine.setMetering(0, 1);
    engine.beginBlock(p.block);
    // Eight chords a second, each half the organ; the last second is the tails'.
    if (at >= change && (at < frames - 48000 || turn % 2 == 1)) {
      change = at + 3000;
      if (turn++ % 2 == 0) {
        for (int k = 0; k < Organ::kPipes; ++k)
          if (random() % 2 == 0) {
            held[static_cast<size_t>(k)] = ++note;
            MP_CHECK(engine.startVoice(o.start(k, p.ownDepths), note) >= 0, "the pipe speaks");
          }
      } else {
        for (int k = 0; k < Organ::kPipes; ++k)
          if (auto& key = held[static_cast<size_t>(k)]; key != 0) {
            engine.noteOffPipe(key, 100 + k, mp::NoteRelease{});
            key = 0;
          }
      }
    }
    for (int c = 0; c < Organ::kChests; ++c) {
      const double swing = std::sin(2.0 * kPi * (1.7 + 0.6 * c) * t);
      wind[c].ampMul = static_cast<float>(1.0 - 0.06 * swing);
      wind[c].pitchRatio = 1.0 - 0.004 * swing;
    }
    engine.setWindMods(wind, Organ::kChests);
    float* out[2] = {r.out[0].data() + at, r.out[1].data() + at};
    float* const* const outs[1] = {out};
    engine.renderBuses(outs, 1, 2, p.block);
    if (p.meters) engine.takeMeterPeaks([&](int, int, float peak) { r.strips += static_cast<double>(peak); });
    r.voices.push_back(engine.stats().activeVoices);
  }
  r.inRuns = engine.framesInRuns();
  r.byClock = engine.framesByClock();
  return r;
}

class SharedClocksTest final : public mp::test::Test {
public:
  SharedClocksTest() : Test("functional.voice.shared-clocks", Category::Functional) {}

  void run() override {
    for (const int bits : {16, 20, 24, 32})
      for (const float dark : {0.0f, 6.0f})
        for (const int threads : {0, 4}) {
          Playing p;
          p.bits = bits;
          p.dark = dark;
          p.threads = threads;
          compare(p, std::string(dark > 0.0f ? "the wind darkens, " : "") + std::to_string(std::max(1, threads)) + " threads");
        }
    for (const int block : {64, 1024, 2048}) {
      Playing p;
      p.block = block;
      p.dark = 6.0f;
      compare(p, "blocks of " + std::to_string(block));
    }
    for (const int bits : {16, 24, 32}) {
      Playing p;
      p.bits = bits;
      p.eight = false;
      compare(p, "four taps");
      p.eight = p.meters = true;
      compare(p, "the meters on");
      p.meters = false;
      p.cutoff = 1.0e-3f;
      compare(p, "tails that end early");
    }
    // Every pipe with a clock of its own: as it was, to the bit.
    Playing p;
    p.ownDepths = true;
    const Played alone = play(p, false), shared = play(p, true);
    MP_CHECK(shared.inRuns == alone.inRuns && shared.inRuns > 48000u, "tails with clocks of their own are runs");
    MP_CHECK(shared.byClock == 0, "none of which is shared");
    for (int c = 0; c < 2; ++c)
      MP_CHECK(std::memcmp(alone.out[c].data(), shared.out[c].data(), alone.out[c].size() * sizeof(float)) == 0,
               "and sound the same to the bit");
  }

private:
  static void compare(const Playing& p, const std::string& how) {
    const Played alone = play(p, false), shared = play(p, true);
    double apart = 0.0, peak = 0.0;
    size_t where = 0;
    for (int c = 0; c < 2; ++c)
      for (size_t i = 0; i < alone.out[c].size(); ++i) {
        const double d = std::fabs(static_cast<double>(alone.out[c][i]) - shared.out[c][i]);
        if (d > apart) apart = d, where = i;
        peak = std::max(peak, static_cast<double>(std::fabs(alone.out[c][i])));
      }
    int64_t sum[2] = {0, 0};
    for (size_t b = 0; b < alone.voices.size(); ++b) sum[0] += alone.voices[b], sum[1] += shared.voices[b];
    const std::string what = (p.bits == 32 ? std::string("floats") : std::to_string(p.bits) + " bits") + ", " + how;
    std::printf("shared-clocks: %-44s %.2e apart (frame %zu), %.0f and %.0f s in runs, %.0f s by a shared clock\n", what.c_str(),
                apart / peak, where, static_cast<double>(alone.inRuns) / kRate, static_cast<double>(shared.inRuns) / kRate,
                static_cast<double>(shared.byClock) / kRate);
    MP_CHECK(peak > 0.05, what + ": it sounds");
    // One that ends below the level is looked at in places of its own.
    MP_CHECK(apart < (p.cutoff > 0.0f ? 5.0e-3 : 3.0e-6) * peak, what + ": the same sound, apart " + std::to_string(apart / peak));
    MP_CHECK(alone.byClock == 0, what + ": switched off, no clock is shared");
    if (mp::simd::detect() != mp::simd::Isa::None) {
      MP_CHECK(alone.inRuns > 48000u, what + ": the tails are runs");
      // Threads share out the tails of a chord, and a few by themselves share none.
      MP_CHECK(shared.byClock * (p.threads > 0 ? 10 : 3) > shared.inRuns, what + ": many of them by a shared clock");
    }
    if (p.cutoff > 0.0f) {
      MP_CHECK(std::llabs(sum[0] - sum[1]) * 100 < sum[0], what + ": they leave their voices about as soon");
    } else {
      MP_CHECK(alone.voices == shared.voices, what + ": the voices are the same in every block");
      MP_CHECK(alone.inRuns == shared.inRuns, what + ": and so are the runs");
    }
    if (p.meters) {
      MP_CHECK(alone.strips > 1.0, what + ": the meters read");
      MP_CHECK(std::fabs(shared.strips / alone.strips - 1.0) < 0.2,
               what + ": about as high, " + std::to_string(shared.strips / alone.strips));
    }
  }
};
static SharedClocksTest g_sharedClocks;

}  // namespace

#endif  // MP_TEST_HAS_SAMPLER
