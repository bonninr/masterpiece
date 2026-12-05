// Streamed samples read from the ring a run at a time (#1473).
//
// A streamed release is played from a resident head and then from the voice's
// ring, which the streamer fills from the disk. What is checked here: that a
// streamed render is the render of the same samples held whole, to the bit,
// through loops, releases, a release crossfade and a voice that walks off its
// head in the middle of a note; that a heavy chord of streamed releases runs
// with no underrun; and what streaming costs against memory.
#include "MpTest.h"

#ifdef MP_TEST_HAS_SAMPLER

#include "../src/mp_sampler/SimdRun.h"
#include "../src/mp_sampler/VoiceEngine.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using mp::test::Category;

namespace {

constexpr double kRate = 48000.0;

// A pipe sample: two partials a little apart, so neighbouring frames differ
// in every bit, with a sustain loop over its second half when `loop`.
mp::SampleBuffer tone(double hz, int frames, int channels, bool loop) {
  mp::SampleBuffer b;
  b.numChannels = channels;
  b.sampleRate = kRate;
  b.numFrames = frames;
  b.frames.resize(static_cast<size_t>(frames) * static_cast<size_t>(channels));
  for (int i = 0; i < frames; ++i)
    for (int c = 0; c < channels; ++c) {
      const double t = static_cast<double>(i) / kRate;
      const double decay = loop ? 1.0 : std::exp(-1.5 * t);
      b.frames[static_cast<size_t>(i) * static_cast<size_t>(channels) + static_cast<size_t>(c)] =
          static_cast<float>(decay * (0.6 * std::sin(2.0 * 3.141592653589793 * hz * t + 0.3 * c) +
                                      0.3 * std::sin(2.0 * 3.141592653589793 * hz * 2.003 * t)));
    }
  if (loop) {
    b.loopStart = frames / 2;
    b.loopEnd = frames;
  }
  return b;
}

// The first `head` frames of `whole`, the rest read from it on request, as
// the library's tails read the file: the streamed form of the same sample.
mp::SampleBuffer streamedOf(const mp::SampleBuffer& whole, int64_t head) {
  auto all = std::make_shared<std::vector<float>>(whole.frames);
  const int fileChannels = whole.numChannels;
  mp::SampleBuffer out;
  out.numChannels = whole.numChannels;
  out.sampleRate = whole.sampleRate;
  out.numFrames = std::min(head, whole.numFrames);
  out.frames.assign(whole.frames.begin(),
                    whole.frames.begin() + static_cast<std::ptrdiff_t>(out.numFrames * whole.numChannels));
  auto tail = std::make_shared<mp::SampleTail>();
  tail->totalFrames = whole.numFrames;
  tail->read = [all, fileChannels](int64_t start, int n, float* dest, int ch) -> int64_t {
    const int64_t frames = static_cast<int64_t>(all->size()) / fileChannels;
    const int64_t got = std::max<int64_t>(0, std::min<int64_t>(n, frames - start));
    if (ch == fileChannels) {
      std::memcpy(dest, all->data() + start * fileChannels, static_cast<size_t>(got * ch) * sizeof(float));
    } else {
      for (int64_t f = 0; f < got; ++f)
        for (int c = 0; c < ch; ++c)
          dest[f * ch + c] = (*all)[static_cast<size_t>((start + f) * fileChannels + std::min(c, fileChannels - 1))];
    }
    return got;
  };
  out.tail = std::move(tail);
  return out;
}

// One pipe: attack sample 1, release sample 2.
struct Pipe {
  mp::Pipe pipe;
  mp::SampleBuffer attack, release;
  Pipe() {
    mp::PipeLayer layer;
    layer.layerId = 1;
    mp::AttackSample a;
    a.id = 11;
    a.sample.sampleId = 1;
    layer.attacks.push_back(a);
    mp::ReleaseSample r;
    r.id = 21;
    r.sample.sampleId = 2;
    layer.releases.push_back(r);
    pipe.pipeId = 100;
    pipe.midiNote = 69;
    pipe.layers.push_back(std::move(layer));
  }
  mp::SampleProvider provider() {
    return [this](mp::Id id) -> const mp::SampleBuffer* {
      if (id == 1) return &attack;
      if (id == 2) return &release;
      return nullptr;
    };
  }
};

// Until the streamer has read all it can: two passes in a row that read
// nothing, after at least `minMs`. Up to two seconds: a busy build machine can
// keep the thread waiting.
void letStreamerCatchUp(const mp::VoiceEngine& eng, int minMs) {
  std::this_thread::sleep_for(std::chrono::milliseconds(minMs));
  int64_t pass = eng.streamerPasses();
  int64_t reads = eng.streamReads();
  int quiet = 0;
  for (int i = 0; i < 400 && quiet < 2; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if (eng.streamerPasses() == pass) continue;
    pass = eng.streamerPasses();
    const int64_t now = eng.streamReads();
    quiet = now == reads ? quiet + 1 : 0;
    reads = now;
  }
}

struct Render {
  std::vector<float> out;
  int64_t underruns = 0;
};

// What one case plays: the pipe at `ratio`, a key held `holdBlocks` and let
// go, with or without a tremulant in motion, `blocks` blocks of 256 in all.
struct Case {
  const char* name;
  double ratio;
  int holdBlocks;
  int blocks;
  bool oneShot;        // an attack with no loop, walking off its head mid-note
  bool crossfade;      // a release crossfade over the attack
  bool tremulant;
};

// The case rendered, the streamer given a full pass at the note-off and every
// four blocks after: live it has each block's few milliseconds, and a ring is
// due again only once half of it is free. A ring of a quarter of a second, so
// a long release goes round it many times.
Render play(Pipe& p, const Case& c, mp::simd::Isa isa) {
  mp::VoiceEngine eng;
  eng.setStreamSeconds(0.25);
  eng.prepare(kRate, 8, 2, 256);
  eng.setSimdIsa(isa);
  eng.setSampleProvider(p.provider());
  if (c.crossfade) eng.setReleaseCrossfade(40.0f, mp::VoiceEngine::ReleaseCurve::EqualPower);
  mp::VoiceEngine::TremMod trem;
  if (c.tremulant) eng.setTremMods(&trem, 1);
  mp::VoiceStart st;
  st.pipe = &p.pipe;
  st.layer = &p.pipe.layers[0];
  st.ratio = c.ratio;
  st.gain = 0.5f;
  st.oneShot = c.oneShot;
  if (c.tremulant) {
    st.tremIndex = 0;
    st.tremAmpDepth = 0.3f;
    st.tremPitchDepth = 0.2;
  }
  eng.startVoice(st, 1);
  if (c.oneShot) letStreamerCatchUp(eng, 60);
  Render r;
  std::vector<float> l(256), rr(256);
  float* out[2] = {l.data(), rr.data()};
  const int from = c.oneShot ? 0 : c.holdBlocks;
  for (int b = 0; b < c.blocks; ++b) {
    if (b == c.holdBlocks && !c.oneShot) {
      eng.noteOff(1, mp::NoteRelease{});
      letStreamerCatchUp(eng, 60);
    } else if (b > from && (b - from) % 4 == 0 && eng.streamingVoices() > 0) {
      const int64_t passes = eng.streamerPasses();
      const auto giveUp = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
      while (eng.streamerPasses() < passes + 2 && std::chrono::steady_clock::now() < giveUp)
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    // A tremulant swinging across each block, a little differently each time.
    trem.ampStart = 0.5f * static_cast<float>(std::sin(0.7 * b));
    trem.ampStep = 0.002f;
    trem.pitchStart = 0.3 * std::sin(0.7 * b);
    trem.pitchStep = 0.001;
    std::fill(l.begin(), l.end(), 0.0f);
    std::fill(rr.begin(), rr.end(), 0.0f);
    eng.render(out, 2, 256);
    r.out.insert(r.out.end(), l.begin(), l.end());
    r.out.insert(r.out.end(), rr.begin(), rr.end());
  }
  r.underruns = eng.streamUnderruns();
  return r;
}

}  // namespace

// A streamed render is the render of the same samples held whole, to the bit:
// the frames only come from somewhere else. Every case on the per-frame path
// and on every vector unit, the streamer given time to fill the ring, so what
// is compared is the reading of the ring and nothing else.
class StreamRunsExactTest final : public mp::test::Test {
public:
  StreamRunsExactTest() : Test("functional.samples.stream-runs-exact", Category::Functional) {}
  void run() override {
    const Case cases[] = {
        {"release", 1.0, 6, 70, false, false, false},
        {"release off pitch", 1.37, 6, 60, false, false, false},
        {"release below pitch", 0.71, 6, 80, false, false, false},
        {"release with a crossfade", 1.13, 6, 70, false, true, false},
        {"release under a tremulant", 1.0, 6, 70, false, false, true},
        {"one-shot streaming mid-note", 1.21, 0, 70, true, false, false},
    };
    std::vector<mp::simd::Isa> isas{mp::simd::Isa::None};
    for (const auto isa : mp::simd::available()) isas.push_back(isa);
    for (const int channels : {1, 2}) {
      Pipe held, streamed;
      held.attack = tone(330.0, 9600, channels, true);
      // Three seconds of release: a resident head of 2000 frames, and the
      // ring a quarter of a second, so the voice goes round it many times.
      held.release = tone(165.0, 3 * 48000, channels, false);
      streamed.attack = held.attack;
      streamed.release = streamedOf(held.release, 2000);
      Pipe heldShot, streamedShot;
      heldShot.attack = tone(250.0, 3 * 48000, channels, false);
      heldShot.release = held.release;
      streamedShot.attack = streamedOf(heldShot.attack, 3000);
      streamedShot.release = held.release;
      MP_CHECK(streamed.release.streams() && streamedShot.attack.streams(), "the streamed forms stream");
      for (const auto& c : cases) {
        Pipe& h = c.oneShot ? heldShot : held;
        Pipe& s = c.oneShot ? streamedShot : streamed;
        for (const auto isa : isas) {
          const std::string what = std::string(c.name) + ", " + std::to_string(channels) + " channel(s), " +
                                   mp::simd::isaName(isa);
          const Render memory = play(h, c, isa);
          const Render disk = play(s, c, isa);
          MP_CHECK(disk.underruns == 0, what + ": no underrun, got " + std::to_string(disk.underruns));
          size_t differ = 0;
          float worst = 0.0f;
          for (size_t i = 0; i < memory.out.size() && i < disk.out.size(); ++i)
            if (std::memcmp(&memory.out[i], &disk.out[i], sizeof(float)) != 0) {
              ++differ;
              worst = std::max(worst, std::fabs(memory.out[i] - disk.out[i]));
            }
          double level = 0.0;
          for (size_t i = memory.out.size() / 2; i < memory.out.size(); ++i)
            level = std::max(level, static_cast<double>(std::fabs(memory.out[i])));
          MP_CHECK(level > 0.01, what + ": the streamed part sounds");
          MP_CHECK(memory.out.size() == disk.out.size() && differ == 0,
                   what + ": streamed the same as held whole, to the bit; " + std::to_string(differ) +
                       " samples differ, at most " + std::to_string(worst));
        }
      }
    }
  }

};
static StreamRunsExactTest g_streamRunsExact;

namespace {

// A full organ let go: `voices` streamed releases of four seconds, stereo,
// started together, as every pipe of a registration is at a chord's note-off.
struct Chord {
  Pipe pipe;
  Chord(int64_t head, bool streamed) {
    pipe.attack = tone(330.0, 4800, 2, true);
    const auto whole = tone(110.0, 4 * 48000, 2, false);
    pipe.release = streamed ? streamedOf(whole, head) : whole;
  }
};

struct ChordRun {
  double renderSeconds = 0.0;  // wall time inside render()
  double cpuSeconds = 0.0;     // processor time inside render(), every thread
  int64_t underruns = 0;
  int64_t reads = 0;
};

// The chord held 8 blocks and let go, then `blocks` blocks of 256. Paced at
// `speed` times real time when it is above 0, as fast as it goes otherwise.
ChordRun playChord(Chord& c, int voices, int blocks, double speed) {
  mp::VoiceEngine eng;
  eng.prepare(kRate, voices, 2, 256);
  eng.setSampleProvider(c.pipe.provider());
  for (int i = 0; i < voices; ++i) {
    mp::VoiceStart st;
    st.pipe = &c.pipe.pipe;
    st.layer = &c.pipe.pipe.layers[0];
    st.ratio = 1.0 + 0.0007 * (i % 89);
    st.gain = 0.01f;
    eng.startVoice(st, static_cast<uint64_t>(i + 1));
  }
  std::vector<float> l(256), r(256);
  float* out[2] = {l.data(), r.data()};
  ChordRun run;
  const auto blockTime = std::chrono::duration<double>(256.0 / kRate / std::max(speed, 1e-9));
  const auto start = std::chrono::steady_clock::now();
  for (int b = 0; b < 8 + blocks; ++b) {
    if (b == 8)
      for (int i = 0; i < voices; ++i) eng.noteOff(static_cast<uint64_t>(i + 1), mp::NoteRelease{});
    if (speed > 0.0) {
      const auto due = start + std::chrono::duration_cast<std::chrono::steady_clock::duration>(blockTime * b);
      std::this_thread::sleep_until(due);
    }
    std::fill(l.begin(), l.end(), 0.0f);
    std::fill(r.begin(), r.end(), 0.0f);
    const auto t0 = std::chrono::steady_clock::now();
    const std::clock_t c0 = std::clock();
    eng.render(out, 2, 256);
    if (b >= 8) {
      run.cpuSeconds += static_cast<double>(std::clock() - c0) / CLOCKS_PER_SEC;
      run.renderSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    }
  }
  run.underruns = eng.streamUnderruns();
  run.reads = eng.streamReads();
  return run;
}

}  // namespace

// A heavy chord of streamed releases at the default head and ring, played
// at twice real time: the streamer keeps every ring ahead of its voice.
class StreamRunsUnderrunTest final : public mp::test::Test {
public:
  StreamRunsUnderrunTest() : Test("functional.samples.stream-runs-underruns", Category::Functional) {}
  void run() override {
    // The default head, a second.
    Chord c(48000, true);
    const ChordRun r = playChord(c, 256, 600, 2.0);
    std::printf("        256 streamed releases at twice real time: %lld underruns, %lld reads\n",
                static_cast<long long>(r.underruns), static_cast<long long>(r.reads));
    MP_CHECK(r.reads > 256, "the streamer read the releases");
    MP_CHECK(r.underruns == 0, "no underrun, got " + std::to_string(r.underruns));
  }
};
static StreamRunsUnderrunTest g_streamRunsUnderruns;

// What streaming costs: the same chord of releases from memory and streamed
// with a head of a fifth of a second, as the real-set probe streams them,
// rendered as fast as it goes. The streamed render within 1.25 times the
// render from memory.
class StreamRunsPerfTest final : public mp::test::Test {
public:
  StreamRunsPerfTest() : Test("perf.samples.stream-runs", Category::Perf) {}
  void run() override {
    constexpr int kVoices = 256, kBlocks = 700;
    Chord memory(0, false), disk(9600, true);
    double best = 1e9, bestMemory = 1e9;
    ChordRun shown;
    for (int pass = 0; pass < 3; ++pass) {
      const ChordRun m = playChord(memory, kVoices, kBlocks, 0.0);
      const ChordRun s = playChord(disk, kVoices, kBlocks, 0.0);
      bestMemory = std::min(bestMemory, m.cpuSeconds);
      if (s.cpuSeconds < best) {
        best = s.cpuSeconds;
        shown = s;
      }
    }
    const double ratio = best / bestMemory;
    std::printf("        %d releases, %d blocks: memory %.3f s, streamed %.3f s (%.2fx), %lld underruns\n",
                kVoices, kBlocks, bestMemory, best, ratio, static_cast<long long>(shown.underruns));
    MP_CHECK(ratio < 1.25, "a streamed render within 1.25x of memory, got " + std::to_string(ratio) + "x");
  }
};
static StreamRunsPerfTest g_streamRunsPerf;

#endif
