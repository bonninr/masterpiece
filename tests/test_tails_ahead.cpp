// Release tails rendered ahead of their blocks (TailsAhead.h). The stretches
// they wait in are checked alone; then the same playing goes through the
// engine with the tails ahead and block by block, and sounds the same: with
// the shades, the faders and the tremulants at rest and moving, for every way
// of sharing voices out over buses, block sizes and threads.
#include "MpTest.h"

#ifdef MP_TEST_HAS_SAMPLER

#include "../src/mp_sampler/SimdRun.h"
#include "../src/mp_sampler/SplitRice.h"
#include "../src/mp_sampler/TailsAhead.h"
#include "../src/mp_sampler/VoiceEngine.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace {

using mp::test::Category;

constexpr double kRate = 48000.0;
constexpr double kPi = 3.141592653589793;

// --- the stretches -------------------------------------------------------------

class TailStretchesTest final : public mp::test::Test {
public:
  TailStretchesTest() : Test("functional.voice.tail-stretches", Category::Functional) {}

  void run() override {
    whatIsAddedIsPlayed();
    levelsAndTilt();
    takenAndFreed();
    planned();
  }

private:
  // Sound added ahead by random amounts comes out at its own frame, once,
  // through every move of a stretch to its front.
  static void whatIsAddedIsPlayed() {
    mp::TailRings rings;
    rings.prepare(2, 1792, 3);
    constexpr int kFrames = 60000;
    std::vector<float> wanted(kFrames + 4096, 0.0f), got[2];
    for (auto& g : got) g.assign(kFrames + 4096, 0.0f);
    std::mt19937 random(5);
    const uint32_t clock = 0xFFFFF000u;  // the clock wraps on the way
    const int r = rings.take(2, 7, clock);
    MP_CHECK(r >= 0 && rings.used(r) && rings.mixBus(r) == 2 && rings.bus(r) == 7, "a stretch is taken for its bus");
    for (int at = 0; at < kFrames;) {
      const int n = 16 + static_cast<int>(random() % 800);
      rings.begin(r, clock + static_cast<uint32_t>(at));
      for (int k = 0; k < 3; ++k) {
        const int from = static_cast<int>(random() % 1700);
        const int to = from + 1 + static_cast<int>(random() % static_cast<unsigned>(1792 - from));
        for (int i = from; i < to; ++i) {
          const float x = static_cast<float>(random() % 1000);
          rings.plane(r, 0)[i] += x;
          rings.plane(r, 1)[i] -= x;
          wanted[static_cast<size_t>(at + i)] += x;
        }
        rings.wrote(r, to, false);
      }
      float* out[2] = {got[0].data() + at, got[1].data() + at};
      MP_CHECK(rings.play(r, out, 2, n, 1.0f, 1.0f, 0.2f), "a block with sound plays");
      at += n;
    }
    bool same = true;
    for (int i = 0; i < kFrames; ++i)
      same = same && got[0][static_cast<size_t>(i)] == wanted[static_cast<size_t>(i)] &&
             got[1][static_cast<size_t>(i)] == -wanted[static_cast<size_t>(i)];
    MP_CHECK(same, "every frame of sixty thousand comes out where it was added");
  }

  // The level goes in a line over the block; the tilt's part is what a
  // low-pass leaves of it, its memory carried from block to block.
  static void levelsAndTilt() {
    mp::TailRings rings;
    rings.prepare(2, 1792, 1);
    const int r = rings.take(-1, 0, 0);
    constexpr float kCoef = 0.178f;
    float low = 0.0f;
    bool near = true;
    std::vector<float> left(256), right(256);
    for (int block = 0; block < 40; ++block) {
      rings.begin(r, static_cast<uint32_t>(block * 256));
      for (int i = 0; i < 256; ++i) {
        const float x = static_cast<float>(std::sin(0.3 * (block * 256 + i)));
        rings.plane(r, 0)[i] += x;
        rings.tilt(r, 0)[i] += 0.5f * x;
      }
      rings.wrote(r, 256, true);
      std::fill(left.begin(), left.end(), 0.0f);
      float* out[2] = {left.data(), right.data()};
      const float from = 1.0f + 0.01f * static_cast<float>(block), to = from + 0.01f;
      rings.play(r, out, 2, 256, from, to, kCoef);
      for (int i = 0; i < 256; ++i) {
        const float x = static_cast<float>(std::sin(0.3 * (block * 256 + i)));
        low += kCoef * (0.5f * x - low);
        const float want = (x + 0.5f * x - low) * (from + (to - from) * static_cast<float>(i) / 256.0f);
        near = near && std::fabs(left[static_cast<size_t>(i)] - want) < 1.0e-5f;
      }
    }
    MP_CHECK(near, "the level runs in a line and the tilt is filtered on from block to block");
  }

  static void takenAndFreed() {
    mp::TailRings rings;
    rings.prepare(2, 1792, 2);
    std::vector<float> left(256, 0.0f), right(256, 0.0f);
    float* out[2] = {left.data(), right.data()};
    const auto silent = [&] {
      const auto none = [](float x) { return x == 0.0f; };
      const bool all = std::all_of(left.begin(), left.end(), none) && std::all_of(right.begin(), right.end(), none);
      std::fill(left.begin(), left.end(), 0.0f);
      std::fill(right.begin(), right.end(), 0.0f);
      return all;
    };
    const int a = rings.take(-1, 1, 1000), b = rings.take(0, 1, 1000);
    MP_CHECK(a >= 0 && b >= 0 && a != b && rings.take(-1, 2, 1000) < 0 && rings.used() == 2,
             "two stretches, and no third");
    const auto put = [&](int ring, uint32_t now, int frames) {
      rings.begin(ring, now);
      std::fill(rings.plane(ring, 0), rings.plane(ring, 0) + frames, 1.0f);
      rings.wrote(ring, frames, false);
    };
    put(a, 1000, 600);
    MP_CHECK(rings.play(a, out, 2, 256, 1.0f, 1.0f, 0.1f) && !silent(), "the first block sounds");
    // Two blocks in which nobody asked for it: late, and silent.
    rings.begin(a, 1000 + 3 * 256);
    MP_CHECK(!rings.sounds(a), "what no block played is dropped");
    MP_CHECK(!rings.play(a, out, 2, 256, 1.0f, 1.0f, 0.1f) && silent() && !rings.used(a) && rings.used() == 1,
             "a stretch with nothing in it is free again");
    const int c = rings.take(-1, 5, 5000);
    MP_CHECK(c == a, "and taken by the next bus");
    rings.begin(c, 5000);
    MP_CHECK(!rings.play(c, out, 2, 256, 1.0f, 1.0f, 0.1f) && silent(), "with nothing of the last one's");
    put(b, 1000, 1792);
    rings.clear();
    const int d = rings.take(-1, 0, 9), e = rings.take(-1, 1, 9);
    for (const int ring : {d, e}) {
      rings.begin(ring, 9);
      rings.wrote(ring, 1792, true);
      for (int k = 0; k < 7; ++k) rings.play(ring, out, 2, 256, 1.0f, 1.0f, 0.1f);
    }
    MP_CHECK(silent(), "cleared, every stretch is silent");
    rings.prepare(2, 1792, 0);
    MP_CHECK(rings.count() == 0 && rings.used() == 0 && rings.take(-1, 0, 0) < 0, "none made, none given");
  }

  // The plan: quiet blocks do extra work, a block that strikes a chord does
  // none past the level, and over time the level is what there is to do.
  static void planned() {
    mp::AheadPlan plan;
    const double block = 256.0 / kRate;
    double must = 1000.0;
    // Beside it, tails that bring half as much again every block.
    double waiting = 0.0, most = 0.0;
    for (int k = 0; k < 4000; ++k) {
      waiting += 0.5 * must;
      const double work = std::min(waiting, plan.room(must, false));
      waiting -= work;
      if (k > 2000) most = std::max(most, waiting);
      plan.did(must + work, block);
    }
    MP_CHECK(std::fabs(plan.average - 1.5 * must) < 0.05 * must, "the level settles at what there is to do");
    MP_CHECK(most < 0.6 * must, "and no tail waits");
    plan = mp::AheadPlan{};
    plan.average = 1000.0;
    MP_CHECK(plan.room(2000.0, true) == 0.0, "a chord's block takes on nothing more");
    MP_CHECK(plan.room(600.0, true) > 0.0, "one with room to spare does");
    MP_CHECK(plan.room(2000.0, false) > 0.0, "nothing struck: always a little");
    MP_CHECK(mp::AheadPlan::reachFor(256, 4096) == 1792 && mp::AheadPlan::reachFor(1024, 4096) == 3072 &&
                 mp::AheadPlan::reachFor(2048, 4096) == 4096,
             "a stretch is seven small blocks, or three large ones");
  }
};
static TailStretchesTest g_tailStretches;

// --- the engine ----------------------------------------------------------------

// `bits`: 16, 20 or 24, or 32 for floats. The packing takes 16 and 24.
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

// The pipes of a small organ: four enclosure buses, the last of them no
// enclosure's; two output pairs; a tremulant over a third of them; a wind that
// darkens half; a harmonic shelf on some; releases long and short, and pipes
// with none, which fade.
struct Organ {
  static constexpr int kPipes = 60, kBuses = 4, kPairs = 2;
  std::vector<mp::SampleBuffer> attacks, releases;
  std::vector<mp::Pipe> pipes;

  // `fall`: the dB a second its releases die away faster than recorded.
  explicit Organ(int bits, double fall = 0.0) {
    for (int k = 0; k < 6; ++k)
      attacks.push_back(sound(14000 + 900 * k, 1 + k % 2, 180.0 + 53.0 * k, 0.0, true, k % 3 != 0, bits));
    for (int k = 0; k < 5; ++k)
      releases.push_back(sound(9000 + 13000 * k, 1 + k % 2, 181.0 + 53.0 * k, 0.06 + 0.11 * k, false, k % 3 != 1, bits));
    pipes.resize(kPipes);
    for (int p = 0; p < kPipes; ++p) {
      mp::Pipe& pipe = pipes[static_cast<size_t>(p)];
      pipe.pipeId = 100 + p;
      pipe.midiNote = 40 + p % 40;
      mp::PipeLayer layer;
      layer.layerId = 1 + p;
      if (p % 11 == 4) layer.harmonicLevelDb = 2.0;
      layer.releaseDecayDbPerSec = fall;
      mp::AttackSample a;
      a.id = 11;
      a.sample.sampleId = 1 + p % 6;
      a.sample.resolvedPitchHz = 180.0 + 53.0 * (p % 6);
      layer.attacks.push_back(a);
      if (p % 7 != 3) {
        mp::ReleaseSample r;
        r.id = 21;
        r.sample.sampleId = 11 + p % 5;
        // Two pipes of three have attack and release at one pitch, and some of
        // those sound as they were recorded.
        r.sample.resolvedPitchHz = p % 3 != 0 ? a.sample.resolvedPitchHz : 181.0 + 53.0 * (p % 5);
        r.releaseCrossfadeMs = 5.0 + 12.0 * (p % 4);
        r.phaseAlign = p % 2 == 0;
        layer.releases.push_back(r);
      }
      pipe.layers.push_back(std::move(layer));
    }
  }

  const mp::SampleBuffer* find(mp::Id id) const {
    if (id >= 1 && id <= 6) return &attacks[static_cast<size_t>(id - 1)];
    if (id >= 11 && id <= 15) return &releases[static_cast<size_t>(id - 11)];
    return nullptr;
  }

  mp::VoiceStart start(int p) const {
    static constexpr double kRatios[] = {1.0, 1.0594630943592953, 0.7491535384383408, 1.0, 1.4983070768766815};
    mp::VoiceStart s;
    s.pipe = &pipes[static_cast<size_t>(p)];
    s.layer = &pipes[static_cast<size_t>(p)].layers[0];
    s.velocity = 100;
    s.gain = 0.05f + 0.01f * static_cast<float>(p % 5);
    s.ratio = kRatios[p % 5];
    s.busIndex = p % kBuses;
    s.mixBus = (p / kBuses) % kPairs;
    s.rankIndex = p % 3;
    if (p % 3 == 1) {
      s.tremIndex = p % 2;
      s.tremAmpDepth = 0.2f;
    }
    if (p % 2 == 1) s.windIndex = 0;
    return s;
  }
};

constexpr double kFall = 60.0;  // dB a second

const Organ& organ(int bits, bool falls) {
  static const Organ made[] = {Organ(16), Organ(20), Organ(24), Organ(32)}, falling(16, kFall);
  return falls ? falling : made[bits == 16 ? 0 : bits == 20 ? 1 : bits == 24 ? 2 : 3];
}

enum class Into { Buses, Pairs, Every, PairByPair };

struct Playing {
  Into into = Into::Buses;
  std::vector<int> blocks = {256};
  int threads = 0;
  int maxBlock = 0;  // 0: the largest of `blocks`
  double seconds = 4.0;
  int voices = 512;
  float cutoff = 0.0f;
  bool boxes = false;     // the shades of the first three buses move
  bool faders = false;    // the live level of a rank moves for a while
  bool tremulant = false; // one of the two tremulants is drawn and pushed in
  bool wind = false;      // the wind sags under half the pipes
  bool shelves = true;    // with the pipes that have a shelf
  bool pauses = false;    // now and then a block of tails kept back
  int bits = 16;          // how its samples are held
  bool falls = false;     // releases that die away faster than recorded
  bool runs = true;       // tails read straight into a sum where they can be
  size_t walk = 0;        // the slots a thread takes of the pass over the pool, 0 the engine's own number
  bool meters = false;    // the mixer's meters are on, read four times a second
};

struct Played {
  std::vector<std::vector<float>> out;  // a plane after another, list by list
  std::vector<int> voices;              // after each block
  int64_t ahead = 0;
  uint64_t inRuns = 0;
  uint64_t walks = 0;     // passes over the pool on several threads
  bool glances = true;
  int most = 0;
  std::vector<std::array<double, 3>> strips;  // a reading of the meters after another: a level for each rank
};

constexpr int kStill = 48000;  // frames at the end in which no key moves

Played play(const Playing& p, bool ahead) {
  const Organ& o = organ(p.bits, p.falls);
  mp::VoiceEngine engine;
  engine.setCodedWindows(true);
  engine.setTailStretches(ahead);
  engine.setTailRuns(p.runs);
  if (p.walk > 0) engine.setWalkSlots(p.walk);
  const int largest = *std::max_element(p.blocks.begin(), p.blocks.end());
  engine.prepare(kRate, p.voices, 2, p.maxBlock > 0 ? p.maxBlock : largest);
  engine.setSimd(true);
  engine.setReleasePhaseAlign(true);
  engine.setReleaseCutoff(p.cutoff);
  engine.setSampleProvider([&o](mp::Id id) { return o.find(id); });
  if (p.wind) engine.setWindBrightness(6.0f);
  const int lists = p.into == Into::Every ? 1 : p.into == Into::Buses ? Organ::kBuses : Organ::kBuses * Organ::kPairs;
  engine.setBusCount(lists);
  if (p.threads > 0) engine.setRenderThreads(p.threads, 1);

  const auto frames = static_cast<int>(p.seconds * kRate);
  Played r;
  r.out.assign(static_cast<size_t>(lists) * 2, std::vector<float>(static_cast<size_t>(frames + largest), 0.0f));
  std::vector<float*> planes(r.out.size());
  std::vector<float* const*> outs(static_cast<size_t>(lists));
  for (size_t l = 0; l < outs.size(); ++l) outs[l] = planes.data() + 2 * l;

  std::vector<uint64_t> held(Organ::kPipes, 0);
  std::mt19937 random(77);
  uint64_t note = 0;
  float box[3] = {1.0f, 1.0f, 1.0f}, rank[3] = {1.0f, 1.0f, 1.0f};
  mp::VoiceEngine::TremMod trems[2];
  mp::VoiceEngine::WindMod wind[1];
  size_t turn = 0;
  int64_t strike = 0;
  // As the mixer has them: a slice of the voices for a fiftieth of a second.
  const int watched = std::max(1, static_cast<int>(std::ceil(0.02 * kRate / largest)));
  const int slices = std::max(1, static_cast<int>(kRate / 4.0 / (largest * watched)));
  int metered = 0;
  for (int at = 0; at < frames;) {
    if (p.meters) engine.setMetering(metered / watched, slices);
    const int n = p.blocks[turn++ % p.blocks.size()];
    const double t = at / kRate, end = (at + n) / kRate;
    engine.setTailsAhead(!(p.pauses && turn % 40 < 3));
    engine.beginBlock(n);
    // A third of the pipes at a time, struck or let go, twenty times a second;
    // the last second is the tails'.
    if (at >= strike && at < frames - kStill) {
      strike = at + 200 + static_cast<int>(random() % 4400);
      for (int k = 0; k < Organ::kPipes; ++k)
        if (random() % 3 == 0 && (p.shelves || o.pipes[static_cast<size_t>(k)].layers[0].harmonicLevelDb == 0.0)) {
          auto& key = held[static_cast<size_t>(k)];
          if (key != 0) {
            engine.noteOffPipe(key, 100 + k, mp::NoteRelease{});
            key = 0;
          } else {
            key = ++note;
            MP_CHECK(engine.startVoice(o.start(k), key) >= 0, "the pipe speaks");
          }
        }
    }
    if (at >= frames - kStill)
      for (int k = 0; k < Organ::kPipes; ++k)
        if (auto& key = held[static_cast<size_t>(k)]; key != 0) {
          engine.noteOffPipe(key, 100 + k, mp::NoteRelease{});
          key = 0;
        }
    if (p.boxes)
      for (int b = 0; b < 3; ++b)
        box[b] = static_cast<float>(0.55 + 0.45 * std::cos(2.0 * kPi * (0.4 + 0.3 * b) * std::max(0.0, t - 0.5)));
    engine.setEnclosureLevels(p.into == Into::Every ? nullptr : box, p.into == Into::Every ? 0 : 3);
    // From full to a third within half a second, and there it stays.
    if (p.faders) rank[1] = static_cast<float>(1.0 - 0.67 * std::clamp((t - 1.0) * 2.0, 0.0, 1.0));
    if (p.faders) engine.setLiveGains(rank, 3, nullptr, 0);
    if (p.tremulant) {
      const auto swing = [](double s) {
        return s < 0.8 || s > 2.2 ? 0.0 : std::sin(2.0 * kPi * 6.3 * (s - 0.8)) * std::min(1.0, (s - 0.8) * 4.0) *
                                              std::min(1.0, (2.2 - s) * 4.0);
      };
      trems[1].ampStart = static_cast<float>(swing(t));
      trems[1].ampStep = static_cast<float>((swing(end) - swing(t)) / n);
      engine.setTremMods(trems, 2);
    }
    if (p.wind) {
      wind[0].ampMul = static_cast<float>(1.0 - 0.06 * std::sin(2.0 * kPi * 1.7 * t));
      wind[0].pitchRatio = 1.0 - 0.0008 * std::sin(2.0 * kPi * 1.7 * t);
      engine.setWindMods(wind, 1);
    }
    for (size_t c = 0; c < planes.size(); ++c) planes[c] = r.out[c].data() + at;
    switch (p.into) {
      case Into::Buses: engine.renderBuses(outs.data(), lists, 2, n); break;
      case Into::Pairs: engine.renderBuses(outs.data(), lists, 2, n, -1, Organ::kPairs); break;
      case Into::Every: engine.renderEvery(outs[0], 2, n); break;
      case Into::PairByPair:
        for (int m = 0; m < Organ::kPairs; ++m)
          engine.renderBuses(outs.data() + m * Organ::kBuses, Organ::kBuses, 2, n, m);
        break;
    }
    if (p.meters && ++metered == watched * slices) {
      metered = 0;
      std::array<double, 3> power{};
      engine.takeMeterPeaks([&](int of, int, float peak) { power.at(static_cast<size_t>(of)) += static_cast<double>(peak) * peak; });
      for (double& x : power) x = std::sqrt(x);
      r.strips.push_back(power);
    }
    r.glances = r.glances && engine.glancesTrue();
    r.voices.push_back(engine.stats().activeVoices);
    r.most = std::max(r.most, r.voices.back());
    at += n;
  }
  r.ahead = engine.framesAhead();
  r.inRuns = engine.framesInRuns();
  r.walks = engine.sharedWalks();
  return r;
}

// The largest difference between two playings from frame `from` on, over the
// largest sample of the first; and the plane and the frame it lies at.
double apart(const Played& a, const Played& b, size_t from = 0, std::string* where = nullptr) {
  double most = 0.0, peak = 0.0;
  for (size_t c = 0; c < a.out.size(); ++c)
    for (size_t i = from; i < a.out[c].size(); ++i) {
      if (const double d = std::fabs(a.out[c][i] - b.out[c][i]); d > most) {
        most = d;
        if (where != nullptr) *where = "plane " + std::to_string(c) + ", frame " + std::to_string(i);
      }
      peak = std::max(peak, static_cast<double>(std::fabs(a.out[c][i])));
    }
  return peak > 0.0 ? most / peak : 1.0e9;
}

// The largest step from one frame's slope to the next's: a click.
double click(const Played& p) {
  double most = 0.0;
  for (const auto& x : p.out)
    for (size_t i = 2; i < x.size(); ++i)
      most = std::max(most, static_cast<double>(std::fabs(x[i] - 2.0f * x[i - 1] + x[i - 2])));
  return most;
}

class TailsAheadTest final : public mp::test::Test {
public:
  TailsAheadTest() : Test("functional.voice.tails-ahead", Category::Functional) {}

  void run() override {
    const char* const intoNames[] = {"every bus", "every bus of every pair", "one output", "pair by pair"};
    // At rest, and with the shades moving: the same sound.
    for (const Into into : {Into::Buses, Into::Pairs, Into::Every})
      for (const int threads : {0, 4})
        for (const bool boxes : {false, true}) {
          if (boxes && into == Into::Every) continue;
          Playing p;
          p.into = into;
          p.threads = threads;
          p.boxes = boxes;
          compare(p, std::string(intoNames[static_cast<int>(into)]) + ", " + std::to_string(std::max(1, threads)) +
                         " threads" + (boxes ? ", shades moving" : ""),
                  boxes ? 4.0e-4 : 3.0e-6);
        }
    // The pass over the pool on several threads: the same voices, and the same
    // work ahead, as on one.
    for (const Into into : {Into::Buses, Into::Pairs, Into::Every}) {
      Playing p;
      p.into = into;
      p.threads = 4;
      const Played one = play(p, true);
      for (const size_t slots : {size_t{8}, size_t{37}}) {
        p.walk = slots;
        const Played shared = play(p, true);
        const std::string what = std::string(intoNames[static_cast<int>(into)]) + ", " + std::to_string(slots) + " slots a thread";
        MP_CHECK(one.walks == 0 && shared.walks > 100, what + ": the pass was shared " + std::to_string(shared.walks) + " times");
        MP_CHECK(shared.voices == one.voices, what + ": the voices counted are the same in every block");
        MP_CHECK(shared.ahead == one.ahead && shared.inRuns == one.inRuns, what + ": and so is the work ahead");
        MP_CHECK(shared.glances, what + ": the glances are true");
        MP_CHECK(apart(one, shared) < 3.0e-6, what + ": and the sound, apart " + std::to_string(apart(one, shared)));
      }
    }
    // Every size of block, and sizes that change.
    for (const std::vector<int>& blocks :
         {std::vector<int>{64}, {128}, {512}, {1024}, {2048}, {4096}, {256, 64, 37, 512, 255, 1024, 480}}) {
      Playing p;
      p.blocks = blocks;
      p.boxes = true;
      p.shelves = false;
      const std::string what = "blocks of " + std::to_string(blocks[0]) + (blocks.size() > 1 ? " and others" : "");
      compare(p, what, 4.0e-4, blocks[0] < 4096);
      // A shelf rings on past the end of its pipe, to the end of the block or,
      // ahead of it, of the visit. And it follows a level over 256 frames,
      // whatever the block: the shades stand still here.
      p.shelves = true;
      p.boxes = false;
      compare(p, what + ", shelves", 4.0e-3, blocks[0] < 4096);
    }
    {
      Playing p;
      p.wind = true;
      compare(p, "the wind moving", 3.0e-5);
      p.into = Into::Pairs;
      p.threads = 4;
      p.pauses = true;
      compare(p, "the wind moving, tails kept back now and then", 3.0e-5);
    }
    // Every way a sample is held, with the wind and without it.
    for (const int bits : {20, 24, 32})
      for (const bool wind : {false, true}) {
        Playing p;
        p.bits = bits;
        p.wind = wind;
        p.threads = wind ? 4 : 0;
        compare(p, std::string(bits == 32 ? "floats" : bits == 24 ? "24 bits" : "20 bits") + (wind ? ", the wind moving" : ""),
                wind ? 3.0e-5 : 3.0e-6);
      }
    straightIntoTheSum();
    {
      Playing p;
      p.into = Into::PairByPair;
      compare(p, intoNames[3], 1.0e-9, false);
    }
    moving();
    cutShort();
    metering();
    fallingFaster();
  }

private:
  // The mixer's meters leave the tails ahead of their time and in their runs,
  // and a rank's strip reads its tails as the common route has them.
  static void metering() {
    for (const int bits : {16, 20, 24, 32})
      for (const bool wind : {false, true}) {
        Playing p;
        p.bits = bits;
        p.wind = p.boxes = wind;
        p.threads = wind ? 4 : 0;
        const Played dark = play(p, true);
        p.meters = true;
        const Played off = play(p, false), on = play(p, true);
        const std::string what = std::to_string(bits) + " bits" + (wind ? ", the wind and the shades moving" : "");
        p.meters = false;
        const double held = apart(play(p, false), off);
        std::printf("tails-ahead: metered, %-44s %.2e and %.2e apart from the sound without\n", what.c_str(), held, apart(dark, on));
        MP_CHECK(held < 3.0e-6, what + ": metered, no tail ahead, the same sound: apart " + std::to_string(held));
        MP_CHECK(apart(dark, on) < 3.0e-6, what + ": metered, the same sound: apart " + std::to_string(apart(dark, on)));
        MP_CHECK(on.ahead == dark.ahead && on.inRuns == dark.inRuns, what + ": metered, as much work ahead");
        MP_CHECK(on.strips.size() == off.strips.size() && on.strips.size() > 12, what + ": the readings");
        double least = 1.0e9, most = 0.0, sum = 0.0;
        int read = 0;
        for (size_t k = 0; k < on.strips.size(); ++k)
          for (size_t rank = 0; rank < 3; ++rank) {
            const double a = off.strips[k][rank], b = on.strips[k][rank];
            MP_CHECK((a > 0.01) <= (b > 0.0), what + ": a rank that sounds is read");
            if (a < 0.01) continue;
            const double db = 20.0 * std::log10(b / a);
            least = std::min(least, db);
            most = std::max(most, db);
            sum += db;
            ++read;
          }
        std::printf("tails-ahead: metered, %-44s %d readings, %.1f dB apart on average, from %.1f to %.1f\n", what.c_str(), read,
                    sum / std::max(1, read), least, most);
        MP_CHECK(read > 24, what + ": strips that light");
        // The loudest of a quarter of a second, against one fiftieth of it: a tail
        // that dies fast reads higher.
        MP_CHECK(std::fabs(sum / read) < 2.5 && least > -3.0 && most < 9.0, what + ": and read about the same");
      }
  }

  static void compare(const Playing& p, const std::string& what, double most, bool ahead = true) {
    const Played off = play(p, false), on = play(p, true);
    std::string where;
    const double d = apart(off, on, 0, &where);
    // A voice counts while it sounds: to the block it ends in either way.
    int64_t sum[2] = {0, 0};
    int farthest = 0;
    for (size_t b = 0; b < off.voices.size(); ++b) {
      sum[0] += off.voices[b];
      sum[1] += on.voices[b];
      farthest = std::max(farthest, std::abs(off.voices[b] - on.voices[b]));
    }
    std::printf("tails-ahead: %-58s %.2e apart (%s), %d voices, %.0f s ahead, counts %.4f, farthest %d\n",
                what.c_str(), d, where.c_str(), off.most, static_cast<double>(on.ahead) / kRate,
                static_cast<double>(sum[1]) / static_cast<double>(std::max<int64_t>(1, sum[0])), farthest);
    MP_CHECK(d < most, what + ": the same sound");
    MP_CHECK(off.ahead == 0, what + ": nothing ahead when it is off");
    if (ahead) MP_CHECK(on.ahead > int64_t{48000}, what + ": tails went ahead");
    else MP_CHECK(on.ahead == 0, what + ": none ahead");
    MP_CHECK(off.glances && on.glances, what + ": the table beside the voices stays true");
    MP_CHECK(off.most > 60, what + ": voices enough");
    MP_CHECK(std::llabs(sum[0] - sum[1]) * 100 < sum[0], what + ": the voices counted are those that sound");
  }

  // Tails at the recorded pitch read straight into a sum (TailRun) sound as
  // they do on the common route, for as many blocks.
  static void straightIntoTheSum() {
    for (const int bits : {16, 20, 24, 32})
      for (const int threads : {0, 4}) {
        Playing p;
        p.bits = bits;
        p.threads = threads;
        p.boxes = p.wind = threads > 0;
        p.cutoff = threads > 0 ? 3.2e-5f : 0.0f;
        Playing common = p;
        common.runs = false;
        const Played a = play(common, true), b = play(p, true);
        const double d = apart(a, b);
        int64_t sum[2] = {0, 0};
        for (size_t k = 0; k < a.voices.size(); ++k) sum[0] += a.voices[k], sum[1] += b.voices[k];
        std::printf("tails-ahead: straight into the sum, %d bits, %d threads: %.2e apart, %.0f s of tails in runs\n", bits,
                    std::max(1, threads), d, static_cast<double>(b.inRuns) / kRate);
        MP_CHECK(d < 3.0e-6, "a run sounds as the common route does");
        MP_CHECK(a.inRuns == 0, "switched off, no tail is a run");
        if (mp::simd::detect() != mp::simd::Isa::None) MP_CHECK(b.inRuns > 48000u, "tails at the recorded pitch are runs");
        MP_CHECK(std::llabs(sum[0] - sum[1]) * 200 < sum[0], "and end where they did");
      }
  }

  // A level that moves reaches a tail once what is done of it has played: a
  // few hundredths of a second late, without a step, and then for good.
  static void moving() {
    for (const int threads : {0, 4}) {
      Playing p;
      p.threads = threads;
      p.faders = true;
      const Played off = play(p, false), on = play(p, true);
      const auto after = static_cast<size_t>(1.6 * kRate);
      const double d = apart(off, on), rest = apart(off, on, after);
      std::printf("tails-ahead: a fader moving: %.2e apart, %.2e once it rests, steps %.4f and %.4f\n", d, rest,
                  click(off), click(on));
      MP_CHECK(d < 0.05, "a fader's move is heard on the tails nearly as before");
      MP_CHECK(rest < 4.0e-4, "and the same once it rests");
      MP_CHECK(click(on) < 1.02 * click(off), "without a click");
      MP_CHECK(on.ahead > int64_t{48000}, "tails went ahead beside the fader");
      p.faders = false;
      p.tremulant = true;
      p.boxes = true;
      const Played still = play(p, false), swung = play(p, true);
      const double t = apart(still, swung), then = apart(still, swung, static_cast<size_t>(0.95 * kRate));
      std::printf("tails-ahead: a tremulant drawn: %.2e apart, %.2e from there on, steps %.4f and %.4f\n", t, then,
                  click(still), click(swung));
      MP_CHECK(t < 0.05, "a tremulant takes the tails along nearly as before");
      MP_CHECK(then < 1.0e-3, "and swings them the same from then on");
      MP_CHECK(click(swung) < 1.02 * click(still), "without a click");
      MP_CHECK(swung.ahead > int64_t{48000}, "tails went ahead beside the tremulant");
    }
  }

  // Releases that die away faster than they were recorded: as much faster as
  // asked, in an even fall, and ahead of time as they do block by block.
  static void fallingFaster() {
    const auto loud = [](const Played& p, double from, double seconds) {
      double sum = 0.0;
      const auto first = static_cast<size_t>(from * kRate), past = static_cast<size_t>((from + seconds) * kRate);
      for (const auto& x : p.out)
        for (size_t i = first; i < past; ++i) sum += static_cast<double>(x[i]) * x[i];
      return 10.0 * std::log10(std::max(1.0e-20, sum));
    };
    for (const int threads : {0, 4}) {
      Playing p;
      p.threads = threads;
      p.shelves = false;
      const Played recorded = play(p, true);
      p.falls = true;
      compare(p, "releases that fall faster", 2.0e-3);
      const Played faster = play(p, true);
      // The last key goes up a second before the end.
      const double less = loud(recorded, 3.5, 0.1) - loud(faster, 3.5, 0.1);
      std::printf("tails-ahead: releases that fall faster: %.1f dB less half a second on\n", less);
      MP_CHECK(less > 0.5 * kFall && less < 0.5 * kFall + 15.0, "half a second on they are down by half of it, or more: " + std::to_string(less));
    }
    // One pipe alone, its release as long and as loud as its tone: what comes
    // out is that, along the curve asked for.
    const mp::SampleBuffer tone = sound(14400, 1, 200.0, 0.0, true, false, 16), tail = sound(96000, 1, 200.0, 0.0, false, false, 16);
    for (const int block : {128, 1024})
      for (const bool ahead : {false, true}) {
        std::vector<float> out[2];
        for (const bool falls : {false, true}) {
          mp::Pipe pipe;
          pipe.pipeId = 100;
          pipe.midiNote = 55;
          mp::PipeLayer layer;
          layer.layerId = 1;
          layer.releaseDecayDbPerSec = falls ? kFall : 0.0;
          mp::AttackSample a;
          a.sample.sampleId = 1;
          a.sample.resolvedPitchHz = 200.0;
          layer.attacks.push_back(a);
          mp::ReleaseSample r;
          r.sample.sampleId = 2;
          r.sample.resolvedPitchHz = 200.0;
          layer.releases.push_back(r);
          pipe.layers.push_back(std::move(layer));
          mp::VoiceEngine engine;
          engine.setTailStretches(ahead);
          engine.prepare(kRate, 16, 2, block);
          engine.setSimd(true);
          engine.setReleaseCutoff(3.2e-5f);
          engine.setSampleProvider([&](mp::Id id) { return id == 1 ? &tone : &tail; });
          engine.setBusCount(1);
          mp::VoiceStart s;
          s.pipe = &pipe;
          s.layer = &pipe.layers[0];
          s.velocity = 100;
          s.gain = 0.5f;
          s.ratio = 1.0;
          s.busIndex = 0;
          MP_CHECK(engine.startVoice(s, 1) >= 0, "the pipe speaks");
          auto& x = out[falls ? 1 : 0];
          std::vector<float> right(static_cast<size_t>(10 * 1024 + 94 * 1024));
          x.assign(right.size(), 0.0f);
          for (int at = 0; at + block <= static_cast<int>(x.size()); at += block) {
            engine.beginBlock(block);
            if (at == 10 * 1024) engine.noteOffPipe(1, 100, mp::NoteRelease{});
            float* planes[2] = {x.data() + at, right.data() + at};
            float* const* lists[1] = {planes};
            engine.renderBuses(lists, 1, 2, block);
          }
        }
        double most = 0.0;
        int heard = 0;
        for (int i = 10 * 1024 + 4800; i < 10 * 1024 + 43200; ++i) {
          const auto at = static_cast<size_t>(i);
          if (std::fabs(out[0][at]) < 0.1f) continue;
          ++heard;
          const double asked = out[0][at] * std::pow(10.0, -kFall * (i - 10 * 1024) / kRate / 20.0);
          most = std::max(most, std::fabs(out[1][at] / asked - 1.0));
        }
        std::printf("tails-ahead: one release that falls faster, blocks of %d%s: %.2e off its curve\n", block, ahead ? ", ahead" : "", most);
        MP_CHECK(heard > 10000 && most < 0.01, "an even fall, without steps: " + std::to_string(most));
        // Once it is below the cutoff it is over.
        float last = 0.0f;
        for (size_t i = 10 * 1024 + 69600; i < out[1].size(); ++i) last = std::max(last, std::fabs(out[1][i]));
        MP_CHECK(last < 1.0e-4f, "and gone at its end: " + std::to_string(last));
      }
  }

  // Too few voices, and tails that end early: what sounds stays sound.
  static void cutShort() {
    Playing p;
    p.voices = 40;
    p.threads = 4;
    p.cutoff = 0.001f;
    p.into = Into::Pairs;
    const Played off = play(p, false), on = play(p, true);
    double peak[2] = {0.0, 0.0};
    bool finite = true;
    for (int k = 0; k < 2; ++k)
      for (const auto& x : (k == 0 ? off : on).out)
        for (const float s : x) {
          finite = finite && std::isfinite(s);
          peak[k] = std::max(peak[k], static_cast<double>(std::fabs(s)));
        }
    std::printf("tails-ahead: forty voices: peaks %.3f and %.3f, steps %.4f and %.4f, most %d and %d\n", peak[0],
                peak[1], click(off), click(on), off.most, on.most);
    MP_CHECK(finite && on.glances && off.glances, "voices taken from the tails leave the table true");
    MP_CHECK(peak[1] < 1.3 * peak[0], "as loud as before");
    MP_CHECK(click(on) < 1.5 * click(off), "and no rougher");
    p.voices = 512;
    p.boxes = true;
    const Played whole = play(p, false), early = play(p, true);
    const double d = apart(whole, early);
    std::printf("tails-ahead: tails that end early: %.2e apart\n", d);
    MP_CHECK(d < 0.02, "a tail that ends below the level ends about where it did");
    // And leaves its voice: one read straight into a sum once began anew each
    // time it was found quiet, and played on to the end of its recording.
    for (const int bits : {16, 20, 24, 32})
      for (const bool wind : {false, true}) {
        Playing q;
        q.cutoff = 0.02f;
        q.bits = bits;
        q.wind = wind;
        q.threads = wind ? 4 : 0;
        const Played slow = play(q, false), fast = play(q, true);
        int64_t sum[2] = {0, 0};
        const size_t from = slow.voices.size() * 3 / 4;  // no key moves any more
        for (size_t b = from; b < slow.voices.size(); ++b) sum[0] += slow.voices[b], sum[1] += fast.voices[b];
        const std::string what = std::to_string(bits) + " bits" + (wind ? ", the wind moving" : "");
        std::printf("tails-ahead: quiet tails, %-28s %.1f voices a block, %.1f ahead\n", what.c_str(),
                    static_cast<double>(sum[0]) / static_cast<double>(slow.voices.size() - from),
                    static_cast<double>(sum[1]) / static_cast<double>(slow.voices.size() - from));
        MP_CHECK(fast.inRuns > 0, what + ": tails went straight into the sum");
        MP_CHECK(sum[1] * 100 < sum[0] * 110, what + ": a quiet tail leaves its voice about as soon");
      }
  }
};
static TailsAheadTest g_tailsAhead;

}  // namespace

#endif  // MP_TEST_HAS_SAMPLER
