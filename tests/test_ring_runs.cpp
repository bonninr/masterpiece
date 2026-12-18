// Streamed release tails read from the voice's ring a run of frames at a
// time (#1473): the same samples as reading it one sample at a time, to the
// bit, and the time each takes.
#include "MpTest.h"

#include "../src/mp_sampler/SimdRun.h"
#include "../src/mp_sampler/VoiceEngine.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using mp::test::Category;

namespace {

constexpr double kRate = 48000.0;

// A release recording: a decaying chord of two partials, `channels` wide.
std::vector<float> releaseFrames(int frames, int channels) {
  std::vector<float> all(static_cast<size_t>(frames) * static_cast<size_t>(channels));
  for (int i = 0; i < frames; ++i)
    for (int c = 0; c < channels; ++c) {
      const double t = i / kRate;
      all[static_cast<size_t>(i) * static_cast<size_t>(channels) + static_cast<size_t>(c)] = static_cast<float>(
          std::exp(-1.5 * t) * (0.5 * std::sin(2.0 * 3.141592653589793 * (220.0 + 3.0 * c) * t) +
                                0.25 * std::sin(2.0 * 3.141592653589793 * 659.0 * t)));
    }
  return all;
}

// The whole recording held in memory.
mp::SampleBuffer whole(const std::vector<float>& all, int channels) {
  mp::SampleBuffer b;
  b.numChannels = channels;
  b.sampleRate = kRate;
  b.numFrames = static_cast<int64_t>(all.size() / static_cast<size_t>(channels));
  b.frames = all;
  return b;
}

// Its first `head` frames held, the rest read from a "disk" in memory. A disk
// that never answers leaves every voice short past its head.
mp::SampleBuffer streamed(const std::vector<float>& all, int channels, int64_t head, bool answers = true) {
  auto disk = std::make_shared<std::vector<float>>(all);
  mp::SampleBuffer b;
  b.numChannels = channels;
  b.sampleRate = kRate;
  const int64_t total = static_cast<int64_t>(all.size() / static_cast<size_t>(channels));
  b.numFrames = std::min(head, total);
  b.frames.assign(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(b.numFrames * channels));
  auto tail = std::make_shared<mp::SampleTail>();
  tail->totalFrames = total;
  tail->read = [disk, channels, answers](int64_t start, int n, float* dest, int ch) -> int64_t {
    if (!answers) return 0;
    for (int f = 0; f < n; ++f)
      for (int c = 0; c < ch; ++c) {
        const size_t src = static_cast<size_t>(start + f) * static_cast<size_t>(channels) +
                           static_cast<size_t>(std::min(c, channels - 1));
        dest[static_cast<size_t>(f) * static_cast<size_t>(ch) + static_cast<size_t>(c)] =
            src < disk->size() ? (*disk)[src] : 0.0f;
      }
    return n;
  };
  b.tail = std::move(tail);
  return b;
}

// A held tone, looped, for the attack the release follows.
mp::SampleBuffer attackTone(int channels) {
  mp::SampleBuffer b;
  b.numChannels = channels;
  b.sampleRate = kRate;
  b.numFrames = 9600;
  b.frames.resize(static_cast<size_t>(b.numFrames) * static_cast<size_t>(channels));
  for (int64_t i = 0; i < b.numFrames; ++i)
    for (int c = 0; c < channels; ++c)
      b.frames[static_cast<size_t>(i) * static_cast<size_t>(channels) + static_cast<size_t>(c)] =
          static_cast<float>(0.4 * std::sin(2.0 * 3.141592653589793 * 220.0 * static_cast<double>(i) / kRate));
  b.loopStart = 4800;
  b.loopEnd = 9600;
  return b;
}

struct Organ {
  mp::Pipe pipe;
  mp::SampleBuffer attack;
  mp::SampleBuffer release;
  Organ(mp::SampleBuffer a, mp::SampleBuffer r, double crossfadeMs) : attack(std::move(a)), release(std::move(r)) {
    mp::PipeLayer layer;
    layer.layerId = 1;
    mp::AttackSample as;
    as.id = 11;
    as.sample.sampleId = 1;
    layer.attacks.push_back(as);
    mp::ReleaseSample rs;
    rs.id = 21;
    rs.sample.sampleId = 2;
    rs.releaseCrossfadeMs = crossfadeMs;
    layer.releases.push_back(rs);
    pipe.pipeId = 100;
    pipe.midiNote = 57;
    pipe.layers.push_back(std::move(layer));
  }
  mp::SampleProvider provider() {
    return [this](mp::Id id) -> const mp::SampleBuffer* {
      return id == 1 ? &attack : id == 2 ? &release : nullptr;
    };
  }
};

// Until the streamer has read all it will: two of its passes in a row that
// read nothing more. Up to two seconds: a busy machine keeps it waiting.
void settle(const mp::VoiceEngine& eng) {
  int64_t pass = eng.streamerPasses();
  int64_t reads = eng.streamReads();
  int quiet = 0;
  for (int i = 0; i < 2000 && quiet < 2; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (eng.streamerPasses() == pass) continue;
    pass = eng.streamerPasses();
    const int64_t now = eng.streamReads();
    quiet = now == reads ? quiet + 1 : 0;
    reads = now;
  }
}

struct Setup {
  mp::simd::Isa isa = mp::simd::Isa::None;
  bool runs = true;
  int voices = 1;
  int block = 256;
  int heldBlocks = 2;
  int releaseBlocks = 40;
  double streamSeconds = 2.0;
  bool settleEachBlock = false;
};

struct Result {
  std::vector<float> out;
  double releaseSeconds = 0.0;
  int64_t underruns = 0;
  uint64_t simdFrames = 0;
};

// `voices` keys held for a few blocks and let go, their releases rendered.
// The streamer is given time to fill the rings at the note-off and, on
// request, after every block, so two renders see the same frames published.
Result play(Organ& organ, const Setup& s) {
  mp::VoiceEngine eng;
  eng.setStreamSeconds(s.streamSeconds);
  eng.prepare(kRate, s.voices, 2, s.block);
  eng.setSimdIsa(s.isa);
  eng.setRingRunReads(s.runs);
  eng.setSampleProvider(organ.provider());
  for (int k = 0; k < s.voices; ++k) {
    mp::VoiceStart st;
    st.pipe = &organ.pipe;
    st.layer = &organ.pipe.layers[0];
    // Slightly apart, so the cursors fall between frames, differently.
    st.ratio = 1.0 + 0.00037 * (k % 53);
    st.gain = 0.05f;
    eng.startVoice(st, static_cast<uint64_t>(k + 1));
  }
  Result r;
  std::vector<float> l(static_cast<size_t>(s.block)), rr(static_cast<size_t>(s.block));
  float* out[2] = {l.data(), rr.data()};
  const auto block = [&] {
    std::fill(l.begin(), l.end(), 0.0f);
    std::fill(rr.begin(), rr.end(), 0.0f);
    eng.render(out, 2, s.block);
    r.out.insert(r.out.end(), l.begin(), l.end());
    r.out.insert(r.out.end(), rr.begin(), rr.end());
  };
  for (int b = 0; b < s.heldBlocks; ++b) block();
  for (int k = 0; k < s.voices; ++k) eng.noteOff(static_cast<uint64_t>(k + 1), mp::NoteRelease{});
  settle(eng);
  for (int b = 0; b < s.releaseBlocks; ++b) {
    const auto t0 = std::chrono::steady_clock::now();
    block();
    r.releaseSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (s.settleEachBlock) settle(eng);
  }
  r.underruns = eng.streamUnderruns();
  r.simdFrames = eng.simdFrames();
  return r;
}

size_t differing(const std::vector<float>& a, const std::vector<float>& b) {
  if (a.size() != b.size()) return std::max(a.size(), b.size());
  size_t n = 0;
  for (size_t i = 0; i < a.size(); ++i)
    if (std::memcmp(&a[i], &b[i], sizeof(float)) != 0) ++n;
  return n;
}

double energy(const std::vector<float>& v, size_t from) {
  double e = 0.0;
  for (size_t i = from; i < v.size(); ++i) e += static_cast<double>(v[i]) * v[i];
  return e;
}

} // namespace

// Every way the per-frame path reads a ring: past the resident head, across
// the ring's wrap, to the file's end, under a release crossfade that reaches
// past the head, and with the disk not keeping up. Read a run at a time and
// a sample at a time: the same samples, to the bit.
class RingRunReadsTest final : public mp::test::Test {
public:
  RingRunReadsTest() : Test("functional.voice.ring-run-reads", Category::Functional) {}
  void run() override {
    for (const int channels : {1, 2}) {
      const auto all = releaseFrames(14000, channels);
      const std::string w = channels == 1 ? "mono" : "stereo";
      // A ring of a tenth of a second: the tail of 13,000 frames past its
      // head of 1,000 goes round it nearly three times.
      Setup s;
      s.block = 1024;
      s.releaseBlocks = 15;
      s.streamSeconds = 0.1;
      s.settleEachBlock = true;
      // Frame by frame, everything: the per-frame path reads the whole tail.
      {
        Organ organ(attackTone(channels), streamed(all, channels, 1000), 10.0);
        Organ memory(attackTone(channels), whole(all, channels), 10.0);
        s.isa = mp::simd::Isa::None;
        s.runs = false;
        const auto one = play(organ, s);
        s.runs = true;
        const auto runs = play(organ, s);
        const auto held = play(memory, s);
        MP_CHECK(energy(one.out, one.out.size() / 2) > 1e-3, w + ": the streamed tail sounds");
        MP_CHECK(one.underruns == 0 && runs.underruns == 0, w + ": the streamer kept ahead");
        MP_CHECK(differing(one.out, runs.out) == 0,
                 w + ": frame by frame, a run at a time renders what a sample at a time does; " +
                     std::to_string(differing(one.out, runs.out)) + " samples differ");
        float worst = 0.0f;
        for (size_t i = 0; i < held.out.size() && i < runs.out.size(); ++i)
          worst = std::max(worst, std::fabs(held.out[i] - runs.out[i]));
        MP_CHECK(held.out.size() == runs.out.size() && worst < 1e-6f,
                 w + ": and what the release held whole renders, within rounding; at most " + std::to_string(worst));
      }
      // A crossfade of 150 ms over a head of 21 ms: the tail fades in on the
      // per-frame path, from the ring, on every vector unit as without one.
      for (const auto isa : mp::simd::available()) {
        Organ organ(attackTone(channels), streamed(all, channels, 1000), 150.0);
        s.isa = isa;
        s.runs = false;
        const auto one = play(organ, s);
        s.runs = true;
        const auto runs = play(organ, s);
        const std::string what = w + ", " + mp::simd::isaName(isa);
        MP_CHECK(one.underruns == 0 && runs.underruns == 0, what + ": the streamer kept ahead");
        MP_CHECK(differing(one.out, runs.out) == 0,
                 what + ": under a crossfade past the head, the same samples; " +
                     std::to_string(differing(one.out, runs.out)) + " differ");
      }
      // A disk that never answers: past its head every voice is short. The
      // same silence, and the shortfall counted both ways.
      {
        Organ organ(attackTone(channels), streamed(all, channels, 1000, false), 10.0);
        Setup d;
        d.isa = mp::simd::detect();
        d.voices = 4;
        d.releaseBlocks = 30;
        d.runs = false;
        const auto one = play(organ, d);
        d.runs = true;
        const auto runs = play(organ, d);
        MP_CHECK(one.underruns > 0 && runs.underruns > 0,
                 w + ": the shortfall is counted: " + std::to_string(one.underruns) + " a sample at a time, " +
                     std::to_string(runs.underruns) + " a run at a time");
        MP_CHECK(differing(one.out, runs.out) == 0,
                 w + ": a voice the disk left short renders the same; " +
                     std::to_string(differing(one.out, runs.out)) + " samples differ");
      }
    }
  }
};
static RingRunReadsTest g_ringRunReads;

// The time a streamed release tail takes on the per-frame path, read from
// the ring a run at a time against a sample at a time, beside the same tail
// held in memory. 128 voices let go together, a second of their releases
// each: frame by frame on every frame (a computer without a vector unit),
// and with the disk not keeping up (every voice short past its head, as
// when a full chord on every stop is let go at once). The fastest of three.
class RingRunReadsPerfTest final : public mp::test::Test {
public:
  RingRunReadsPerfTest() : Test("perf.voice.streamed-release", Category::Perf) {}
  void run() override {
    constexpr int kVoices = 128;
    constexpr int kChannels = 2;
    const auto all = releaseFrames(72000, kChannels);
    Organ memory(attackTone(kChannels), whole(all, kChannels), 10.0);
    Organ disk(attackTone(kChannels), streamed(all, kChannels, 9600), 10.0);
    Organ slow(attackTone(kChannels), streamed(all, kChannels, 9600, false), 10.0);
    const auto fastest = [&](Organ& organ, mp::simd::Isa isa, bool runs) {
      Setup s;
      s.isa = isa;
      s.runs = runs;
      s.voices = kVoices;
      s.releaseBlocks = 190; // a second of releases, 0.8 s of it streamed
      double best = 1e9;
      for (int rep = 0; rep < 3; ++rep) best = std::min(best, play(organ, s).releaseSeconds);
      return best;
    };
    const auto none = mp::simd::Isa::None;
    const double held = fastest(memory, none, true);
    const double one = fastest(disk, none, false);
    const double runs = fastest(disk, none, true);
    std::printf("        frame by frame, %d voices: %.3f s held in memory, streamed %.3f s a sample at a time"
                " (%.2fx), %.3f s a run at a time (%.2fx)\n",
                kVoices, held, one, one / held, runs, runs / held);
    const auto isa = mp::simd::detect();
    const double heldV = fastest(memory, isa, true);
    const double keptUp = fastest(disk, isa, true);
    std::printf("        %s, %d voices: %.3f s held in memory, %.3f s streamed (%.2fx)\n", mp::simd::isaName(isa),
                kVoices, heldV, keptUp, keptUp / heldV);
    const double shortOne = fastest(slow, isa, false);
    const double shortRuns = fastest(slow, isa, true);
    std::printf("        %s, every voice short past its head: %.3f s held in memory, %.3f s a sample at a time"
                " (%.2fx), %.3f s a run at a time (%.2fx)\n",
                mp::simd::isaName(isa), heldV, shortOne, shortOne / heldV, shortRuns, shortRuns / heldV);
    MP_CHECK(runs < one * 1.05, "a run at a time is not slower than a sample at a time");
  }
};
static RingRunReadsPerfTest g_ringRunReadsPerf;

// A streamed release whose pipe has shelves (#1749): the head filtered at
// load, the tail filtered by the streamer as it reads, against the whole
// release filtered at once and held. One sound, within rounding.
class StreamedShelvesTest final : public mp::test::Test {
public:
  StreamedShelvesTest() : Test("functional.voice.streamed-shelves", Category::Functional) {}
  void run() override {
    for (const int channels : {1, 2}) {
      const std::string w = channels == 1 ? "mono" : "stereo";
      const auto all = releaseFrames(14000, channels);
      std::vector<std::array<float, 5>> shelves(2);
      mp::layerShelfFigures(kRate, 2.0, 100.0, -6.0, shelves[0].data());
      mp::layerShelfFigures(kRate, 0.539, 100.0, 4.0, shelves[1].data());
      // The whole release filtered at once, as the load filters a held one.
      auto filtered = all;
      for (const auto& q : shelves)
        for (int c = 0; c < channels; ++c) {
          float z1 = 0.0f, z2 = 0.0f;
          for (size_t i = static_cast<size_t>(c); i < filtered.size(); i += static_cast<size_t>(channels)) {
            const float in = filtered[i];
            const float o = q[0] * in + z1;
            z1 = q[1] * in - q[3] * o + z2;
            z2 = q[2] * in - q[4] * o;
            filtered[i] = o;
          }
        }
      // Its head from the filtered release, its tail read raw and filtered
      // by the streamer.
      auto head = streamed(all, channels, 1000);
      head.frames.assign(filtered.begin(), filtered.begin() + 1000 * channels);
      auto tail = std::const_pointer_cast<mp::SampleTail>(head.tail);
      tail->shelves = shelves;
      head.shelfBaked = true;
      auto held = whole(filtered, channels);
      held.shelfBaked = true;
      Organ organ(attackTone(channels), std::move(head), 10.0);
      Organ memory(attackTone(channels), std::move(held), 10.0);
      Setup s;
      s.block = 1024;
      s.releaseBlocks = 15;
      s.streamSeconds = 0.1;
      s.settleEachBlock = true;
      const auto a = play(organ, s);
      const auto b = play(memory, s);
      float worst = 0.0f;
      for (size_t i = 0; i < a.out.size() && i < b.out.size(); ++i)
        worst = std::max(worst, std::fabs(a.out[i] - b.out[i]));
      MP_CHECK(energy(a.out, a.out.size() / 2) > 1e-4, w + ": the streamed tail sounds");
      MP_CHECK(a.underruns == 0, w + ": the streamer kept ahead");
      MP_CHECK(a.out.size() == b.out.size() && worst < 1e-6f,
               w + ": the streamed release filtered in its head and tail renders what the whole one filtered does; at most " +
                   std::to_string(worst));
    }
  }
};
static StreamedShelvesTest g_streamedShelves;
