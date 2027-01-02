#include "test_core.h"

// setWorkerHook(): what joins the render workers to Apple's audio workgroup
// runs once on each worker, on that worker, and again each time it is set.
class VoiceEngineWorkerHookTest final : public mp::test::Test {
public:
  VoiceEngineWorkerHookTest()
    : Test("functional.voice.worker-hook", Category::Functional) {}

  void run() override {
    constexpr int kVoices = 128;
    constexpr int kFrames = 128;
    voicetest::Fixture fx;
    mp::VoiceEngine e;
    e.prepare(48000.0, kVoices, 2, kFrames);
    e.setSampleProvider(fx.provider());
    e.setRenderThreads(4, 8);
    for (int i = 0; i < kVoices; ++i) {
      mp::VoiceStart st;
      st.pipe = &fx.pipe;
      st.layer = &fx.pipe.layers[0];
      st.gain = 0.05f;
      e.startVoice(st, static_cast<uint64_t>(i + 1));
    }

    std::mutex m;
    std::vector<std::thread::id> ran;
    const auto audioThread = std::this_thread::get_id();
    const std::function<void()> hook = [&] {
      const std::lock_guard<std::mutex> lock(m);
      ran.push_back(std::this_thread::get_id());
    };
    e.setWorkerHook(hook);
    std::vector<float> l(kFrames, 0.0f), r(kFrames, 0.0f);
    float* out[2] = {l.data(), r.data()};
    const auto renderSome = [&] {
      for (int block = 0; block < 4; ++block) e.render(out, 2, kFrames);
    };
    const auto runs = [&] {
      const std::lock_guard<std::mutex> lock(m);
      return ran;
    };
    // The workers run it on their own, with nothing to render.
    const auto waitFor = [&](size_t n) {
      for (int k = 0; k < 2000 && runs().size() < n; ++k) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    };

    waitFor(3);
    MP_CHECK(runs().size() == 3, "the workers run the hook before any block");
    renderSome();
    auto seen = runs();
    MP_CHECK(seen.size() == 3, "the hook runs once on each of the three workers");
    const std::set<std::thread::id> distinct(seen.begin(), seen.end());
    MP_CHECK(distinct.size() == 3, "each worker runs it on its own thread");
    MP_CHECK(distinct.count(audioThread) == 0, "the audio thread does not run it");

    renderSome();
    MP_CHECK(runs().size() == 3, "blocks after it do not run it again");

    e.setWorkerHook(hook);
    waitFor(6);
    renderSome();
    MP_CHECK(runs().size() == 6, "set again, it runs again on every worker");

    // A new pool: its workers run the hook set before it.
    e.setRenderThreads(3, 8);
    waitFor(8);
    renderSome();
    MP_CHECK(runs().size() == 8, "the workers of a new pool run it too");

    e.setWorkerHook({});
    renderSome();
    MP_CHECK(runs().size() == 8, "an empty hook does nothing");

    // Render threads held for 200 ms. The block ends long before: a few voices
    // are the audio thread's alone, and of enough voices to share it takes what
    // the held threads have not begun. A busy test machine can stop the audio
    // thread for 20 ms.
    static constexpr int kHeldMs = 200;
    constexpr double kLongBefore = kHeldMs / 2.0;
    const std::function<void()> held = [] { std::this_thread::sleep_for(std::chrono::milliseconds(kHeldMs)); };
    e.setWorkerHook(held);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const auto timed = [&] {
      const auto t0 = std::chrono::steady_clock::now();
      e.render(out, 2, kFrames);
      return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    };
    const double shared = timed();
    MP_CHECK(e.enoughVoicesToShare(), "128 voices are shared with no part of the block asked");
    MP_CHECK(shared < kLongBefore, "a shared block goes on when a thread is held: " + std::to_string(shared) + " ms");
    e.setShareFrom(0.15);
    // The cost of a voice back at the slow computer's figure. A busy test
    // machine times the blocks above slower, and that cost alone would have
    // the 128 voices shared.
    for (int i = 0; i < 400; ++i) e.noteVoiceCost(1.0e-12);
#if !(defined(__APPLE__) && defined(__x86_64__))
    // An Intel build on an Apple silicon runner runs translated, slow enough
    // that 128 voices are worth sharing there.
    MP_CHECK(!e.enoughVoicesToShare(), "128 voices are too little work to share");
#endif
    e.setWorkerHook(held);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const double alone = timed();
    MP_CHECK(alone < kLongBefore, "the audio thread alone ends in time: " + std::to_string(alone) + " ms");
    e.setWorkerHook({});
  }
};
static VoiceEngineWorkerHookTest g_voiceWorkerHook;

// A slow computer (#1704): what a voice costs here, timed, decides when the
// threads share. And the voices of the whole block count, whatever bus they
// sound on.
class VoiceEngineShareSlowComputerTest final : public mp::test::Test {
public:
  VoiceEngineShareSlowComputerTest() : Test("functional.voice.share-slow-computer", Category::Functional) {}

  void run() override {
    constexpr int kFrames = 256;
    voicetest::Fixture fx;
    const auto fill = [&](mp::VoiceEngine& e, int n, int buses) {
      for (int i = 0; i < n; ++i) {
        mp::VoiceStart st;
        st.pipe = &fx.pipe;
        st.layer = &fx.pipe.layers[0];
        st.gain = 0.01f;
        st.busIndex = i % buses;
        e.startVoice(st, static_cast<uint64_t>(i + 1));
      }
    };
    std::vector<float> l(kFrames), r(kFrames);
    float* out[2] = {l.data(), r.data()};

    {
      mp::VoiceEngine e;
      e.prepare(48000.0, 256, 2, kFrames);
      e.setSampleProvider(fx.provider());
      e.setShareFrom(0.15);
      e.setRenderThreads(4, 8);
      fill(e, 128, 1);
      e.render(out, 2, kFrames);
      // Whatever this computer timed: a fast computer's cost.
      for (int k = 0; k < 400; ++k) e.noteVoiceCost(1.0e-9);
      MP_CHECK(!e.enoughVoicesToShare(), "128 voices of a fast computer stay on the audio thread");
      // Four times the cost of a fast computer: a Raspberry Pi.
      for (int k = 0; k < 2; ++k) e.noteVoiceCost(1.0e-7);
      MP_CHECK(e.voiceFrameSeconds() > 5.0e-8, "a slow voice raises the cost at once: " +
                                                     std::to_string(e.voiceFrameSeconds()));
      MP_CHECK(e.enoughVoicesToShare(), "128 voices of a slow computer are shared");
      e.noteVoiceCost(1.0e-9);
      MP_CHECK(e.enoughVoicesToShare(), "one quick block leaves the sharing on");
      for (int k = 0; k < 400; ++k) e.noteVoiceCost(1.0e-9);
      MP_CHECK(std::fabs(e.voiceFrameSeconds() - 6.0e-9) < 1e-12, "the cost never falls below a fast computer's");
      MP_CHECK(!e.enoughVoicesToShare(), "quick blocks bring the audio thread back alone");
    }

    // Four buses of 160 voices, fixed shares: no bus alone is worth sharing,
    // the block is, and the render threads take part.
    for (const bool chunks : {false, true}) {
      mp::VoiceEngine e;
      mp::VoiceEngine::ParallelTuning t;
      t.dynamic = chunks;
      e.setParallelTuning(t);
      e.setBusCount(4);
      e.prepare(48000.0, 640, 2, kFrames);
      e.setSampleProvider(fx.provider());
      e.setShareFrom(0.15);
      e.setRenderThreads(4, 8);
      e.setTiming(true);
      fill(e, 640, 4);
      std::vector<std::vector<float>> planes(8, std::vector<float>(kFrames));
      float* p[4][2];
      for (int b = 0; b < 4; ++b)
        for (int c = 0; c < 2; ++c) p[b][c] = planes[static_cast<size_t>(2 * b + c)].data();
      float* const* buses[4] = {p[0], p[1], p[2], p[3]};
      const auto busy = [&e] {
        int64_t sum = 0;
        for (const int64_t ns : e.threadBusyNs()) sum += ns;
        return sum;
      };
      // The audio thread waits for no thread that has taken nothing yet, and
      // on a busy computer the others may wake some blocks late.
      for (int n = 0; n < 4 || (n < 4000 && busy() == 0); ++n) e.renderBuses(buses, 4, 2, kFrames);
      MP_CHECK(busy() > 0, std::string(chunks ? "chunks" : "fixed shares") +
                               ": the render threads share 640 voices on four buses");
    }
  }
};
static VoiceEngineShareSlowComputerTest g_voiceShareSlowComputer;

class VoiceEngineThreadingTest final : public mp::test::Test {
public:
  VoiceEngineThreadingTest()
    : Test("functional.voice.threading", Category::Functional) {}

  static void fill(mp::VoiceEngine& e, voicetest::Fixture& fx, int n) {
    for (int i = 0; i < n; ++i) {
      mp::VoiceStart st;
      st.pipe = &fx.pipe;
      st.layer = &fx.pipe.layers[0];
      st.ratio = 1.0 + 0.0007 * (i % 53); // detuned, like a real chord
      st.gain = 0.05f;
      st.busIndex = i % 3;
      e.startVoice(st, static_cast<uint64_t>(i + 1));
    }
  }

  void run() override {
    constexpr int kVoices = 256;
    constexpr int kFrames = 256;

    voicetest::Fixture fxA, fxB;
    mp::VoiceEngine single, multi;
    single.prepare(48000.0, kVoices, 2, kFrames);
    multi.prepare(48000.0, kVoices, 2, kFrames);
    single.setSampleProvider(fxA.provider());
    multi.setSampleProvider(fxB.provider());

    // Four threads, and a threshold low enough that it actually splits.
    multi.setRenderThreads(4, 8);
    MP_CHECK(multi.renderThreads() == 4, "the pool reports its thread count");
    MP_CHECK(single.renderThreads() == 1, "the default is inline rendering");

    fill(single, fxA, kVoices);
    fill(multi, fxB, kVoices);
    MP_CHECK(single.activeVoiceCount() == kVoices, "single-threaded pool full");
    MP_CHECK(multi.activeVoiceCount() == kVoices, "multi-threaded pool full");

    std::vector<float> sl(kFrames, 0.0f), sr(kFrames, 0.0f);
    std::vector<float> ml(kFrames, 0.0f), mr(kFrames, 0.0f);
    float* sOut[2] = {sl.data(), sr.data()};
    float* mOut[2] = {ml.data(), mr.data()};

    // Several blocks: cursors advance, so a threading bug shows up as drift
    // rather than only as a first-block difference.
    for (int block = 0; block < 8; ++block) {
      std::fill(sl.begin(), sl.end(), 0.0f);
      std::fill(sr.begin(), sr.end(), 0.0f);
      std::fill(ml.begin(), ml.end(), 0.0f);
      std::fill(mr.begin(), mr.end(), 0.0f);
      single.render(sOut, 2, kFrames);
      multi.render(mOut, 2, kFrames);

      // Numerically equivalent: any difference must be rounding, ~1e-6 on
      // signals of order 1, not a missing or doubled voice.
      for (int i = 0; i < kFrames; ++i) {
        MP_CHECK(std::fabs(sl[i] - ml[i]) < 1e-4f,
                 "threaded rendering matches inline within rounding (left)");
        MP_CHECK(std::fabs(sr[i] - mr[i]) < 1e-4f,
                 "threaded rendering matches inline within rounding (right)");
      }
    }

    // Per-bus rendering must agree too, since that is the path the processor
    // actually takes when an organ has enclosures.
    single.beginBlock();
    multi.beginBlock();
    for (int bus = 0; bus < 3; ++bus) {
      std::fill(sl.begin(), sl.end(), 0.0f);
      std::fill(ml.begin(), ml.end(), 0.0f);
      single.render(sOut, 2, kFrames, bus);
      multi.render(mOut, 2, kFrames, bus);
      for (int i = 0; i < kFrames; ++i)
        MP_CHECK(std::fabs(sl[i] - ml[i]) < 1e-4f,
                 "threaded per-bus rendering matches inline within rounding");
    }

    // Determinism: two identically-configured threaded engines must agree
    // EXACTLY. This is the property a fixed partition and fixed summation
    // order actually buy, and it is what makes a render reproducible.
    {
      voicetest::Fixture f1, f2;
      mp::VoiceEngine e1, e2;
      e1.prepare(48000.0, kVoices, 2, kFrames);
      e2.prepare(48000.0, kVoices, 2, kFrames);
      e1.setSampleProvider(f1.provider());
      e2.setSampleProvider(f2.provider());
      e1.setRenderThreads(4, 8);
      e2.setRenderThreads(4, 8);
      fill(e1, f1, kVoices);
      fill(e2, f2, kVoices);

      std::vector<float> a1(kFrames, 0.0f), a2(kFrames, 0.0f);
      std::vector<float> b1(kFrames, 0.0f), b2(kFrames, 0.0f);
      float* o1[2] = {a1.data(), b1.data()};
      float* o2[2] = {a2.data(), b2.data()};
      for (int block = 0; block < 4; ++block) {
        std::fill(a1.begin(), a1.end(), 0.0f);
        std::fill(b1.begin(), b1.end(), 0.0f);
        std::fill(a2.begin(), a2.end(), 0.0f);
        std::fill(b2.begin(), b2.end(), 0.0f);
        e1.render(o1, 2, kFrames);
        e2.render(o2, 2, kFrames);
        for (int i = 0; i < kFrames; ++i)
          MP_CHECK(a1[i] == a2[i],
                   "threaded rendering is deterministic run to run");
      }
    }

    // A block shorter than the largest the pool was prepared for, which is
    // what a host sends whenever it likes. Each worker's second channel was
    // left holding the block before and summed in again, block after block.
    {
      voicetest::Fixture f1, f2;
      mp::VoiceEngine inlineEng, threaded;
      inlineEng.prepare(48000.0, kVoices, 2, kFrames);
      threaded.prepare(48000.0, kVoices, 2, kFrames);
      inlineEng.setSampleProvider(f1.provider());
      threaded.setSampleProvider(f2.provider());
      threaded.setRenderThreads(4, 8);
      fill(inlineEng, f1, kVoices);
      fill(threaded, f2, kVoices);
      const int shortFrames = kFrames / 4;
      std::vector<float> a1(kFrames, 0.0f), b1(kFrames, 0.0f), a2(kFrames, 0.0f), b2(kFrames, 0.0f);
      float* o1[2] = {a1.data(), b1.data()};
      float* o2[2] = {a2.data(), b2.data()};
      float worstLeft = 0.0f, worstRight = 0.0f;
      for (int block = 0; block < 6; ++block) {
        std::fill(a1.begin(), a1.end(), 0.0f);
        std::fill(b1.begin(), b1.end(), 0.0f);
        std::fill(a2.begin(), a2.end(), 0.0f);
        std::fill(b2.begin(), b2.end(), 0.0f);
        inlineEng.render(o1, 2, shortFrames);
        threaded.render(o2, 2, shortFrames);
        for (int i = 0; i < shortFrames; ++i) {
          worstLeft = std::max(worstLeft, std::fabs(a1[i] - a2[i]));
          worstRight = std::max(worstRight, std::fabs(b1[i] - b2[i]));
        }
      }
      MP_CHECK(worstLeft < 1e-4f, "short blocks: threaded matches inline (left)");
      MP_CHECK(worstRight < 1e-4f,
               "short blocks: threaded matches inline (right, worst " +
                   std::to_string(worstRight) + ")");
    }

    // A block larger than the pool was prepared for must fall back to inline
    // rendering rather than overrun the worker scratch buffers.
    std::vector<float> big(kFrames * 4, 0.0f), big2(kFrames * 4, 0.0f);
    float* bigOut[2] = {big.data(), big2.data()};
    multi.render(bigOut, 2, kFrames * 4);
    for (float x : big) MP_CHECK(std::isfinite(x), "oversized block is safe");

    // Rebuilding the pool while voices sound must not corrupt anything.
    multi.setRenderThreads(2, 8);
    MP_CHECK(multi.renderThreads() == 2, "the pool can be resized");
    multi.render(mOut, 2, kFrames);
    for (float x : ml) MP_CHECK(std::isfinite(x), "audio survives a pool resize");

    // And turning threading off entirely.
    multi.setRenderThreads(1);
    MP_CHECK(multi.renderThreads() == 1, "threading can be disabled");
    multi.render(mOut, 2, kFrames);
    for (float x : ml) MP_CHECK(std::isfinite(x), "audio survives going inline");
  }
};
static VoiceEngineThreadingTest g_voiceThreading;

class VoiceEngineBusTest final : public mp::test::Test {
public:
  VoiceEngineBusTest()
    : Test("functional.voice.buses", Category::Functional) {}

  static double rms(const std::vector<float>& v) {
    double acc = 0.0;
    for (float x : v) acc += static_cast<double>(x) * x;
    return std::sqrt(acc / static_cast<double>(v.size()));
  }

  void run() override {
    voicetest::Fixture fx;
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 16, 1);
    eng.setSampleProvider(fx.provider());

    mp::VoiceStart enclosed;
    enclosed.pipe = &fx.pipe;
    enclosed.layer = &fx.pipe.layers[0];
    enclosed.busIndex = 0;

    mp::VoiceStart open = enclosed;
    open.busIndex = 1;

    MP_CHECK(eng.startVoice(enclosed, 1) >= 0, "enclosed voice started");
    MP_CHECK(eng.startVoice(open, 2) >= 0, "unenclosed voice started");

    std::vector<float> buf(512, 0.0f);
    float* out[1] = {buf.data()};

    // Rendering one bus must produce only that bus's voices.
    eng.beginBlock();
    std::fill(buf.begin(), buf.end(), 0.0f);
    eng.render(out, 1, 512, 0);
    const double busZero = rms(buf);
    MP_CHECK(busZero > 0.0, "bus 0 renders its own voice");

    std::fill(buf.begin(), buf.end(), 0.0f);
    eng.render(out, 1, 512, 1);
    MP_CHECK(rms(buf) > 0.0, "bus 1 renders its own voice");

    // A bus nothing is routed to must be silent, not merely quiet.
    std::fill(buf.begin(), buf.end(), 0.0f);
    eng.render(out, 1, 512, 7);
    MP_CHECK(rms(buf) == 0.0, "an empty bus renders exact silence");

    // Rendering every bus must equal rendering with no filter at all.
    mp::VoiceEngine a, b;
    a.prepare(48000.0, 16, 1);
    b.prepare(48000.0, 16, 1);
    a.setSampleProvider(fx.provider());
    b.setSampleProvider(fx.provider());
    a.startVoice(enclosed, 1); a.startVoice(open, 2);
    b.startVoice(enclosed, 1); b.startVoice(open, 2);

    std::vector<float> all(512, 0.0f), summed(512, 0.0f), scratch(512, 0.0f);
    float* allOut[1] = {all.data()};
    float* scratchOut[1] = {scratch.data()};
    a.render(allOut, 1, 512);

    b.beginBlock();
    for (int bus = 0; bus < 2; ++bus) {
      std::fill(scratch.begin(), scratch.end(), 0.0f);
      b.render(scratchOut, 1, 512, bus);
      for (size_t i = 0; i < summed.size(); ++i) summed[i] += scratch[i];
    }
    for (size_t i = 0; i < all.size(); ++i)
      MP_CHECK(std::fabs(all[i] - summed[i]) < 1e-5f,
               "summing every bus equals rendering them together");

    // Voice ages must not drift when the caller renders bus by bus: that is
    // what beginBlock() is for, and getting it wrong would corrupt stealing.
    mp::VoiceEngine c;
    c.prepare(48000.0, 4, 1);
    c.setSampleProvider(fx.provider());
    c.startVoice(enclosed, 1);
    const uint64_t age = c.voice(0).startedAtBlock;
    c.beginBlock();
    for (int bus = 0; bus < 4; ++bus) c.render(scratchOut, 1, 64, bus);
    c.startVoice(open, 2);
    MP_CHECK(c.voice(1).startedAtBlock == age + 1,
             "one audio block advances the age by exactly one, not by bus count");
  }
};
static VoiceEngineBusTest g_voiceBuses;

class VoiceEnginePitchTest final : public mp::test::Test {
public:
  VoiceEnginePitchTest()
    : Test("functional.voice.pitch", Category::Functional) {}

  // Count zero crossings to estimate the rendered frequency.
  static double estimateHz(const std::vector<float>& v, double sr) {
    int crossings = 0;
    for (size_t i = 1; i < v.size(); ++i)
      if ((v[i - 1] < 0.0f) != (v[i] < 0.0f)) ++crossings;
    return (crossings * sr) / (2.0 * static_cast<double>(v.size()));
  }

  void run() override {
    voicetest::Fixture fx;

    // Always measure the same DURATION, not the same frame count: a
    // zero-crossing estimate resolves to about +/- 1/(2*seconds) Hz, so a
    // fixed buffer length would silently loosen the test at higher sample
    // rates (at 96 kHz, 2048 frames is only 21 ms -> +/- 23 Hz).
    constexpr double kMeasureSeconds = 0.1; // -> about +/- 5 Hz resolution
    auto renderAt = [&](double ratio, double engineRate) {
      mp::VoiceEngine eng;
      eng.prepare(engineRate, 8, 1);
      eng.setSampleProvider(fx.provider());
      mp::VoiceStart s;
      s.pipe = &fx.pipe;
      s.layer = &fx.pipe.layers[0];
      s.ratio = ratio;
      eng.startVoice(s, 1);
      const int frames = static_cast<int>(engineRate * kMeasureSeconds);
      std::vector<float> buf(static_cast<size_t>(frames), 0.0f);
      float* out[1] = {buf.data()};
      eng.render(out, 1, frames);
      return buf;
    };

    const double base = estimateHz(renderAt(1.0, 48000.0), 48000.0);
    MP_CHECK(std::fabs(base - 440.0) < 8.0,
             "ratio 1.0 reproduces the recorded pitch");

    // An octave up must double the sounding frequency.
    const double up = estimateHz(renderAt(2.0, 48000.0), 48000.0);
    MP_CHECK(std::fabs(up / base - 2.0) < 0.05,
             "ratio 2.0 sounds an octave higher");

    // Sample-rate conversion: a 48 kHz sample played by a 96 kHz engine must
    // still sound at 440 Hz, because the ratio folds in the rate difference.
    const double resampled = estimateHz(renderAt(1.0, 96000.0), 96000.0);
    MP_CHECK(std::fabs(resampled - 440.0) < 8.0,
             "a sample is pitch-correct when engine and file rates differ");

    // ...and the same holds downward, for a 44.1 kHz host.
    const double down = estimateHz(renderAt(1.0, 44100.0), 44100.0);
    MP_CHECK(std::fabs(down - 440.0) < 8.0,
             "pitch is correct at 44.1 kHz too");

    // A nonsense ratio must not hang or emit garbage.
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 4, 1);
    eng.setSampleProvider(fx.provider());
    mp::VoiceStart s;
    s.pipe = &fx.pipe;
    s.layer = &fx.pipe.layers[0];
    s.ratio = 0.0; // must be rejected and replaced with unity
    eng.startVoice(s, 1);
    std::vector<float> buf(512, 0.0f);
    float* out[1] = {buf.data()};
    eng.render(out, 1, 512);
    for (float x : buf)
      MP_CHECK(std::isfinite(x), "a zero playback ratio never emits non-finite audio");
  }
};
static VoiceEnginePitchTest g_voicePitch;

class TuningTableTest final : public mp::test::Test {
public:
  TuningTableTest()
    : Test("functional.tuning.temperament-table", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(loadFixture("m22.tuning.Organ_Hauptwerk_xml", m, d),
             "tuning fixture must load");
    MP_CHECK(d.errors.empty(), "an unresolvable tuning is a warning, not an error");
    MP_CHECK(m.temperaments.size() == 3, "all three temperaments parsed");
    MP_CHECK(m.defaultTemperamentId == 1, "first temperament becomes the default");

    // Named, and in the built-in library: resolved from the derived tables.
    const auto& named = m.temperaments.at(1);
    MP_CHECK(named.resolved, "a library temperament resolves by name");
    MP_CHECK(named.centsOffset12.size() == 12, "resolved tuning has 12 offsets");
    const auto* lib = mp::findTemperament("Vallotti");
    MP_CHECK(lib != nullptr, "Vallotti is in the library");
    for (size_t i = 0; i < 12; ++i)
      MP_CHECK(std::fabs(named.centsOffset12[i] - lib->centsOffset12[i]) < 1e-9,
               "the ODF name resolves to the library table exactly");

    // Explicit offsets in the file win: a house tuning is not a library one.
    const auto& explicitTuning = m.temperaments.at(2);
    MP_CHECK(explicitTuning.resolved, "explicit offsets count as resolved");
    MP_CHECK(std::fabs(explicitTuning.centsOffset12[0]) < 1e-9,
             "explicit tuning is anchored on C");
    MP_CHECK(std::fabs(explicitTuning.centsOffset12[11] + 10.0) < 1e-9,
             "explicit per-note offsets are read from the file");

    // Unresolvable: reported, and left empty so the solver falls back safely.
    const auto& unknown = m.temperaments.at(3);
    MP_CHECK(!unknown.resolved, "an unknown tuning name stays unresolved");
    MP_CHECK(unknown.centsOffset12.empty(),
             "an unresolved tuning carries no offsets");
    MP_CHECK(d.unknownTemperaments.size() == 1,
             "the unknown tuning is reported once");
    MP_CHECK(d.unknownTemperaments[0] == "Nonesuch Irregular 1712",
             "the unresolvable name is reported verbatim for triage");
    bool warned = false;
    for (const auto& w : d.warnings)
      if (w.find("equal temperament") != std::string::npos) warned = true;
    MP_CHECK(warned, "the player is told the organ will play in equal temperament");

    // pipe-pitch-out-of-range catches a mis-declared footage.
    MP_CHECK(d.pipesPitchOutOfRange.size() == 1,
             "exactly the impossible pipe is flagged");
    MP_CHECK(d.pipesPitchOutOfRange[0].pipeId == 12,
             "the pipe with an absurd harmonic number is the one flagged");
    MP_CHECK(d.pipesPitchOutOfRange[0].harmonicNum == 4096 &&
                 d.pipesPitchOutOfRange[0].hz > mp::kMaxPipeHz,
             "the fault carries what produced it, not just an id");

    // Footage is read per pipe, because a rank can be transposed.
    const auto& rank = m.ranks.at(10);
    MP_CHECK(rank.pipes.size() == 3, "all pipes parsed");
    bool saw8 = false, saw16 = false;
    for (const auto& pipe : rank.pipes) {
      if (pipe.pipeId == 10) {
        saw8 = pipe.basePitch64ftHarmonicNum == 8;
        // An 8' A4 must sound at the organ's base pitch under any tuning that
        // leaves A alone.
        const double hz = mp::pipeTargetHz(pipe.midiNote,
                                           pipe.basePitch64ftHarmonicNum,
                                           m.basePitchHz, 0.0,
                                           mp::Temperament{"Equal", std::vector<double>(12, 0.0)}, 0);
        MP_CHECK(std::fabs(hz - 440.0) < 1e-9,
                 "an 8' A4 sounds at the organ base pitch");
      }
      if (pipe.pipeId == 11) saw16 = pipe.basePitch64ftHarmonicNum == 4;
    }
    MP_CHECK(saw8, "8' footage parsed per pipe");
    MP_CHECK(saw16, "16' footage parsed per pipe");
  }
};
static TuningTableTest g_tuningTable;

// MIDI mapping. A player's console is not the organ's: their drawstop sends
// note 36 on channel 3, their shoe sends CC 11, and none of that is in the ODF.
// The mapping therefore lives outside the model, is built by learning rather
// than typing, and has to survive a save and reload.
// A drawn manual is assembled key by key from per-shape artwork, and getting
// that wrong is not subtle: keys drift out of the case, or a notch appears
// where no sharp exists. The values here are Lemmer's own KeyImageSet 1
// ("CustKS_OldManual", a Flentrop of 1977), read out of its ODF.
class KeyboardLayoutTest final : public mp::test::Test {
public:
  KeyboardLayoutTest() : Test("functional.console.keyboard-layout", Category::Functional) {}

  // Distinct ids per shape so a test can name which one came back.
  static mp::KeyImageSet lemmer() {
    mp::KeyImageSet k;
    k.keyImageSetId = 1;
    k.shapeCF = 7;
    k.shapeD = 8;
    k.shapeEB = 9;
    k.shapeG = 10;
    k.shapeA = 11;
    k.shapeWholeNatural = 12;
    k.shapeFirstKeyDA = 13;
    k.shapeFirstKeyG = 14;
    k.shapeLastKeyDG = 15;
    k.shapeLastKeyA = 16;
    k.shapeSharp = 17;
    k.spacingNaturalToNatural = 16;
    k.spacingCFToSharp = 10;
    k.spacingDAToSharp = 10;
    k.spacingGToSharp = 10;
    k.spacingSharpToDG = 7;
    k.spacingSharpToEB = 7;
    k.spacingSharpToA = 7;
    return k;
  }

  void run() override {
    const auto ks = lemmer();

    // --- shapes, mid-compass -------------------------------------------
    // C and F share a cut, and so do E and B: what decides the shape is which
    // side a sharp sits on, not the letter.
    MP_CHECK(mp::keyShapeFor(ks, 0, false, false) == 7, "a C is a CF");
    MP_CHECK(mp::keyShapeFor(ks, 5, false, false) == 7, "an F is a CF too");
    MP_CHECK(mp::keyShapeFor(ks, 4, false, false) == 9, "an E is an EB");
    MP_CHECK(mp::keyShapeFor(ks, 11, false, false) == 9, "a B is an EB too");
    MP_CHECK(mp::keyShapeFor(ks, 2, false, false) == 8, "a D has its own cut");
    MP_CHECK(mp::keyShapeFor(ks, 7, false, false) == 10, "so does a G");
    MP_CHECK(mp::keyShapeFor(ks, 9, false, false) == 11, "and an A");
    for (int pc : {1, 3, 6, 8, 10})
      MP_CHECK(mp::keyShapeFor(ks, pc, false, false) == 17,
               "every sharp is the same shape");

    // --- the ends of the compass ----------------------------------------
    // The special cuts exist because the neighbouring sharp is missing there.
    MP_CHECK(mp::keyShapeFor(ks, 2, true, false) == 13, "a bottom D is cut square on the left");
    MP_CHECK(mp::keyShapeFor(ks, 9, true, false) == 13, "and so is a bottom A");
    MP_CHECK(mp::keyShapeFor(ks, 7, true, false) == 14, "a bottom G has its own cut");
    MP_CHECK(mp::keyShapeFor(ks, 4, true, false) == 12,
             "a bottom E is a whole natural: there is no D sharp below it");
    MP_CHECK(mp::keyShapeFor(ks, 0, true, false) == 7,
             "a bottom C needs nothing special; a C is never cut on its left");

    MP_CHECK(mp::keyShapeFor(ks, 2, false, true) == 15, "a top D is cut square on the right");
    MP_CHECK(mp::keyShapeFor(ks, 7, false, true) == 15, "and a top G takes the same cut");
    MP_CHECK(mp::keyShapeFor(ks, 9, false, true) == 16, "a top A has its own");
    MP_CHECK(mp::keyShapeFor(ks, 0, false, true) == 12,
             "a top C is a whole natural: there is no C sharp above it");
    MP_CHECK(mp::keyShapeFor(ks, 11, false, true) == 9,
             "a top B is an ordinary EB; nothing sat above it anyway");
    MP_CHECK(mp::keyShapeFor(ks, 1, true, true) == 17,
             "an end-of-compass sharp is still just a sharp");

    // A set that defines only the plain natural still draws a keyboard rather
    // than nothing: sets in the wild are routinely this sparse.
    mp::KeyImageSet sparse;
    sparse.shapeWholeNatural = 99;
    sparse.shapeSharp = 98;
    for (int pc = 0; pc < 12; ++pc)
      MP_CHECK(mp::keyShapeFor(sparse, pc, false, false) ==
                   (mp::isSharpPitchClass(pc) ? 98 : 99),
               "a sparse set falls back to the whole natural");

    // --- advances --------------------------------------------------------
    // Each of the seven advances has to reach the right neighbour, and mixing
    // two of them up is invisible key by key but ruins the octave. Pinning
    // each one by name is what catches that.
    MP_CHECK(mp::keyAdvance(ks, 0) == ks.spacingCFToSharp, "C reaches its sharp");
    MP_CHECK(mp::keyAdvance(ks, 5) == ks.spacingCFToSharp, "and so does F");
    MP_CHECK(mp::keyAdvance(ks, 1) == ks.spacingSharpToDG, "C sharp reaches D");
    MP_CHECK(mp::keyAdvance(ks, 6) == ks.spacingSharpToDG, "F sharp reaches G");
    MP_CHECK(mp::keyAdvance(ks, 2) == ks.spacingDAToSharp, "D reaches its sharp");
    MP_CHECK(mp::keyAdvance(ks, 9) == ks.spacingDAToSharp, "and so does A");
    MP_CHECK(mp::keyAdvance(ks, 3) == ks.spacingSharpToEB, "D sharp reaches E");
    MP_CHECK(mp::keyAdvance(ks, 10) == ks.spacingSharpToEB, "A sharp reaches B");
    MP_CHECK(mp::keyAdvance(ks, 7) == ks.spacingGToSharp, "G reaches G sharp");
    MP_CHECK(mp::keyAdvance(ks, 8) == ks.spacingSharpToA, "G sharp reaches A");
    MP_CHECK(mp::keyAdvance(ks, 4) == ks.spacingNaturalToNatural,
             "E reaches F with no sharp in between");
    MP_CHECK(mp::keyAdvance(ks, 11) == ks.spacingNaturalToNatural,
             "and B reaches C the same way");

    // Note what is NOT asserted here: that an octave closes on seven natural
    // widths. It does not. Lemmer's own numbers make C to D 17 pixels while E
    // to F is 16, so the octave comes out at 117 rather than 112, and the
    // pedal set is further out still. Real sets are authored key by key with
    // the sharps overlapping their neighbours, and the reference conversion in
    // specs/odfedit walks them sequentially exactly as this does. A tidier
    // rule would draw a tidier keyboard than the organ actually has.

    // Lemmer's manual: 56 keys from MIDI 36, drawn from x=488 on artwork that
    // is 1536 wide. Walking the whole compass has to land inside the case.
    int x = 0;
    int naturals = 0, sharps = 0;
    for (int i = 0; i < 56; ++i) {
      const int pc = mp::pitchClassOf(36 + i);
      (mp::isSharpPitchClass(pc) ? sharps : naturals) += 1;
      if (i < 55) x += mp::keyAdvance(ks, pc);
    }
    MP_CHECK(naturals == 33 && sharps == 23,
             "a 56-note compass from C is 33 naturals and 23 sharps");
    MP_CHECK(x == 535, "the last key starts 535 pixels along");
    MP_CHECK(488 + x + 16 <= 1536, "so the manual fits inside the console");
  }
};
static KeyboardLayoutTest g_keyboardLayout;

// The wind. An organ is a pneumatic machine: every sounding pipe draws air out
// of the chest it stands on, and if enough of them do it at once the pressure
// dips and the whole instrument goes momentarily flatter and softer. One flute
// does nothing. That difference is the entire point, and it is what this
// checks — on a synthetic organ, because the sag a real one shows depends on
// how many stops the set happens to ship.
class WindSolverTest final : public mp::test::Test {
public:
  WindSolverTest() : Test("functional.control.wind", Category::Functional) {}

  // A blower at five inches, feeding one small chest through a supply pipe,
  // with a leak to the open air. The shape every organ has.
  static mp::OrganModel organ() {
    mp::OrganModel m;
    mp::WindCompartment air;
    air.compartmentId = 1;
    air.name = "Open air";
    air.infiniteVolume = true;
    air.defaultPressureInches = 0.0;
    m.wind[1] = air;

    mp::WindCompartment blower;
    blower.compartmentId = 2;
    blower.name = "Blower";
    blower.infiniteVolume = true;
    blower.defaultPressureInches = 5.0;
    m.wind[2] = blower;

    mp::WindCompartment chest;
    chest.compartmentId = 3;
    chest.name = "Chest";
    chest.infiniteVolume = false;
    chest.volumeM3 = 0.3;
    m.wind[3] = chest;

    mp::WindCompartmentLink supply;
    supply.firstCompartmentId = 2;
    supply.secondCompartmentId = 3;
    supply.massFlowKgPerSec = 0.05;
    supply.refPressureInches = 3.0;
    m.windLinks.push_back(supply);

    mp::WindCompartmentLink leak;
    leak.firstCompartmentId = 3;
    leak.secondCompartmentId = 1;
    leak.massFlowKgPerSec = 0.002;
    leak.refPressureInches = 3.0;
    m.windLinks.push_back(leak);
    return m;
  }

  static mp::Pipe pipeOn(mp::Id chest, double kgPerSec) {
    mp::Pipe p;
    p.pipeId = 1;
    p.windSourceCompartmentId = chest;
    p.windMassFlowKgPerSec = kgPerSec;
    return p;
  }

  // Hold a load for `seconds` and report how far the chest sags.
  static double holdFor(mp::WindSolver& wind, double kgPerSec, double seconds) {
    const mp::EngineSwitch full;
    const std::unordered_set<mp::Id> nothing;
    const std::vector<mp::Id> chests{3};
    const std::vector<float> demand{static_cast<float>(kgPerSec)};
    double worst = 0.0;
    for (int i = 0; i < static_cast<int>(seconds * 200.0); ++i) {
      wind.clearDemand();
      wind.addDemandDirect(chests, demand);
      wind.advance(0.005, full, nothing);
      worst = std::min(worst, wind.sagFor(3));
    }
    return worst;
  }

  void run() override {
    const auto m = organ();
    mp::WindSolver wind;
    wind.reset(m);

    MP_CHECK(wind.active() && wind.modelledCompartments() == 1,
             "one chest is modelled; the blower and the open air are boundaries");
    // The chest settles between its supply and its leak, close to the blower.
    const double working = wind.nominalFor(3);
    MP_CHECK(working > 4.0 && working < 5.01,
             "the chest settles just under the blower's five inches, held down "
             "by its own leak");

    // --- nothing playing ---------------------------------------------------
    MP_CHECK(std::fabs(holdFor(wind, 0.0, 2.0)) < 1e-4,
             "an organ with nobody playing does not sag - the settled state "
             "has to BE settled, or every later number is measuring drift");

    // --- one flute ---------------------------------------------------------
    const double oneStop = holdFor(wind, 0.0005, 2.0);
    MP_CHECK(oneStop > -0.005,
             "a single pipe does not move the wind, which is why an organ is "
             "playable at all");

    // --- the full organ ----------------------------------------------------
    const double tutti = holdFor(wind, 0.04, 2.0);
    std::printf("        one pipe %.3f%%, tutti %.2f%% (working %.2f inches)\n",
                oneStop * 100.0, tutti * 100.0, working);
    MP_CHECK(tutti < -0.02,
             "a full tutti pulls the pressure down measurably");
    MP_CHECK(tutti < oneStop * 5.0,
             "and far further than one pipe does - the difference between the "
             "two is the whole model");

    // --- what the pipes do about it ---------------------------------------
    const auto mod = wind.modFor(3);
    MP_CHECK(mod.ampMul < 1.0 && mod.pitchRatio < 1.0,
             "a sagging chest makes its pipes quieter AND flatter");
    const double cents = 1200.0 * std::log2(mod.pitchRatio);
    MP_CHECK(cents > -60.0,
             "by cents, not semitones: an organ under load goes flat, it does "
             "not change key");

    // --- recovery ----------------------------------------------------------
    holdFor(wind, 0.0, 5.0);
    MP_CHECK(std::fabs(wind.sagFor(3)) < 1e-3,
             "and the wind comes back when the keys come up");

    // --- a soak, because a wind model that goes non-finite silences the
    // organ permanently rather than for one block --------------------------
    const mp::EngineSwitch full2;
    const std::unordered_set<mp::Id> nothing;
    const std::vector<mp::Id> chests{3};
    for (int i = 0; i < 20000; ++i) {
      // Slam the load on and off every block, which is the worst a player can
      // do to it and much worse than anything musical.
      const std::vector<float> demand{(i % 2) ? 0.2f : 0.0f};
      wind.clearDemand();
      wind.addDemandDirect(chests, demand);
      wind.advance(0.005, full2, nothing);
      const double p = wind.pressureFor(3);
      MP_CHECK(std::isfinite(p) && p >= 0.0 && p < 100.0,
               "the pressure stays finite and physical under abuse");
    }

    // --- and it obeys the bypass ------------------------------------------
    mp::EngineSwitch off;
    off.enableWindModel = false;
    wind.advance(0.005, off, nothing);
    const auto idle = wind.modFor(3);
    MP_CHECK(idle.ampMul == 1.0 && idle.pitchRatio == 1.0,
             "with the model switched off nothing is modulated at all");
  }
};
static WindSolverTest g_windSolver;

// The player's own pistons: generals, divisionals, cancels and a stepper that
// exist on every organ whatever its file declares. What they capture is the
// registration -- stops, couplers, tremulants -- and nothing else, and a
// divisional reaches exactly one division's share of it.
class PlayerCombinationsTest final : public mp::test::Test {
public:
  PlayerCombinationsTest()
      : Test("functional.control.player-combinations", Category::Functional) {}

  // Pedal (division 1) and Great (2), each with two stops; a Pedal-to-Great
  // coupler played from the Great; a tremulant shaking the Great's pipes; a
  // blower that is none of the registration; and the organ's own general
  // piston and setter, which are not registration either.
  static mp::OrganModel organ() {
    mp::OrganModel m;
    auto division = [&](mp::Id id, const char* name, int manual) {
      mp::Division d;
      d.divisionId = id;
      d.name = name;
      d.manualNumber = manual;
      m.divisions[id] = d;
    };
    division(2, "Great", 1);
    division(1, "Pedal", 0);
    auto sw = [&](mp::Id id, const char* name, int asgn = 0) {
      mp::Switch s;
      s.switchId = id;
      s.name = name;
      s.asgnCode = asgn;
      m.switches[id] = s;
    };
    auto stop = [&](mp::Id id, mp::Id div, const char* name, mp::Id rank) {
      sw(100 + id, name);
      mp::Stop st;
      st.stopId = id;
      st.divisionId = div;
      st.name = name;
      st.controllingSwitchId = 100 + id;
      mp::StopRankEntry e;
      e.rankId = rank;
      st.ranks.push_back(e);
      m.stops[id] = st;
      mp::Rank r;
      r.rankId = rank;
      mp::Pipe pipe;
      pipe.pipeId = rank * 10;
      r.pipes.push_back(pipe);
      m.ranks[rank] = r;
    };
    stop(1, 1, "Subbass 16", 11);
    stop(2, 1, "Octave 8", 12);
    stop(3, 2, "Principal 8", 13);
    stop(4, 2, "Flute 4", 14);

    mp::Keyboard great;
    great.keyboardId = 2;
    great.primaryDivisionHint = 2;
    m.keyboards[2] = great;
    mp::Keyboard pedal;
    pedal.keyboardId = 1;
    pedal.primaryDivisionHint = 1;
    m.keyboards[1] = pedal;

    sw(300, "Pedal to Great");
    mp::KeyAction coupler;
    coupler.sourceKeyboard = 2;
    coupler.destKeyboard = 1;
    coupler.conditionSwitchId = 300;
    m.keyActions.push_back(coupler);

    sw(400, "Tremulant");
    mp::Tremulant t;
    t.tremulantId = 40;
    t.controllingSwitchId = 400;
    m.tremulants[40] = t;
    mp::TremulantPipeMod mod;
    mod.tremulantId = 40;
    m.tremulantPipes[130] = mod;  // Principal 8's pipe
    m.tremulantPipes[140] = mod;  // Flute 4's pipe

    sw(500, "Blower");
    // A blower modelled as a stop, the way Vasvar does it: not registration.
    division(7, "NOISES", 9);
    stop(9, 7, "Stop: Noises: Blower", 19);
    sw(600, "General 1", 101);
    sw(700, "Set", 12);
    mp::Combination g;
    g.combinationId = 60;
    g.type = 101;
    m.combinations[60] = g;
    return m;
  }

  static bool has(const std::vector<mp::PlayerCombinations::Change>& out,
                  mp::PlayerCombinations::ElementKind kind, mp::Id id, bool engage) {
    for (const auto& c : out)
      if (c.kind == kind && c.id == id) return c.engage == engage;
    return false;
  }

  void run() override {
    using PC = mp::PlayerCombinations;
    using K = PC::ElementKind;
    const mp::OrganModel m = organ();
    auto elements = PC::collect(m, nullptr);
    auto divisionOf = [&](K kind, mp::Id id) -> mp::Id {
      for (const auto& e : elements)
        if (e.kind == kind && e.id == id) return e.divisionId;
      return -1;
    };
    MP_CHECK(elements.size() == 6,
             "four stops, the coupler and the tremulant: not the blower -- "
             "neither its switch nor its noise stop -- the organ's piston or "
             "its setter");
    MP_CHECK(divisionOf(K::Stop, 1) == 1 && divisionOf(K::Stop, 3) == 2,
             "a stop belongs to its own division");
    MP_CHECK(divisionOf(K::Switch, 300) == 2,
             "a coupler belongs to the manual it is played from");
    MP_CHECK(divisionOf(K::Switch, 400) == 2,
             "a tremulant belongs to the division whose pipes it shakes");
    MP_CHECK(divisionOf(K::Switch, 101) == -1,
             "a stop's own switch is not registered twice");

    // On a drawn console only what has a drawstop counts: here the Octave 8
    // stands for an always-on internal stop such as a key-action noise.
    const auto reachable = PC::collect(m, nullptr, [](const PC::Element& e) {
      return !(e.kind == K::Stop && e.id == 2);
    });
    MP_CHECK(reachable.size() == 5, "a stop the player cannot reach is never registration");

    // A stop held on by a division's blower switch, as Clarendon's Antiphonal
    // Trumpet is (#256): the switch is the division's wind, and a general
    // cancel that pushed it in silenced every coupler that plays the trumpet.
    {
      mp::OrganModel w = m;
      mp::Switch blower;
      blower.switchId = 2401;
      blower.name = "Blower: Antiphonal Wind";
      w.switches[2401] = blower;
      mp::Switch node;
      node.switchId = 10244;
      node.name = "StopNode_2401";
      w.switches[10244] = node;
      mp::Stop trumpet;
      trumpet.stopId = 2401;
      trumpet.divisionId = 2;
      trumpet.name = "Stop: Ant: Antiphonal Trumpet 8";
      trumpet.controllingSwitchId = 10244;
      w.stops[2401] = trumpet;
      const auto withWind = PC::collect(w, [](mp::Id sw) { return sw == 10244 ? mp::Id{2401} : sw; });
      bool held = false;
      for (const auto& e : withWind) held = held || (e.kind == K::Stop && e.id == 2401);
      MP_CHECK(!held && withWind.size() == elements.size(),
               "a stop worked from a blower switch is never registration");
    }

    // Two drawn knobs wired into one coupler node, as Ashton does it (#258):
    // "Coup.. swell to great" (47) and "Coup.. Swell to great norm" (48) both
    // drive 147, the switch the key action waits on, and the knob standing
    // for 147 is 48. Both are the coupler.
    {
      mp::OrganModel a = m;
      for (const auto& [id, name] : {std::pair<mp::Id, const char*>{47, "Coup.. swell to great"},
                                     {48, "Coup.. Swell to great norm"}, {147, "Slider swell to great"}}) {
        mp::Switch s;
        s.switchId = id;
        s.name = name;
        if (id != 147) {
          s.dispInstanceId = id;
          s.clickable = true;
        }
        a.switches[id] = s;
      }
      for (mp::Id from : {48, 47}) {
        mp::SwitchLinkage l;
        l.sourceSwitchId = from;
        l.destSwitchId = 147;
        a.switchLinkages.push_back(l);
      }
      mp::KeyAction coupled;
      coupled.sourceKeyboard = 2;
      coupled.destKeyboard = 1;
      coupled.conditionSwitchId = 147;
      a.keyActions.push_back(coupled);
      const auto both = PC::collect(a, [](mp::Id sw) { return sw == 147 ? mp::Id{48} : sw; });
      bool first = false, second = false, node = false;
      for (const auto& e : both) {
        first = first || (e.kind == K::Switch && e.id == 47);
        second = second || (e.kind == K::Switch && e.id == 48);
        node = node || (e.kind == K::Switch && e.id == 147);
      }
      MP_CHECK(first && second && !node, "every knob wired into a coupler's node is the coupler");
    }

    // A GrandOrgue coupler as Alessandria's (#1356): knob 8018 is what the
    // key action waits on; reversible piston 12503 flips it (3/7, springing
    // back) and "__mirror of 8018" is its second drawing, wired both ways.
    // Only the knob is the coupler: the crescendo "drew" the piston, which
    // flipped the coupler off, and took the mirror back with the coupler.
    {
      mp::OrganModel a = m;
      for (const auto& [id, name] : {std::pair<mp::Id, const char*>{8018, "Coupler: II 8 I"},
                                     {12503, "Piston II-I"}, {30001, "__mirror of 8018"}}) {
        mp::Switch s;
        s.switchId = id;
        s.name = name;
        s.dispInstanceId = id;
        s.clickable = true;
        s.latching = id != 12503;
        a.switches[id] = s;
      }
      mp::SwitchLinkage flip;
      flip.sourceSwitchId = 12503;
      flip.destSwitchId = 8018;
      flip.engageAction = 3;
      flip.disengageAction = 7;
      a.switchLinkages.push_back(flip);
      for (const auto& [from, to] : {std::pair<mp::Id, mp::Id>{8018, 30001}, {30001, 8018}}) {
        mp::SwitchLinkage l;
        l.sourceSwitchId = from;
        l.destSwitchId = to;
        a.switchLinkages.push_back(l);
      }
      mp::KeyAction coupled;
      coupled.sourceKeyboard = 2;
      coupled.destKeyboard = 1;
      coupled.conditionSwitchId = 8018;
      a.keyActions.push_back(coupled);
      const auto got = PC::collect(a, nullptr);
      bool knob = false, piston = false, mirror = false;
      for (const auto& e : got) {
        knob = knob || (e.kind == K::Switch && e.id == 8018);
        piston = piston || (e.kind == K::Switch && e.id == 12503);
        mirror = mirror || (e.kind == K::Switch && e.id == 30001);
      }
      MP_CHECK(knob, "the coupler's knob is registration");
      MP_CHECK(!piston, "a reversible piston into a coupler is never registration");
      MP_CHECK(!mirror, "a knob's mirror is never registration beside the knob");
    }

    // A coupler worked through a delay, as Friesach's are (#90): knob 45
    // conditions a ramp whose top stage engages 145, the switch the key action
    // waits on. The coupler is registered as its knob.
    {
      mp::OrganModel d = m;
      for (const auto& [id, name] : {std::pair<mp::Id, const char*>{45, "I/P"}, {145, "DelayedStop: 45"}}) {
        mp::Switch s;
        s.switchId = id;
        s.name = name;
        d.switches[id] = s;
      }
      mp::KeyAction delayed;
      delayed.sourceKeyboard = 1;
      delayed.destKeyboard = 2;
      delayed.conditionSwitchId = 145;
      d.keyActions.push_back(delayed);
      mp::ContinuousControlStageSwitch stage;
      stage.controlId = 9099;
      stage.controlledSwitchId = 145;
      d.controlStageSwitches.push_back(stage);
      mp::ContinuousControlLinkage ramp;
      ramp.sourceControlId = 24;
      ramp.destControlId = 9099;
      ramp.conditionSwitchId = 45;
      d.controlLinkages.push_back(ramp);
      const auto withDelay = PC::collect(d, nullptr);
      bool knob = false, stageSwitch = false;
      for (const auto& e : withDelay) {
        knob = knob || (e.kind == K::Switch && e.id == 45);
        stageSwitch = stageSwitch || (e.kind == K::Switch && e.id == 145);
      }
      MP_CHECK(knob && !stageSwitch, "a coupler behind a delay is registered as its knob");
    }

    // #591, Ashton: a piston with no type code carries its switch's number as
    // its type. Switch 1422 is such a piston, and the Solo's octave knob 801
    // is assigned 1422: the knob is a coupler all the same.
    {
      mp::OrganModel a = m;
      mp::Switch piston;
      piston.switchId = 1422;
      piston.name = "Piston";
      a.switches[1422] = piston;
      mp::Combination c;
      c.combinationId = 61;
      c.type = 1422;
      c.activatingSwitchId = 1422;
      a.combinations[61] = c;
      mp::Switch octave;
      octave.switchId = 801;
      octave.name = "4. octave";
      octave.asgnCode = 1422;
      a.switches[801] = octave;
      mp::KeyAction ka;
      ka.sourceKeyboard = 2;
      ka.destKeyboard = 2;
      ka.conditionSwitchId = 801;
      a.keyActions.push_back(ka);
      bool knob = false, pistonTaken = false;
      for (const auto& e : PC::collect(a, nullptr)) {
        knob = knob || (e.kind == K::Switch && e.id == 801);
        pistonTaken = pistonTaken || (e.kind == K::Switch && e.id == 1422);
      }
      MP_CHECK(knob && !pistonTaken,
               "a piston's switch number is no assignment code: a knob assigned it is a coupler");
    }

    // #591, Cheltenham: the switch a coupler's key action waits on also works
    // the coupler's action noise, a stop in the noises division. The coupler
    // is registration; the blower, a stop in the same division, is not.
    {
      mp::OrganModel c = m;
      mp::Switch node;
      node.switchId = 802;
      node.name = "CouplerNode";
      c.switches[802] = node;
      mp::Stop noise;
      noise.stopId = 20;
      noise.divisionId = 7;
      noise.name = "CouplerEffect_802";
      noise.controllingSwitchId = 802;
      c.stops[20] = noise;
      mp::KeyAction ka;
      ka.sourceKeyboard = 2;
      ka.destKeyboard = 1;
      ka.conditionSwitchId = 802;
      c.keyActions.push_back(ka);
      bool coupler = false, noiseStop = false, blower = false;
      for (const auto& e : PC::collect(c, nullptr)) {
        coupler = coupler || (e.kind == K::Switch && e.id == 802);
        noiseStop = noiseStop || (e.kind == K::Stop && e.id == 20);
        blower = blower || (e.kind == K::Switch && e.id == 109);
      }
      MP_CHECK(coupler && !noiseStop && !blower,
               "a coupler that sounds its own action noise is still a coupler");
    }

    // Bacsfa: a stop of the Pedal, worked by the Great's tremulant switch,
    // sounds only the tremulant's engaging and disengaging clicks. It is the
    // tremulant's noise, and the Pedal's divisionals leave the tremulant alone.
    {
      mp::OrganModel c = m;
      mp::Stop click;
      click.stopId = 21;
      click.divisionId = 1;
      click.name = "TremulantEffect_400";
      click.controllingSwitchId = 400;
      for (int effect : {mp::StopRankEntry::kOnEngage, mp::StopRankEntry::kOnDisengage}) {
        mp::StopRankEntry e;
        e.rankId = 92;
        e.actionType = mp::StopRankEntry::kStopSwitch;
        e.actionEffect = effect;
        click.ranks.push_back(e);
      }
      c.stops[21] = click;
      mp::Rank r;
      r.rankId = 92;
      mp::Pipe pipe;
      pipe.pipeId = 920;
      r.pipes.push_back(pipe);
      c.ranks[92] = r;
      bool clickStop = false;
      mp::Id tremDivision = 0;
      for (const auto& e : PC::collect(c, nullptr)) {
        clickStop = clickStop || (e.kind == K::Stop && e.id == 21);
        if (e.kind == K::Switch && e.id == 400) tremDivision = e.divisionId;
      }
      MP_CHECK(!clickStop, "a stop that only clicks as its knob moves is no registration");
      MP_CHECK(tremDivision == 2, "the tremulant stays with the Great it shakes");
    }

    // Sherborne (#1658): each stop sounds only its knob's noises through its
    // stop rows and plays its pipes through the switch network. Its switch
    // works no coupler and no tremulant: the stop is registration, and
    // General Cancel puts it in.
    {
      mp::OrganModel c = m;
      mp::Stop own;
      own.stopId = 22;
      own.divisionId = 1;
      own.name = "Sw. Open Diapason 8";
      own.controllingSwitchId = 10184;
      for (int effect : {mp::StopRankEntry::kOnEngage, mp::StopRankEntry::kOnDisengage}) {
        mp::StopRankEntry e;
        e.rankId = 93;
        e.actionType = mp::StopRankEntry::kStopSwitch;
        e.actionEffect = effect;
        own.ranks.push_back(e);
      }
      c.stops[22] = own;
      mp::Switch knob;
      knob.switchId = 10184;
      knob.name = "Sw. Open Diapason 8";
      knob.dispInstanceId = 10184;
      knob.clickable = true;
      knob.latching = true;
      c.switches[10184] = knob;
      mp::Rank r;
      r.rankId = 93;
      mp::Pipe pipe;
      pipe.pipeId = 930;
      r.pipes.push_back(pipe);
      c.ranks[93] = r;
      bool registered = false;
      for (const auto& e : PC::collect(c, nullptr)) registered = registered || (e.kind == K::Stop && e.id == 22);
      MP_CHECK(registered, "a stop whose own switch sounds only its knob is still registration");
      // The same rows on a coupler's switch are that coupler's click.
      mp::KeyAction coupler;
      coupler.sourceKeyboard = 2;
      coupler.destKeyboard = 1;
      coupler.conditionSwitchId = 10184;
      c.keyActions.push_back(coupler);
      registered = false;
      for (const auto& e : PC::collect(c, nullptr)) registered = registered || (e.kind == K::Stop && e.id == 22);
      MP_CHECK(!registered, "on a coupler's switch the same rows are the coupler's click");
    }

    // #1805, Hereford: the Clarinet's knob sounds the 8' or the 16' stop, as
    // the "16" beside it says. That selector is registration, of the
    // Clarinet's division; a switch that gates many stops one way, as a
    // microphone does, is not.
    {
      mp::OrganModel c = m;
      const auto knob = [&c](mp::Id id, const char* name) {
        mp::Switch s;
        s.switchId = id;
        s.name = name;
        s.dispInstanceId = id;
        s.clickable = true;
        s.latching = true;
        c.switches[id] = s;
      };
      const auto stop = [&c](mp::Id id, mp::Id sw, const char* name) {
        mp::Stop s;
        s.stopId = id;
        s.divisionId = 2;
        s.name = name;
        s.controllingSwitchId = sw;
        c.stops[id] = s;
        mp::Switch hidden;
        hidden.switchId = sw;
        c.switches[sw] = hidden;
      };
      const auto gate = [&c](mp::Id from, mp::Id to, mp::Id condition, bool on) {
        mp::SwitchLinkage l;
        l.sourceSwitchId = from;
        l.destSwitchId = to;
        l.conditionSwitchId = condition;
        l.conditionWhenEngaged = on;
        l.engageAction = 1;
        l.disengageAction = 2;
        c.switchLinkages.push_back(l);
      };
      knob(5000, "Clarinet");
      knob(5001, "Clarinet 16 selector");
      knob(5002, "Rear microphones");
      stop(30, 5010, "Clarinet 8");
      stop(31, 5011, "Clarinet 16");
      gate(5000, 5010, 5001, false);
      gate(5000, 5011, 5001, true);
      for (int i = 0; i < 6; ++i) {
        knob(5100 + i, "Rank");
        stop(40 + i, 5200 + i, "Rear rank");
        gate(5100 + i, 5200 + i, 5002, true);
      }
      const auto knobOf = [](mp::Id sw) {
        if (sw == 5010 || sw == 5011) return mp::Id{5000};
        return sw >= 5200 && sw < 5206 ? sw - 100 : sw;
      };
      const auto held = [&](mp::Id sw) {
        for (const auto& e : PC::collect(c, knobOf))
          if (e.kind == K::Switch && e.id == sw) return e.divisionId;
        return mp::Id{0};
      };
      MP_CHECK(held(5001) == 2, "the pitch selector of a stop is registration, in the stop's division");
      MP_CHECK(held(5002) == 0, "a microphone switch is not");
      // The organ's own General 1 stores the switch: then it is.
      mp::Combination general;
      general.combinationId = 900;
      general.type = 101;
      mp::CombinationElement e;
      e.controlledSwitchId = 5002;
      general.elements.push_back(e);
      c.combinations[900] = general;
      MP_CHECK(held(5002) == 2, "unless the organ's own generals store it");
    }

    // #591, Ashton: a unison off gates each key's wire into its division's
    // inputs, and waits on no key action.
    {
      mp::OrganModel u = m;
      mp::Switch unisonOff;
      unisonOff.switchId = 803;
      unisonOff.name = "3. unison off";
      u.switches[803] = unisonOff;
      for (int note = 36; note < 40; ++note) {
        const mp::Id key = 5000 + note, input = 6000 + note;
        mp::DivisionInput in;
        in.divisionId = 2;
        in.switchId = input;
        in.midiNote = note;
        u.divisionInputs.push_back(in);
        mp::SwitchLinkage l;
        l.sourceSwitchId = key;
        l.destSwitchId = input;
        l.conditionSwitchId = 803;
        l.conditionWhenEngaged = false;
        u.switchLinkages.push_back(l);
      }
      mp::Id division = 0;
      bool marked = false;
      for (const auto& e : PC::collect(u, nullptr))
        if (e.kind == K::Switch && e.id == 803) {
          division = e.divisionId;
          marked = e.unisonOff;
        }
      MP_CHECK(division == 2, "a unison off written into the keys' wires is the Great's coupler");
      MP_CHECK(marked, "and known as a unison off, for the ready-made Tutti (#1515)");

      // Bückeburg: a compass switch gates only the top keys' wires. It
      // belongs to the console, and stays out of the combinations.
      mp::Switch compass;
      compass.switchId = 804;
      compass.name = "Compass Selection";
      u.switches[804] = compass;
      for (int note = 40; note < 48; ++note) {
        mp::DivisionInput in;
        in.divisionId = 2;
        in.switchId = 6000 + note;
        in.midiNote = note;
        u.divisionInputs.push_back(in);
      }
      mp::SwitchLinkage top;
      top.sourceSwitchId = 5047;
      top.destSwitchId = 6047;
      top.conditionSwitchId = 804;
      u.switchLinkages.push_back(top);
      bool compassTaken = false, unisonStill = false;
      for (const auto& e : PC::collect(u, nullptr)) {
        compassTaken = compassTaken || (e.kind == K::Switch && e.id == 804);
        unisonStill = unisonStill || (e.kind == K::Switch && e.id == 803);
      }
      MP_CHECK(!compassTaken, "a compass switch, gating one key of twelve, is not a coupler");
      MP_CHECK(!unisonStill, "and a knob gating four keys of twelve is not a unison off either");
    }

    const auto divisions = PC::divisionsOf(m, elements);
    MP_CHECK(divisions.size() == 2 && divisions[0].divisionId == 1 &&
                 divisions[1].name == "Great",
             "divisionals for the pedal first, then the manuals");

    PC pc;
    pc.reset(elements, divisions);
    std::set<std::pair<int, mp::Id>> drawn;
    auto read = [&](const PC::Element& e) {
      return drawn.count({static_cast<int>(e.kind), e.id}) != 0;
    };
    auto draw = [&](K k, mp::Id id) { drawn.insert({static_cast<int>(k), id}); };
    std::vector<PC::Change> out;

    pc.recallGeneral(1, out);
    MP_CHECK(out.empty() && !pc.generalSet(1),
             "a general nobody has set does nothing, rather than clearing the organ");

    draw(K::Stop, 1);
    draw(K::Stop, 3);
    draw(K::Switch, 400);
    MP_CHECK(pc.captureGeneral(1, read) && pc.generalSet(1), "a general captures");
    MP_CHECK(pc.litGeneral() == 1, "and lights, since it describes what is drawn");
    MP_CHECK(!pc.captureGeneral(11, read), "only the generals the player keeps exist");

    out.clear();
    pc.recallGeneral(1, out);
    MP_CHECK(out.size() == 6, "a general sets the whole registration");
    MP_CHECK(has(out, K::Stop, 1, true) && has(out, K::Stop, 2, false) &&
                 has(out, K::Switch, 400, true) && has(out, K::Switch, 300, false),
             "drawing what it holds and pushing in the rest");

    drawn.clear();
    draw(K::Stop, 4);
    draw(K::Switch, 300);
    draw(K::Stop, 2);  // the pedal's: outside a Great divisional
    MP_CHECK(pc.captureDivisional(2, 1, read), "a divisional captures");
    out.clear();
    pc.recallDivisional(2, 1, out);
    MP_CHECK(out.size() == 4 && has(out, K::Stop, 4, true) &&
                 has(out, K::Stop, 3, false) && has(out, K::Switch, 300, true),
             "a Great divisional moves the Great's stops, its coupler and its tremulant");
    MP_CHECK(!has(out, K::Stop, 2, true) && !has(out, K::Stop, 1, false),
             "and leaves the pedal exactly as it is");
    MP_CHECK(!pc.captureDivisional(99, 1, read), "no divisional for a division the organ lacks");

    out.clear();
    pc.divisionalCancel(1, out);
    MP_CHECK(out.size() == 2 && has(out, K::Stop, 1, false) && has(out, K::Stop, 2, false),
             "a divisional cancel pushes in one division");
    out.clear();
    pc.generalCancel(out);
    MP_CHECK(out.size() == 6, "a general cancel, the whole registration -- never the blower");

    // The stepper: frames of its own, every one there from the start
    // (#1245). An empty frame is stepped to and recalls nothing.
    out.clear();
    MP_CHECK(pc.stepNext(false, read, out) && pc.frame() == 1 && out.empty(),
             "an empty sequence steps to frame 1, which changes nothing");
    MP_CHECK(pc.stepPrev(false, read, out) == false && pc.frame() == 1, "and is held at frame 1");
    drawn.clear();
    draw(K::Stop, 1);
    MP_CHECK(pc.gotoFrame(1, true, read, out) && pc.frame() == 1, "with Set on, a frame captures");
    draw(K::Stop, 3);
    MP_CHECK(pc.stepNext(true, read, out) && pc.frame() == 2 && pc.lastUsedFrame() == 2,
             "and stepping on is how the sequence grows");
    MP_CHECK(pc.stepPrev(false, read, out) && pc.frame() == 1, "stepping back recalls");
    out.clear();
    MP_CHECK(pc.stepNext(false, read, out) && has(out, K::Stop, 3, true),
             "stepping forward recalls the next frame");
    out.clear();
    MP_CHECK(pc.stepNext(false, read, out) && pc.frame() == 3 && out.empty(),
             "past the last frame set, an empty frame: its place is there, and the stops stay");
    MP_CHECK(pc.gotoFrame(1, false, read, out) && pc.frame() == 1, "back to frame 1");
    MP_CHECK(pc.insertFrame() && pc.frame() == 1 && pc.frameSet(2) && pc.lastUsedFrame() == 3,
             "inserting copies the current frame into a new one after it, as GrandOrgue does");
    out.clear();
    MP_CHECK(pc.stepNext(false, read, out) && pc.frame() == 2 && has(out, K::Stop, 1, true) &&
                 !has(out, K::Stop, 3, true),
             "the copy recalls the frame it was made from");
    MP_CHECK(pc.deleteFrame() && pc.frame() == 2 && pc.lastUsedFrame() == 2,
             "deleting takes the current frame out and closes the gap");
    MP_CHECK(pc.stepPrev(false, read, out), "back to frame 1");
    out.clear();
    MP_CHECK(pc.stepNext(false, read, out) && has(out, K::Stop, 3, true),
             "the frame after it moved down into its place");

    // Persistence: by key, so an organ update that adds stops keeps it.
    pc.setGeneralCount(20);
    const std::string text = pc.toText();
    PC back;
    back.reset(elements, divisions);
    MP_CHECK(back.fromText(text), "the file reads back");
    MP_CHECK(back.generalCount() == 20 && back.generalSet(1) && !back.generalSet(2) &&
                 back.divisionalSet(2, 1) && back.frameSet(2),
             "with every piston and frame where it was");
    out.clear();
    back.recallGeneral(1, out);
    MP_CHECK(has(out, K::Stop, 3, true) && has(out, K::Stop, 4, false),
             "and holding the same registration");

    // The window's - and + : one at a time up to ten, rows of ten above.
    MP_CHECK(PC::steppedGeneralCount(10, -1) == 9 && PC::steppedGeneralCount(8, 1) == 9 &&
                 PC::steppedGeneralCount(9, 1) == 10 && PC::steppedGeneralCount(10, 1) == 20 &&
                 PC::steppedGeneralCount(20, -1) == 10 && PC::steppedGeneralCount(25, -1) == 20 &&
                 PC::steppedGeneralCount(25, 1) == 30,
             "the general count steps by one up to ten and by ten above");
    MP_CHECK(PC::steppedGeneralCount(1, -1) == 1 && PC::steppedGeneralCount(100, 1) == 100,
             "and stays within 1 to 100");
    back.setGeneralCount(8);
    PC eight;
    eight.reset(elements, divisions);
    MP_CHECK(eight.fromText(back.toText()) && eight.generalCount() == 8,
             "a console with eight generals keeps eight");

    PC fewer;
    auto lessElements = elements;
    lessElements.erase(lessElements.begin() + 2);  // Principal 8 withdrawn
    fewer.reset(lessElements, divisions);
    fewer.fromText(text);
    out.clear();
    fewer.recallGeneral(1, out);
    MP_CHECK(out.size() == 5 && has(out, K::Stop, 1, true),
             "a stop the organ no longer has is dropped, and the rest still recall");

    // MIDI: every piston is a target, saved by name.
    mp::MidiMap map;
    mp::MidiBinding b;
    b.source.kind = mp::MidiSourceKind::Note;
    b.source.number = 40;
    b.targetKind = mp::MidiTargetKind::PlayerDivisional;
    b.targetId = mp::playerDivisionalTarget(2, 3);
    b.trigger = mp::MidiTrigger::Momentary;
    map.bind(b);
    b.source.number = 41;
    b.targetKind = mp::MidiTargetKind::Setter;
    b.targetId = mp::kSetterTarget;
    map.bind(b);
    mp::MidiMap again;
    again.fromText(map.toText());
    mp::MidiSource press;
    press.kind = mp::MidiSourceKind::Note;
    press.number = 40;
    const auto a = again.actionFor(press, 100);
    MP_CHECK(a.kind == mp::MidiTargetKind::PlayerDivisional &&
                 mp::playerDivisionalDivision(a.targetId) == 2 &&
                 mp::playerDivisionalPiston(a.targetId) == 3,
             "a divisional piston maps to MIDI and survives a save");
    MP_CHECK(!again.actionFor(press, 0).valid(), "and fires on the press, not the release");
    press.number = 41;
    MP_CHECK(again.actionFor(press, 100).engage && !again.actionFor(press, 0).engage,
             "the setter can be held from a console piston");
  }
};
static PlayerCombinationsTest g_playerCombinations;

// The crescendo, and everything else a shoe position moves.
//
// A crescendo is not a special mechanism: it is one continuous control with a
// ContinuousControlStageSwitch row per step, each naming the switch that fires
// that step's registration. The same rows start a blower and trigger enclosure
// noises. Each row is a THRESHOLD CROSSING, not a state, which is what lets an
// organ give a switch hysteresis.
// Two controls combined into a third. This is how a set's own settings page
// reaches its pipework: a level slider and an audio-group level are multiplied
// into the control that every pipe layer names as its amplitude scaler. Get
// this wrong and the sliders move numbers that touch no sound.
class DoubleLinkageTest final : public mp::test::Test {
public:
  DoubleLinkageTest()
    : Test("functional.control.double-linkage", Category::Functional) {}

  static mp::ContinuousControl control(mp::Id id, int dflt) {
    mp::ContinuousControl c;
    c.controlId = id;
    c.defaultValue = dflt;
    c.minValue = 0;
    c.maxValue = 127;
    return c;
  }

  static mp::ContinuousControlDoubleLinkage link(mp::Id dest, mp::Id a,
                                                 mp::Id b, int op,
                                                 double destCoef) {
    mp::ContinuousControlDoubleLinkage d;
    d.destControlId = dest;
    d.firstControlId = a;
    d.secondControlId = b;
    d.operationCode = op;
    d.destCoefficient = destCoef;
    return d;
  }

  void run() override {
    mp::OrganModel m;
    for (mp::Id id : {mp::Id(1), mp::Id(2), mp::Id(10), mp::Id(11), mp::Id(12)})
      m.continuousControls[id] = control(id, 0);

    // The shape a real set uses: two 0..127 levels multiplied and renormalised
    // by 1/127 so the product lands back in range.
    m.controlDoubleLinkages.push_back(link(10, 1, 2, 3, 1.0 / 127.0));
    m.controlDoubleLinkages.push_back(link(11, 1, 2, 1, 1.0)); // add
    m.controlDoubleLinkages.push_back(link(12, 1, 2, 2, 1.0)); // subtract

    mp::ContinuousControlBank bank;
    bank.reset(m);

    // Both full: the product must come back as full, not as 127*127.
    bank.setValue(1, 127);
    bank.setValue(2, 127);
    bank.propagate();
    MP_CHECK(bank.value(10) == 127,
             "two full levels multiply to full, renormalised");
    MP_CHECK(bank.value(11) == 127, "and an add saturates at the top");
    MP_CHECK(bank.value(12) == 0, "and a subtract of equals is zero");

    // Halve one of them. 127 * 64 / 127 = 64: a level slider at half should
    // halve the result, which is the whole point of the mechanism.
    bank.setValue(2, 64);
    bank.propagate();
    MP_CHECK(bank.value(10) == 64, "halving one source halves the product");

    // Either source at zero silences it, however loud the other is.
    bank.setValue(2, 0);
    bank.propagate();
    MP_CHECK(bank.value(10) == 0, "a source at zero takes the product to zero");

    // A chain: a single linkage feeding a double one. Real sets do this, and
    // both kinds have to settle in the same pass loop or the answer is stale.
    mp::OrganModel chained;
    for (mp::Id id : {mp::Id(1), mp::Id(2), mp::Id(3), mp::Id(10)})
      chained.continuousControls[id] = control(id, 0);
    mp::ContinuousControlLinkage single;
    single.sourceControlId = 1;
    single.destControlId = 3;   // 3 follows 1
    chained.controlLinkages.push_back(single);
    chained.controlDoubleLinkages.push_back(link(10, 3, 2, 3, 1.0 / 127.0));

    mp::ContinuousControlBank c2;
    c2.reset(chained);
    c2.setValue(1, 64);
    c2.setValue(2, 127);
    c2.propagate(1);  // 1 is pinned: the player moved it
    MP_CHECK(c2.value(3) == 64, "a single linkage carries the value along");
    MP_CHECK(c2.value(10) == 64,
             "and the double linkage downstream of it settles in the same pass");

    // An unknown operation code must not invent an answer. The loader rejects
    // those, so the bank should never see one — but if it does, the
    // destination keeps whatever it had.
    mp::OrganModel odd;
    odd.continuousControls[1] = control(1, 0);
    odd.continuousControls[2] = control(2, 0);
    odd.continuousControls[10] = control(10, 99);
    odd.controlDoubleLinkages.push_back(link(10, 1, 2, 42, 1.0));
    mp::ContinuousControlBank c3;
    c3.reset(odd);
    c3.setValue(1, 127);
    c3.setValue(2, 127);
    c3.propagate();
    MP_CHECK(c3.value(10) == 99,
             "an unknown operation leaves its destination alone");
  }
};
static DoubleLinkageTest g_doubleLinkage;

// A tremulant crossfade feeds one control from two linkages on the same
// switch, one live while it is engaged and one while it is not. Reading both
// as "while engaged" set them fighting: with the tremulant on, each pass
// overwrote the other's value, the solver never settled, and Erfurt spent a
// second on every audio block.
class ConditionSenseTest final : public mp::test::Test {
public:
  ConditionSenseTest()
    : Test("functional.control.condition-sense", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    for (mp::Id id : {mp::Id(23), mp::Id(24), mp::Id(41)})
      m.continuousControls[id] = DoubleLinkageTest::control(id, 0);
    mp::ContinuousControlLinkage on, off;
    on.sourceControlId = 23; on.destControlId = 41;
    on.conditionSwitchId = 702; on.conditionWhenEngaged = true;
    off.sourceControlId = 24; off.destControlId = 41;
    off.conditionSwitchId = 702; off.conditionWhenEngaged = false;
    m.controlLinkages = {off, on};

    mp::ContinuousControlBank bank;
    bank.reset(m);
    bank.setValue(23, 100);
    bank.setValue(24, 20);
    std::unordered_set<mp::Id> sw;
    bank.propagate(0, &sw);
    MP_CHECK(bank.value(41) == 20, "tremulant off: the disengaged-sense link drives");
    sw.insert(702);
    bank.propagate(0, &sw);
    MP_CHECK(bank.value(41) == 100, "tremulant on: only the engaged-sense link drives");
  }
};
static ConditionSenseTest g_conditionSense;

// One swell drawn twice, as Norwood draws it on the console and on the simple
// jamb (#366): each shoe feeds one hidden control, which moves the shutters
// and both pictures. The shoe moved last is the one it follows; the jamb's,
// listed last, overwrote the console's on every pass.
class TwoShoesTest final : public mp::test::Test {
public:
  TwoShoesTest() : Test("functional.control.two-shoes-one-swell", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    for (mp::Id id : {mp::Id(220), mp::Id(536), mp::Id(537), mp::Id(538), mp::Id(539), mp::Id(540)})
      m.continuousControls[id] = DoubleLinkageTest::control(id, 127);
    m.continuousControls[537].clickable = true;  // the console's shoe
    m.continuousControls[539].clickable = true;  // the simple jamb's
    auto wire = [&m](mp::Id from, mp::Id to) {
      mp::ContinuousControlLinkage l;
      l.sourceControlId = from;
      l.destControlId = to;
      m.controlLinkages.push_back(l);
    };
    wire(220, 536);  // the shutters
    wire(537, 220);
    wire(220, 538);  // the console's picture
    wire(539, 220);
    wire(220, 540);  // the jamb's picture
    mp::ContinuousControlBank bank;
    bank.reset(m);
    auto move = [&](mp::Id shoe, int v) {
      bank.setValue(shoe, v);
      bank.propagate(shoe);
    };
    move(537, 40);
    MP_CHECK(bank.value(220) == 40 && bank.value(536) == 40 && bank.value(540) == 40,
             "the console's shoe moves the swell and the jamb's picture: " + std::to_string(bank.value(220)));
    move(539, 90);
    MP_CHECK(bank.value(220) == 90 && bank.value(538) == 90, "and the jamb's shoe moves it back");
    move(537, 20);
    MP_CHECK(bank.value(220) == 20, "the console's again: the shoe moved last is followed");
  }
};
static TwoShoesTest g_twoShoes;


class StageSwitchTest final : public mp::test::Test {
public:
  StageSwitchTest()
    : Test("functional.control.stage-switches", Category::Functional) {}

  static mp::ContinuousControlStageSwitch step(mp::Id control, int value,
                                               mp::Id sw) {
    mp::ContinuousControlStageSwitch r;
    r.controlId = control;
    r.value = value;
    r.controlledSwitchId = sw;
    // A crescendo step claims every direction: it means "this step is the one
    // now", whichever way the shoe was moving.
    r.engageWhenIncreasing = r.engageWhenDecreasing = true;
    r.disengageWhenIncreasing = r.disengageWhenDecreasing = true;
    return r;
  }

  static mp::Id lastEngaged(const std::vector<mp::StageSwitchBank::Change>& v) {
    mp::Id id = 0;
    for (const auto& c : v)
      if (c.engage) id = c.switchId;
    return id;
  }

  void run() override {
    // A four-step crescendo at 0, 32, 64 and 96.
    mp::OrganModel m;
    m.controlStageSwitches = {step(51, 0, 901), step(51, 32, 902),
                              step(51, 64, 903), step(51, 96, 904)};

    mp::StageSwitchBank bank;
    bank.reset(m);
    MP_CHECK(bank.drives(51), "the shoe drives switches");
    MP_CHECK(!bank.drives(52), "and nothing else does");
    MP_CHECK(bank.stepCount(51) == 4, "four steps");

    // --- sweeping up -------------------------------------------------------
    std::vector<mp::StageSwitchBank::Change> out;
    bank.moveControl(51, 0, 127, out);
    MP_CHECK(lastEngaged(out) == 904,
             "sweeping the shoe to full leaves the topmost step engaged - the "
             "steps below it fire on the way past, and the last one wins");

    // Every step below the top must have been left behind rather than latched
    // on, or the shoe could never fire it again.
    int engagedAtEnd = 0;
    std::unordered_map<mp::Id, bool> state;
    for (const auto& c : out) state[c.switchId] = c.engage;
    for (const auto& [id, on] : state) {
      (void)id;
      if (on) ++engagedAtEnd;
    }
    MP_CHECK(engagedAtEnd == 1, "exactly one step is left standing");

    // --- and back down -----------------------------------------------------
    out.clear();
    bank.moveControl(51, 127, 0, out);
    MP_CHECK(lastEngaged(out) == 901,
             "sweeping back to nothing leaves the bottom step engaged, because "
             "the crossings fire in the order the shoe meets them");

    // --- a small move crosses nothing --------------------------------------
    out.clear();
    bank.moveControl(51, 10, 20, out);
    MP_CHECK(out.empty(), "a move between two steps changes nothing");
    out.clear();
    bank.moveControl(51, 40, 40, out);
    MP_CHECK(out.empty(), "and a move that is not a move does nothing at all");

    // --- landing exactly on a threshold ------------------------------------
    out.clear();
    bank.moveControl(51, 0, 32, out);
    MP_CHECK(lastEngaged(out) == 902,
             "arriving exactly on a step counts as reaching it");
    out.clear();
    bank.moveControl(51, 32, 33, out);
    MP_CHECK(out.empty(), "and leaving it does not fire it a second time");

    // --- hysteresis: two rows, one switch ----------------------------------
    // How an organ starts a blower: on when the value rises through 120, off
    // when it falls back through 126. A single-threshold rule cannot do this,
    // which is why the rows are crossings rather than states.
    mp::OrganModel blowerModel;
    mp::ContinuousControlStageSwitch on;
    on.controlId = 9001;
    on.value = 120;
    on.controlledSwitchId = 99;
    on.engageWhenIncreasing = true;
    mp::ContinuousControlStageSwitch off;
    off.controlId = 9001;
    off.value = 126;
    off.controlledSwitchId = 99;
    off.disengageWhenDecreasing = true;
    blowerModel.controlStageSwitches = {on, off};

    mp::StageSwitchBank blower;
    blower.reset(blowerModel);

    out.clear();
    blower.moveControl(9001, 0, 127, out);
    MP_CHECK(out.size() == 1 && out.front().switchId == 99 && out.front().engage,
             "rising past 120 starts the blower, and passing 126 does not stop "
             "it again on the way up");

    out.clear();
    blower.moveControl(9001, 127, 121, out);
    MP_CHECK(out.size() == 1 && !out.front().engage,
             "and falling back through 126 stops it");

    out.clear();
    blower.moveControl(9001, 121, 0, out);
    MP_CHECK(out.empty(),
             "falling further past 120 does nothing: that row only ever starts "
             "it, which is the whole point of two rows");

    // --- rows sharing a threshold are one step (#1183) ---------------------
    // Alessandria's load sequence: a control rising to 127 engages two init
    // switches, one per blower, and each stays engaged.
    mp::OrganModel initModel;
    auto initRow = [](mp::Id control, int value, mp::Id sw) {
      mp::ContinuousControlStageSwitch r;
      r.controlId = control;
      r.value = value;
      r.controlledSwitchId = sw;
      r.engageWhenIncreasing = true;
      return r;
    };
    initModel.controlStageSwitches = {initRow(9002, 127, 109), initRow(9002, 127, 209)};
    mp::StageSwitchBank init;
    init.reset(initModel);
    out.clear();
    init.moveControl(9002, 0, 127, out);
    std::unordered_map<mp::Id, bool> initState;
    for (const auto& c : out) initState[c.switchId] = c.engage;
    MP_CHECK(initState.size() == 2 && initState[109] && initState[209],
             "both switches at one threshold stay engaged");

    // A crescendo whose step engages two switches at once leaves both behind
    // together at the next step.
    mp::OrganModel pairModel;
    pairModel.controlStageSwitches = {step(51, 10, 901), step(51, 10, 902), step(51, 20, 903)};
    mp::StageSwitchBank pair;
    pair.reset(pairModel);
    out.clear();
    pair.moveControl(51, 0, 10, out);
    std::unordered_map<mp::Id, bool> pairState;
    for (const auto& c : out) pairState[c.switchId] = c.engage;
    MP_CHECK(pairState[901] && pairState[902], "a step of two switches engages both");
    MP_CHECK(pair.currentStep(51) == 1, "and reads as the first step");
    out.clear();
    pair.moveControl(51, 10, 20, out);
    pairState.clear();
    for (const auto& c : out) pairState[c.switchId] = c.engage;
    MP_CHECK(pairState.count(901) && !pairState[901] && pairState.count(902) && !pairState[902] && pairState[903],
             "the next step leaves both behind");

    // --- Düren's crescendo (#1274) -----------------------------------------
    // Each step engages its switch on the way up and only releases it on the
    // way down; the switch fires the step's combination (type 4), which sets
    // every stop. Leaving a step on the way down must play the step below.
    mp::OrganModel duren;
    auto durenRow = [](int value, mp::Id sw) {
      mp::ContinuousControlStageSwitch r;
      r.controlId = 5;
      r.value = value;
      r.controlledSwitchId = sw;
      r.engageWhenIncreasing = true;
      r.disengageWhenDecreasing = true;
      return r;
    };
    duren.controlStageSwitches = {durenRow(0, 700), durenRow(4, 701), durenRow(8, 702), durenRow(13, 703)};
    for (mp::Id k = 0; k < 4; ++k) {
      mp::Combination c;
      c.combinationId = 1000 + k;
      c.type = 4;
      c.activatingSwitchId = 700 + k;
      duren.combinations[c.combinationId] = c;
    }
    // A blower on the same kind of rows, firing nothing: left as it is.
    mp::ContinuousControlStageSwitch blowerOn = durenRow(120, 99);
    blowerOn.controlId = 9001;
    duren.controlStageSwitches.push_back(blowerOn);
    mp::StageSwitchBank cres;
    cres.reset(duren);
    out.clear();
    cres.moveControl(5, 0, 13, out);
    // Steps are counted from the row at 0, so 703 is the fourth.
    MP_CHECK(lastEngaged(out) == 703 && cres.currentStep(5) == 4, "up to the last step, landing exactly on 13");
    out.clear();
    cres.moveControl(5, 13, 9, out);
    std::unordered_map<mp::Id, bool> cresState;
    for (const auto& c : out) cresState[c.switchId] = c.engage;
    MP_CHECK(cresState.count(703) && !cresState[703], "leaving 13 downwards releases that step");
    MP_CHECK(cresState[702], "and plays the one below again: " + std::to_string(out.size()) + " changes");
    MP_CHECK(cres.currentStep(5) == 3, "which is the step now");
    out.clear();
    cres.moveControl(5, 9, 8, out);
    MP_CHECK(out.empty(), "arriving on 8 from above is still that step");
    out.clear();
    cres.moveControl(5, 9, 0, out);
    MP_CHECK(lastEngaged(out) == 700, "back to the start plays the first step's combination last");
    out.clear();
    cres.moveControl(5, 0, 6, out);
    MP_CHECK(lastEngaged(out) == 701, "and forward again plays the next");
    out.clear();
    cres.moveControl(9001, 0, 127, out);
    out.clear();
    cres.moveControl(9001, 127, 0, out);
    MP_CHECK(out.size() == 1 && out.front().switchId == 99 && !out.front().engage,
             "a blower's release row stops it and fires nothing else");

    // --- the same crescendo on the event network ---------------------------
    // Hauptwerk taken literally: every step passed on the way up stays
    // engaged, so the step below is released and engaged again, and its
    // switch fires its combination once more.
    for (mp::Id id : {mp::Id{700}, mp::Id{701}, mp::Id{702}, mp::Id{703}, mp::Id{99}}) {
      mp::Switch s;
      s.switchId = id;
      duren.switches[id] = s;
    }
    for (mp::Id id : {mp::Id{5}, mp::Id{9001}}) {
      mp::ContinuousControl c;
      c.controlId = id;
      duren.continuousControls[id] = c;
    }
    struct Moves final : mp::NetworkListener {
      std::vector<std::pair<mp::Id, bool>> moved;
      void switchMoved(mp::Id id, bool engaged, double) override { moved.emplace_back(id, engaged); }
    } moves;
    const auto lastOn = [&moves] {
      for (auto m = moves.moved.rbegin(); m != moves.moved.rend(); ++m)
        if (m->second) return m->first;
      return mp::Id{0};
    };
    mp::EventNetwork net;
    net.setDrivesStages(true);
    net.setListener(&moves);
    net.resetSwitches(duren);
    net.resetControls(duren, nullptr);
    net.propagate(0, &net.engagedSwitches());
    net.setValue(5, 13);
    MP_CHECK(lastOn() == 703 && net.engaged(701) && net.engaged(702) && net.engaged(703),
             "event: up to 13, each step passed engaged and 703 last");
    moves.moved.clear();
    net.setValue(5, 9);
    MP_CHECK(!net.engaged(703), "event: leaving 13 downwards releases that step");
    MP_CHECK(moves.moved.size() == 3 && moves.moved[1] == std::make_pair(mp::Id{702}, false) &&
                 moves.moved[2] == std::make_pair(mp::Id{702}, true),
             "event: and moves the step below out and in again: " + std::to_string(moves.moved.size()) + " moves");
    moves.moved.clear();
    net.setValue(5, 8);
    MP_CHECK(moves.moved.empty() && net.engaged(702), "event: arriving on 8 from above is still that step");
    net.setValue(5, 0);
    MP_CHECK(lastOn() == 700 && net.engaged(700) && !net.engaged(701) && !net.engaged(702),
             "event: back to the start plays the first step's combination last");
    moves.moved.clear();
    net.setValue(5, 6);
    MP_CHECK(lastOn() == 701 && moves.moved.size() == 1, "event: and forward again plays the next");
    net.setValue(9001, 127);
    MP_CHECK(net.engaged(99), "event: the blower starts");
    moves.moved.clear();
    net.setValue(9001, 0);
    MP_CHECK(moves.moved.size() == 1 && moves.moved.front() == std::make_pair(mp::Id{99}, false),
             "event: a blower's release row stops it and fires nothing else");

    // Alessandria's crescendo: every row claims all four, each switch fires
    // its step's combination. On the event network a row that engages and
    // releases for one direction pulses its switch, so each crossing fires.
    mp::OrganModel ales;
    for (const auto& [value, id] : {std::pair<int, mp::Id>{2, 800}, {5, 801}, {9, 802}}) {
      ales.controlStageSwitches.push_back(step(6, value, id));
      mp::Switch s;
      s.switchId = id;
      ales.switches[id] = s;
      mp::Combination c;
      c.combinationId = 2000 + id;
      c.type = 4;
      c.activatingSwitchId = id;
      ales.combinations[c.combinationId] = c;
    }
    mp::ContinuousControl shoe;
    shoe.controlId = 6;
    ales.continuousControls[6] = shoe;
    mp::EventNetwork pulsed;
    pulsed.setDrivesStages(true);
    pulsed.setListener(&moves);
    pulsed.resetSwitches(ales);
    pulsed.resetControls(ales, nullptr);
    pulsed.propagate(0, &pulsed.engagedSwitches());
    moves.moved.clear();
    pulsed.setValue(6, 9);
    MP_CHECK(moves.moved.size() == 6 && lastOn() == 802 && !pulsed.engaged(802),
             "event, all four: each step passed on the way up pulsed, 802 last: " +
                 std::to_string(moves.moved.size()) + " moves");
    moves.moved.clear();
    pulsed.setValue(6, 3);
    MP_CHECK(moves.moved.size() == 2 && lastOn() == 801,
             "event, all four: on the way down, the step whose threshold the shoe passed");
    moves.moved.clear();
    pulsed.setValue(6, 0);
    MP_CHECK(lastOn() == 800, "event, all four: back to the start, the first step");
  }
};
static StageSwitchTest g_stageSwitches;

// Pistons. A combination is a list of switches and the state each should be
// in; pressing its piston sets them, pressing it with the setter held stores
// what is drawn. The part that is easy to get wrong is not the recall — it is
// finding which switch fires which combination, because an organ with ordinary
// generals names no switch anywhere and wires them by assignment code.
class CombinationTest final : public mp::test::Test {
public:
  CombinationTest()
    : Test("functional.combinations.pistons", Category::Functional) {}

  // Three stops, a general piston and a general cancel, wired the way Lemmer
  // wires them: by matching assignment code, with nothing named explicitly.
  static mp::OrganModel organ() {
    mp::OrganModel m;
    for (mp::Id id : {mp::Id{201}, mp::Id{202}, mp::Id{203}}) {
      mp::Switch sw;
      sw.switchId = id;
      m.switches[id] = sw;
    }
    // The piston switches. Momentary, as a piston is.
    mp::Switch general1;
    general1.switchId = 101;
    general1.asgnCode = 101; // "Comb. Gen. 01"
    general1.latching = false;
    m.switches[101] = general1;

    mp::Switch cancel;
    cancel.switchId = 100;
    cancel.asgnCode = 100; // "Comb. Gen. Cancel"
    cancel.latching = false;
    m.switches[100] = cancel;

    auto makeCombo = [&](mp::Id id, int type, const char* name) {
      mp::Combination c;
      c.combinationId = id;
      c.type = type;
      c.name = name;
      for (mp::Id sw : {mp::Id{201}, mp::Id{202}, mp::Id{203}}) {
        mp::CombinationElement el;
        el.combinationId = id;
        el.controlledSwitchId = sw;
        el.capturedSwitchId = sw;
        c.elements.push_back(el);
      }
      if (c.isCancel()) {
        c.canEngage = false;
        c.canDisengage = true;
      }
      m.combinations[id] = std::move(c);
    };
    makeCombo(3073, 101, "General 01");
    makeCombo(1537, 100, "General cancel");
    return m;
  }

  static bool moves(const std::vector<mp::CombinationSystem::Change>& v,
                    mp::Id sw, bool engage) {
    for (const auto& c : v)
      if (c.switchId == sw && c.engage == engage) return true;
    return false;
  }

  void run() override {
    auto m = organ();
    mp::CombinationSystem combos;
    combos.reset(m);

    // --- finding the piston ---------------------------------------------
    MP_CHECK(combos.combinationForSwitch(101) == 3073,
             "a general piston finds its combination through the assignment "
             "code, with nothing naming it - which is how real organs wire it");
    MP_CHECK(combos.combinationForSwitch(100) == 1537, "and so does the cancel");
    MP_CHECK(combos.combinationForSwitch(201) == 0, "a drawstop is not a piston");

    // --- an empty piston --------------------------------------------------
    std::vector<mp::CombinationSystem::Change> changes;
    combos.recall(3073, changes);
    MP_CHECK(changes.size() == 3, "an unset general still moves what it controls");
    MP_CHECK(moves(changes, 201, false) && moves(changes, 202, false),
             "and moves it all out, because it holds nothing yet");

    // --- capture -----------------------------------------------------------
    std::unordered_set<mp::Id> drawn{201, 203};
    const auto live = [&drawn](mp::Id id) { return drawn.count(id) != 0; };
    MP_CHECK(combos.capture(3073, live), "capture stores what is drawn");
    MP_CHECK(combos.programmedCount() == 1, "one piston now holds something");

    changes.clear();
    combos.recall(3073, changes);
    MP_CHECK(moves(changes, 201, true) && moves(changes, 203, true) &&
                 moves(changes, 202, false),
             "and recalling it puts exactly those stops back");

    // --- cancel ------------------------------------------------------------
    changes.clear();
    combos.recall(1537, changes);
    MP_CHECK(changes.size() == 3, "a cancel touches everything it controls");
    for (const auto& c : changes)
      MP_CHECK(!c.engage, "and only ever takes stops out, never puts them in");

    // Capturing a cancel must not turn it into an ordinary general.
    MP_CHECK(combos.capture(1537, live), "a cancel captures like any other");
    changes.clear();
    combos.recall(1537, changes);
    for (const auto& c : changes)
      MP_CHECK(!c.engage,
               "and still only cancels, because that is its type and not its "
               "contents");

    // --- saving and coming back -------------------------------------------
    const std::string text = combos.toText();
    mp::CombinationSystem reloaded;
    reloaded.reset(m);
    MP_CHECK(reloaded.programmedCount() == 0, "a fresh organ holds nothing");
    MP_CHECK(reloaded.fromText(text), "the saved file reads back cleanly");
    changes.clear();
    reloaded.recall(3073, changes);
    MP_CHECK(moves(changes, 201, true) && moves(changes, 203, true) &&
                 moves(changes, 202, false),
             "and the registration survives the round trip");

    // A file saved against a different organ must not invent switches.
    mp::CombinationSystem other;
    other.reset(m);
    MP_CHECK(!other.fromText("3073 999 1\n"),
             "a line naming a switch this organ does not have is reported");
    MP_CHECK(other.programmedCount() == 0, "and nothing is invented from it");

    // --- setter mode -------------------------------------------------------
    MP_CHECK(!combos.captureMode(), "the setter starts out");
    combos.setCaptureMode(true);
    MP_CHECK(combos.captureMode(), "and can be held");

    // --- memory switches: a crescendo page's cells (#1171, #1274) ----------
    // A step whose element for stop 201 is held by cell 901: the cell shows
    // the shipped state, and moving it changes what the step recalls.
    mp::OrganModel cells = organ();
    for (mp::Id id : {mp::Id{901}, mp::Id{902}}) {
      mp::Switch s;
      s.switchId = id;
      cells.switches[id] = s;
    }
    mp::Combination step;
    step.combinationId = 1001;
    step.type = 4;
    step.activatingSwitchId = 801;
    step.allowsCapture = false;
    mp::CombinationElement onCell;
    onCell.combinationId = 1001;
    onCell.controlledSwitchId = 201;
    onCell.storedEngaged = true;
    onCell.memorySwitchId = 901;
    mp::CombinationElement offCell = onCell;
    offCell.controlledSwitchId = 202;
    offCell.storedEngaged = false;
    offCell.memorySwitchId = 902;
    step.elements = {onCell, offCell};
    cells.combinations[step.combinationId] = step;
    mp::CombinationSystem cres;
    cres.reset(cells);
    MP_CHECK(cres.isMemorySwitch(901) && !cres.isMemorySwitch(201), "the cells are known");
    std::vector<mp::CombinationSystem::Change> shown;
    cres.memoryStates(shown);
    MP_CHECK(moves(shown, 901, true) && moves(shown, 902, false), "each cell shows its element as shipped");
    MP_CHECK(cres.memoryMoved(902, true), "a cell clicked changes the step");
    MP_CHECK(!cres.memoryMoved(902, true), "and the same state again changes nothing");
    MP_CHECK(!cres.memoryMoved(201, true), "a switch that is no cell changes nothing");
    changes.clear();
    cres.recall(1001, changes);
    MP_CHECK(moves(changes, 201, true) && moves(changes, 202, true), "the step now draws both");
    mp::CombinationSystem cresBack;
    cresBack.reset(cells);
    MP_CHECK(cresBack.fromText(cres.toText()), "saved and read back");
    shown.clear();
    cresBack.memoryStatesOf(1001, shown);
    MP_CHECK(moves(shown, 902, true), "with the cell as the player left it");
  }
};
static CombinationTest g_combinationPistons;

// The switch network: what a drawstop actually does.
//
// On a real console the switch a player clicks is almost never the switch
// anything reads. Lemmer's coupler is three switches: the drawn one (10102),
// the logical coupler (1006) and the node the key flow consults (10101). Miss
// the wiring and the drawstop moves on screen and couples nothing, which is
// exactly what happened before this existed.
class SwitchNetworkTest final : public mp::test::Test {
public:
  SwitchNetworkTest()
    : Test("functional.control.switch-network", Category::Functional) {}

  static mp::SwitchLinkage wire(mp::Id from, mp::Id to, mp::Id condition = 0) {
    mp::SwitchLinkage l;
    l.sourceSwitchId = from;
    l.destSwitchId = to;
    l.conditionSwitchId = condition;
    return l;
  }

  static void addSwitch(mp::OrganModel& m, mp::Id id, bool defaultEngaged = false) {
    mp::Switch sw;
    sw.switchId = id;
    sw.defaultEngaged = defaultEngaged;
    m.switches[id] = sw;
  }

  void run() override {
    // --- an organ with no wiring at all --------------------------------
    {
      mp::OrganModel m;
      addSwitch(m, 1);
      mp::SwitchNetwork net;
      net.reset(m);
      MP_CHECK(net.linkageCount() == 0, "nothing is wired");
      MP_CHECK(!net.engaged(1), "and the switch is out");
      net.set(1, true);
      MP_CHECK(net.engaged(1), "setting it engages it, and nothing else");
      MP_CHECK(net.lastChanges().size() == 1, "one switch moved");
    }

    // --- an exclusive group (#814): Burton-Hill's Matrix Swell 1/2/3 --------
    // Knob 20 drives node 11; 11, 12 and 13 form a group, 12 engaged at load.
    // Node 12 drives 30. Drawing the knob engages 11 and releases 12, and 30
    // follows 12 out. Engaging 13 releases 11; a disengage moves no other.
    {
      mp::OrganModel m;
      for (mp::Id id : {mp::Id{20}, mp::Id{11}, mp::Id{13}, mp::Id{30}}) addSwitch(m, id);
      addSwitch(m, 12, true);
      m.switchLinkages.push_back(wire(20, 11));
      m.switchLinkages.push_back(wire(12, 30));
      m.exclusiveGroups.push_back({11, 12, 13});
      mp::SwitchNetwork net;
      net.reset(m);
      MP_CHECK(net.engaged(12) && net.engaged(30), "the default member and what it drives are in");
      net.set(20, true);
      MP_CHECK(net.engaged(11), "the knob engages its member");
      MP_CHECK(!net.engaged(12), "and the member that was in is released");
      MP_CHECK(!net.engaged(30), "with what it drives");
      net.set(13, true);
      MP_CHECK(net.engaged(13) && !net.engaged(11) && !net.engaged(12), "one member at a time");
      net.set(13, false);
      MP_CHECK(!net.engaged(11) && !net.engaged(12) && !net.engaged(13),
               "releasing a member engages no other");
    }

    // --- a 1/7 link gated by a pulse at load (Oloron, #263) -------------
    // "Enable Appels d'anches on load" (142) reaches the reed ventil (30)
    // while the load pulse (108) is on. The pulse ending leaves the ventil
    // drawn; the source letting go still takes it back.
    {
      mp::OrganModel m;
      for (mp::Id id : {mp::Id{142}, mp::Id{108}, mp::Id{30}}) addSwitch(m, id);
      auto gated = wire(142, 30, 108);
      gated.engageAction = 1;
      gated.disengageAction = 7;
      m.switchLinkages.push_back(gated);
      mp::SwitchNetwork net;
      net.reset(m);
      net.set(142, true);
      MP_CHECK(!net.engaged(30), "the option alone draws nothing until the organ loads");
      net.set(108, true);
      MP_CHECK(net.engaged(30), "the load pulse draws the ventil");
      net.set(108, false);
      MP_CHECK(net.engaged(30), "and the ventil stays drawn when the pulse ends");
      net.set(108, true);
      net.set(142, false);
      MP_CHECK(!net.engaged(30), "a 7 still disengages when its own source lets go");
    }

    // --- a momentary setter with 1/7 and 2/7 (Saint-Jean-de-Luz, #1146) --
    // "Reset to defaults" (151) springs back. Pressed, it draws "Blower start
    // on load" (141) and pushes in "Extended keyboard compass" (111). Let go,
    // both stay where it put them. A momentary trigger (300) on a 4/7 wire
    // still follows the button, so the next press fires it again.
    {
      mp::OrganModel m;
      for (mp::Id id : {mp::Id{151}, mp::Id{141}, mp::Id{111}, mp::Id{300}}) addSwitch(m, id);
      m.switches[151].latching = false;
      m.switches[300].latching = false;
      m.switches[111].defaultEngaged = true;
      auto set = wire(151, 141);
      set.disengageAction = 7;
      auto clear = wire(151, 111);
      clear.engageAction = 2;
      clear.disengageAction = 7;
      auto trigger = wire(151, 300);
      trigger.engageAction = 4;
      trigger.disengageAction = 7;
      m.switchLinkages.push_back(set);
      m.switchLinkages.push_back(clear);
      m.switchLinkages.push_back(trigger);
      mp::SwitchNetwork net;
      net.reset(m);
      MP_CHECK(!net.engaged(141) && net.engaged(111), "the starting state");
      net.set(151, true);
      MP_CHECK(net.engaged(141) && !net.engaged(111) && net.engaged(300), "the press sets both and fires the trigger");
      net.set(151, false);
      MP_CHECK(net.engaged(141), "the release leaves the blower option drawn");
      MP_CHECK(!net.engaged(111), "and the compass pushed in");
      MP_CHECK(!net.engaged(300), "the momentary trigger lets go with the button");
      net.set(141, false);
      net.set(151, true);
      net.set(151, false);
      MP_CHECK(net.engaged(141), "a second press draws it again and it stays");
    }

    // --- the shape Lemmer actually uses --------------------------------
    // The drawn drawstop and the logical switch drive EACH OTHER, so that
    // moving either moves both; the logical one then drives the node the key
    // flow reads. That mutual pair is a loop, and it must settle.
    {
      mp::OrganModel m;
      for (mp::Id id : {mp::Id{10102}, mp::Id{1006}, mp::Id{10101}}) addSwitch(m, id);
      m.switchLinkages.push_back(wire(10102, 1006));
      m.switchLinkages.push_back(wire(1006, 10102));
      m.switchLinkages.push_back(wire(1006, 10101));

      mp::SwitchNetwork net;
      net.reset(m);
      MP_CHECK(!net.engaged(10101), "the coupling node starts out");

      net.set(10102, true); // the player clicks the drawstop
      MP_CHECK(net.engaged(1006) && net.engaged(10101),
               "clicking the drawn drawstop reaches the node two wires away");
      MP_CHECK(!net.lastChangeRanAway(),
               "and the mutual pair settles rather than ringing");
      MP_CHECK(net.lastChanges().size() == 3,
               "all three switches moved, so all three fire their noises");

      net.set(10102, false);
      MP_CHECK(!net.engaged(1006) && !net.engaged(10101),
               "and letting it out takes the whole chain with it");

      // The other half of the pair drives it just as well, which is the point
      // of wiring it both ways.
      net.set(1006, true);
      MP_CHECK(net.engaged(10102) && net.engaged(10101),
               "and moving the logical switch moves the drawn one");
    }

    // --- several wires into one node -----------------------------------
    // Nancy feeds its coupler nodes from more than one place. Whichever says
    // "on" wins; the ones that say nothing must not turn it back off.
    {
      mp::OrganModel m;
      for (mp::Id id : {mp::Id{1}, mp::Id{2}, mp::Id{3}, mp::Id{9}}) addSwitch(m, id);
      m.switchLinkages.push_back(wire(1, 9));
      m.switchLinkages.push_back(wire(2, 9, /*condition*/ 3));

      mp::SwitchNetwork net;
      net.reset(m);
      net.set(1, true);
      MP_CHECK(net.engaged(9),
               "one wire asserting engage is enough, even though the other is "
               "quiet - this is what a last-writer-wins rule got wrong");

      net.set(1, false);
      MP_CHECK(!net.engaged(9), "and with nothing asserting, the node is out");

      // The conditional wire needs both its source and its condition.
      net.set(2, true);
      MP_CHECK(!net.engaged(9), "a conditional wire with its condition out does nothing");
      net.set(3, true);
      MP_CHECK(net.engaged(9), "and fires once the condition is in");
    }

    // --- an inverting wire ----------------------------------------------
    // Written as a link that fires from the source's OFF state. This is how a
    // unison off is wired, and getting the sense backwards silences a manual.
    {
      mp::OrganModel m;
      addSwitch(m, 1);
      addSwitch(m, 9);
      auto inv = wire(1, 9);
      inv.sourceWhenEngaged = false;
      m.switchLinkages.push_back(inv);

      mp::SwitchNetwork net;
      net.reset(m);
      MP_CHECK(net.engaged(9), "an inverting wire holds its node on while the source is out");
      net.set(1, true);
      MP_CHECK(!net.engaged(9), "and releases it when the source is drawn");
    }

    // --- defaults --------------------------------------------------------
    // An organ that ships with its blower running comes up that way, and the
    // default propagates through the wiring like any other state.
    {
      mp::OrganModel m;
      addSwitch(m, 1, /*defaultEngaged*/ true);
      addSwitch(m, 9);
      m.switchLinkages.push_back(wire(1, 9));

      mp::SwitchNetwork net;
      net.reset(m);
      MP_CHECK(net.engaged(1) && net.engaged(9),
               "a default-engaged switch is on at load, and so is what it drives");
      MP_CHECK(net.lastChanges().empty(),
               "and the load is a baseline, not a pile of switch noises");
    }

    // --- a wiring loop must not hang -------------------------------------
    {
      mp::OrganModel m;
      for (mp::Id id : {mp::Id{1}, mp::Id{2}, mp::Id{3}}) addSwitch(m, id);
      m.switchLinkages.push_back(wire(1, 2));
      m.switchLinkages.push_back(wire(2, 3));
      m.switchLinkages.push_back(wire(3, 1));

      mp::SwitchNetwork net;
      net.reset(m);
      MP_CHECK(!net.engaged(1), "a ring with nothing driving it stays out");
      net.set(1, true);
      MP_CHECK(net.engaged(2) && net.engaged(3),
               "and once one is set the whole ring comes on, once");
      MP_CHECK(!net.lastChangeRanAway(), "settling rather than ringing");
    }

    // --- a cancel has to be able to push a knob back out ------------------
    // The reason switches latch rather than being derived from their inputs.
    // A general cancel turns the logical stop switch off; the drawn knob is
    // wired both ways, so it follows. Derive each switch from its inputs
    // instead and the still-drawn knob turns the stop straight back on.
    {
      mp::OrganModel m;
      addSwitch(m, 10103); // the drawn knob
      addSwitch(m, 2001);  // the logical stop
      m.switchLinkages.push_back(wire(10103, 2001));
      m.switchLinkages.push_back(wire(2001, 10103));

      mp::SwitchNetwork net;
      net.reset(m);
      net.set(10103, true);
      MP_CHECK(net.engaged(2001), "clicking the knob draws the stop");

      net.set(2001, false); // what a general cancel does
      MP_CHECK(!net.engaged(2001) && !net.engaged(10103),
               "and cancelling the stop pushes the knob back out with it");
    }

    // --- a demo's locked stop stays in, whatever draws it ------------------
    // Its knob (10104) and its stop (2002) are held off. A general (300) wired
    // to the knob, a click on it, and a tutti (301) drawing the stop all leave
    // both in; the stop with pipes (2003) on the same general still draws.
    {
      mp::OrganModel m;
      for (mp::Id id : {mp::Id{10104}, mp::Id{2002}, mp::Id{2003}, mp::Id{300}, mp::Id{301}})
        addSwitch(m, id);
      m.switchLinkages.push_back(wire(10104, 2002));
      m.switchLinkages.push_back(wire(2002, 10104));
      m.switchLinkages.push_back(wire(300, 10104));
      m.switchLinkages.push_back(wire(300, 2003));
      m.switchLinkages.push_back(wire(301, 2002));

      mp::SwitchNetwork net;
      net.reset(m);
      net.set(10104, true);
      MP_CHECK(net.engaged(2002), "before the hold the knob draws the stop");
      net.holdOff({10104, 2002});
      MP_CHECK(!net.engaged(10104) && !net.engaged(2002), "the hold pushes both in");
      net.set(300, true);
      MP_CHECK(net.engaged(2003), "the general draws the stop with pipes");
      MP_CHECK(!net.engaged(10104) && !net.engaged(2002), "and leaves the locked one in");
      net.set(301, true);
      MP_CHECK(!net.engaged(2002), "so does the tutti");
      net.set(10104, true);
      MP_CHECK(!net.engaged(10104) && !net.engaged(2002), "and so does a click");
      MP_CHECK(net.heldOff(2002) && !net.heldOff(2003), "only the locked switches are held");
      net.reset(m);
      net.set(10104, true);
      MP_CHECK(net.engaged(2002), "a reset, which a new organ brings, lets them go");
    }
  }
};
static SwitchNetworkTest g_switchNetwork;

// Coupling. A Hauptwerk organ has no coupler objects: it has key-flow edges
// from a keyboard to another keyboard or to a division, each optionally gated
// on a switch. "Great to Pedal 8" is one such edge. So the whole of coupling is
// a graph walk, and the failures that matter are a manual reaching nothing (a
// silent organ) or reaching everything (an organ permanently coupled to
// itself, which is what this did before).
class CouplerGraphTest final : public mp::test::Test {
public:
  CouplerGraphTest() : Test("functional.control.key-flow", Category::Functional) {}

  // Two manuals and a pedal, wired the way a real organ is.
  static mp::OrganModel organ() {
    mp::OrganModel m;
    for (int d = 1; d <= 3; ++d) {
      mp::Division div;
      div.divisionId = d;
      div.name = d == 1 ? "Pedal" : (d == 2 ? "Great" : "Swell");
      m.divisions[d] = div;
    }
    for (int k = 1; k <= 3; ++k) {
      mp::Keyboard kb;
      kb.keyboardId = k;
      kb.assignmentCode = k;
      kb.primaryDivisionHint = k;
      kb.numKeys = k == 1 ? 32 : 61;
      kb.firstMidiNote = 36;
      m.keyboards[k] = kb;
    }
    return m;
  }

  static mp::KeyAction edge(int from, int toDivision, mp::Id condition = 0,
                            int increment = 0) {
    mp::KeyAction a;
    a.sourceKeyboard = from;
    a.destIsKeyboard = false;
    a.destDivision = toDivision;
    a.conditionSwitchId = condition;
    a.midiIncrement = increment;
    return a;
  }

  static bool reaches(const std::vector<mp::ExpandedNote>& v, int div, int note) {
    for (const auto& n : v)
      if (n.divisionId == div && n.midiNote == note) return true;
    return false;
  }

  void run() override {
    // --- the plain case ---------------------------------------------------
    {
      auto m = organ();
      // Great to Pedal 8, the commonest coupler there is.
      m.keyActions.push_back(edge(1, 2, /*condition*/ 500));
      mp::CouplerMatrix flow;
      flow.reset(m);

      MP_CHECK(!flow.usingFallback(), "the organ declares key flow");
      MP_CHECK(flow.inputKeyboards().size() == 3,
               "all three manuals are playable");

      const std::unordered_set<mp::Id> nothing;
      auto pedal = flow.expand(1, 40, 1.0f, nothing);
      MP_CHECK(pedal.size() == 1 && reaches(pedal, 1, 40),
               "a pedal key sounds the pedal division and nothing else - "
               "this is the whole point: an uncoupled manual is separate");

      auto great = flow.expand(2, 60, 1.0f, nothing);
      MP_CHECK(great.size() == 1 && reaches(great, 2, 60),
               "and the Great sounds only the Great");

      const std::unordered_set<mp::Id> coupled{500};
      auto both = flow.expand(1, 40, 1.0f, coupled);
      MP_CHECK(both.size() == 2 && reaches(both, 1, 40) && reaches(both, 2, 40),
               "drawing the coupler adds the Great to the pedal key");
      MP_CHECK(flow.expand(2, 60, 1.0f, coupled).size() == 1,
               "and does not couple the other way round");
    }

    // --- transposition ----------------------------------------------------
    {
      auto m = organ();
      m.keyActions.push_back(edge(2, 2, 501, -12)); // sub-octave on itself
      m.keyActions.push_back(edge(2, 3, 502, 12));  // Swell to Great 4'
      mp::CouplerMatrix flow;
      flow.reset(m);

      auto sub = flow.expand(2, 60, 1.0f, {501});
      MP_CHECK(reaches(sub, 2, 60) && reaches(sub, 2, 48),
               "a sub-octave coupler sounds the same division an octave down");
      auto oct = flow.expand(2, 60, 1.0f, {502});
      MP_CHECK(reaches(oct, 3, 72),
               "and a 4 foot coupler sounds the other division an octave up");

      // Off the end of the compass is silence, not a wrapped note.
      auto high = flow.expand(2, 120, 1.0f, {502});
      MP_CHECK(!reaches(high, 3, 132) && reaches(high, 2, 120),
               "a coupler that runs off the top of MIDI simply does not sound");
    }
    {
      // A coupling manual (Oloron, #264): keyboard 5 is played, feeds
      // keyboard 2 in unison, and keyboard 2 reaches the Grand Orgue and the
      // Recit only through the couplers GO/I (25) and R/I (29). It has no
      // division of its own, and plays what is coupled to it.
      mp::OrganModel m;
      for (mp::Id id : {mp::Id{2}, mp::Id{3}}) {
        mp::Division d;
        d.divisionId = id;
        m.divisions[id] = d;
      }
      for (mp::Id id : {mp::Id{2}, mp::Id{5}}) {
        mp::Keyboard k;
        k.keyboardId = id;
        k.accessibleForInput = id == 5;
        k.assignmentCode = id == 5 ? 2 : 0;
        m.keyboards[id] = k;
      }
      mp::KeyAction unison;
      unison.sourceKeyboard = 5;
      unison.destIsKeyboard = true;
      unison.destKeyboard = 2;
      m.keyActions.push_back(unison);
      for (const auto& [div, sw] : {std::pair<int, int>{2, 25}, {3, 29}}) {
        mp::KeyAction c;
        c.sourceKeyboard = 2;
        c.destIsKeyboard = false;
        c.destDivision = div;
        c.conditionSwitchId = sw;
        m.keyActions.push_back(c);
      }
      mp::CouplerMatrix flow;
      flow.reset(m);
      MP_CHECK(flow.expand(5, 60, 1.0f, {}).empty(),
               "the coupling manual sounds nothing with no coupler drawn");
      const auto go = flow.expand(5, 60, 1.0f, {25});
      MP_CHECK(go.size() == 1 && go[0].divisionId == 2, "GO/I couples the Grand Orgue alone");
      MP_CHECK(flow.expand(5, 60, 1.0f, {25, 29}).size() == 2, "and with R/I the Recit as well");
    }

    // --- the inverted sense (unison off) ----------------------------------
    {
      auto m = organ();
      m.keyboards[2].primaryDivisionHint = 0; // reached only through the edge
      auto off = edge(2, 2, 503);
      off.conditionWhenEngaged = false; // live while the switch is NOT engaged
      m.keyActions.push_back(off);
      mp::CouplerMatrix flow;
      flow.reset(m);

      MP_CHECK(flow.expand(2, 60, 1.0f, {}).size() == 1,
               "a unison-off edge is live while its switch is out");
      const auto silenced = flow.expand(2, 60, 1.0f, {503});
      MP_CHECK(!reaches(silenced, 2, 60),
               "and drawing the switch takes the division away");
    }

    // --- a unison off on a keyboard that names its division -----------------
    // St. Davids' Swell has the hint and this row together, an octave coupler
    // beside them, and a plain feed into a mirror keyboard with the same hint.
    // The row decides.
    {
      auto m = organ();
      auto off = edge(2, 2, 503);
      off.conditionWhenEngaged = false;
      m.keyActions.push_back(off);
      m.keyActions.push_back(edge(2, 2, 504, 12));
      mp::Keyboard mirror;
      mirror.keyboardId = 131;
      mirror.primaryDivisionHint = 2;
      m.keyboards[131] = mirror;
      mp::KeyAction toMirror;
      toMirror.sourceKeyboard = 2;
      toMirror.destIsKeyboard = true;
      toMirror.destKeyboard = 131;
      m.keyActions.push_back(toMirror);
      mp::CouplerMatrix flow;
      flow.reset(m);

      MP_CHECK(reaches(flow.expand(2, 60, 1.0f, {}), 2, 60),
               "the keyboard sounds its division with the Unison Off out");
      MP_CHECK(flow.expand(2, 60, 1.0f, {503}).empty(),
               "and nothing with the Unison Off drawn");
      const auto octave = flow.expand(2, 60, 1.0f, {503, 504});
      MP_CHECK(octave.size() == 1 && reaches(octave, 2, 72),
               "the octave coupler still sounds with the Unison Off drawn");
    }

    // An octave coupler onto the same division leaves the hint in place: Klais
    // and Goch write these with no row for the keyboard's own keys.
    {
      auto m = organ();
      m.keyActions.push_back(edge(2, 2, 504, 12));
      mp::CouplerMatrix flow;
      flow.reset(m);
      MP_CHECK(reaches(flow.expand(2, 60, 1.0f, {}), 2, 60),
               "a keyboard with only an octave coupler still sounds its division");
    }

    // --- the key window ---------------------------------------------------
    {
      auto m = organ();
      auto a = edge(1, 2, 0);
      a.firstSourceNote = 36;
      a.numKeys = 32; // a 32-note pedalboard
      m.keyboards[1].primaryDivisionHint = 0;
      m.keyActions.push_back(a);
      mp::CouplerMatrix flow;
      flow.reset(m);
      MP_CHECK(reaches(flow.expand(1, 60, 1.0f, {}), 2, 60),
               "a key inside the window carries");
      MP_CHECK(flow.expand(1, 90, 1.0f, {}).empty(),
               "and a key past the end of a 32-note pedalboard sounds nothing, "
               "which is what a pedalboard that short does");
    }

    // --- a cycle must not hang the audio thread ---------------------------
    {
      auto m = organ();
      mp::KeyAction there, back;
      there.sourceKeyboard = 2;
      there.destIsKeyboard = true;
      there.destKeyboard = 3;
      back.sourceKeyboard = 3;
      back.destIsKeyboard = true;
      back.destKeyboard = 2;
      m.keyActions.push_back(there);
      m.keyActions.push_back(back);
      mp::CouplerMatrix flow;
      flow.reset(m);
      const auto out = flow.expand(2, 60, 1.0f, {});
      MP_CHECK(reaches(out, 2, 60) && reaches(out, 3, 60),
               "a mutual coupling sounds both divisions once");
      MP_CHECK(out.size() == 2, "and does not sound either of them twice");
    }

    // --- an internal hub keyboard inherits its division -------------------
    // The shape a full-size organ actually uses: the manual feeds an internal
    // keyboard unison, every coupler leaves from there, and that keyboard
    // names no division of its own.
    {
      auto m = organ();
      mp::Keyboard hub;
      hub.keyboardId = 9;
      hub.accessibleForInput = false;
      m.keyboards[9] = hub;

      mp::KeyAction unison;
      unison.sourceKeyboard = 2;
      unison.destIsKeyboard = true;
      unison.destKeyboard = 9;
      m.keyActions.push_back(unison);
      m.keyboards[2].primaryDivisionHint = 2;
      m.keyActions.push_back(edge(9, 3, 504)); // Swell to Great, off the hub

      mp::CouplerMatrix flow;
      flow.reset(m);
      MP_CHECK(flow.inputKeyboards().size() == 3,
               "the hub is not something a player plays on");
      const auto out = flow.expand(2, 60, 1.0f, {504});
      MP_CHECK(reaches(out, 2, 60) && reaches(out, 3, 60),
               "a coupler taken off the hub still sounds");
    }

    // --- an organ that declares nothing is never silent --------------------
    {
      auto m = organ();
      mp::CouplerMatrix flow;
      flow.reset(m);
      MP_CHECK(flow.usingFallback(), "no key flow declared");
      MP_CHECK(flow.expand(2, 60, 1.0f, {}).size() == 3,
               "so every division sounds - too much, but never nothing");
    }
  }
};
static CouplerGraphTest g_couplerGraph;

class DefaultKeyboardTest final : public mp::test::Test {
 public:
  DefaultKeyboardTest()
      : Test("functional.control.default-keyboard", Category::Functional) {}

  // The Nancy shape: pedal + two manuals, no compass declared anywhere, the
  // manual with more pipework enclosed, the smaller one open.
  static mp::OrganModel organ() {
    mp::OrganModel m;
    for (int d = 1; d <= 3; ++d) {
      mp::Division div;
      div.divisionId = d;
      div.name = d == 1 ? "Pedal" : (d == 2 ? "Great" : "Swell");
      m.divisions[d] = div;
    }
    for (int k = 1; k <= 3; ++k) {
      mp::Keyboard kb;
      kb.keyboardId = k;
      kb.assignmentCode = k;
      kb.primaryDivisionHint = k;
      kb.numKeys = 0; // undeclared: the Nancy shape
      m.keyboards[k] = kb;
    }
    auto rankWith = [&](mp::Id id, int pipes) {
      mp::Rank r;
      r.rankId = id;
      for (int i = 0; i < pipes; ++i) {
        mp::Pipe p;
        p.pipeId = id * 100 + i;
        r.pipes.push_back(p);
      }
      m.ranks[id] = r;
    };
    rankWith(1, 4);  // pedal: one small rank
    rankWith(2, 10); // great: the most open pipework
    rankWith(3, 40); // swell: more pipes, but enclosed
    auto stopOn = [&](mp::Id id, int div, mp::Id rank) {
      mp::Stop s;
      s.stopId = id;
      s.divisionId = div;
      mp::StopRankEntry e;
      e.rankId = rank;
      s.ranks.push_back(e);
      m.stops[id] = s;
    };
    stopOn(1, 1, 1);
    stopOn(2, 2, 2);
    stopOn(3, 3, 3);
    // One swell pipe in a box marks the whole division enclosed.
    m.pipeEnclosure[300] = 7;
    mp::Enclosure enc;
    enc.enclosureId = 7;
    m.enclosures[7] = enc;
    return m;
  }

  void run() override {
    {
      auto m = organ();
      mp::CouplerMatrix flow;
      flow.reset(m);
      MP_CHECK(mp::defaultKeyboard(m, flow) == 2,
               "the unenclosed Great wins over a larger enclosed Swell and "
               "the pedal when no compass is declared");
      MP_CHECK(!mp::hasDrawnManuals(m), "no KeyImageSets means backdrop manuals");
    }
    {
      // A declared compass keeps the old answer: widest wins.
      auto m = organ();
      m.keyboards[1].numKeys = 32;
      m.keyboards[2].numKeys = 61;
      m.keyboards[3].numKeys = 61;
      mp::CouplerMatrix flow;
      flow.reset(m);
      MP_CHECK(mp::defaultKeyboard(m, flow) == 2,
               "widest compass still wins when the organ declares one");
    }
    {
      // Nothing playable anywhere: the first manual, never the pedal.
      mp::OrganModel m;
      mp::Division d;
      d.divisionId = 1;
      m.divisions[1] = d;
      for (int k = 1; k <= 2; ++k) {
        mp::Keyboard kb;
        kb.keyboardId = k;
        kb.assignmentCode = k;
        kb.primaryDivisionHint = 1;
        m.keyboards[k] = kb;
      }
      mp::CouplerMatrix flow;
      flow.reset(m);
      MP_CHECK(mp::defaultKeyboard(m, flow) == 2,
               "with nothing to score, fall back to the first manual");
    }
    {
      auto m = organ();
      m.keyboards[2].keyImageSetId = 9;
      MP_CHECK(mp::hasDrawnManuals(m), "one KeyImageSet means drawn manuals");
    }
  }
};
static DefaultKeyboardTest g_defaultKeyboard;

// Console LCD panels. Three things can go wrong here and only one of them is
// cosmetic: a high byte truncates the message, an un-padded short value leaves
// the tail of the previous one on the glass, and re-sending unchanged text
// floods a 31250-baud wire.
class LcdPanelTest final : public mp::test::Test {
public:
  LcdPanelTest() : Test("functional.midi.lcd-panels", Category::Functional) {}

  // A prefix of other hardware: one message per line.
  static mp::LcdPanels twoLine() {
    mp::LcdPanels p;
    p.setHeader({0x41});
    mp::LcdPanel panel;
    panel.hardwareId = 3;
    panel.lineWidth = 16;
    panel.lines.push_back({mp::LcdField::OrganName, ""});
    panel.lines.push_back({mp::LcdField::Temperament, "Temp: "});
    p.addPanel(panel);
    return p;
  }

  void run() override {
    // --- seven-bit safety -------------------------------------------------
    // The whole point. Sysex ends at the first byte with the high bit set, so
    // an accented organ name would cut the message off mid-word and leave the
    // rest of it to be read as live MIDI.
    {
      const std::string folded =
          mp::LcdPanels::toDisplayAscii("Kraków Müller Dvořák");
      MP_CHECK(folded == "Krakow Mueller Dvorak",
               "accents fold to ASCII: got '" + folded + "'");
      for (char c : folded)
        MP_CHECK(static_cast<unsigned char>(c) < 0x80, "no high bytes survive");
    }

    // The rest of Europe's letters, and the signs a title is typeset with.
    {
      const auto shown = [](const char* name) { return mp::LcdPanels::toDisplayAscii(name); };
      MP_CHECK(shown("Sacr\xC3\xA9-C\xC5\x93ur, \xC4\xB2mker, \xC5\x9Ei\xC5\x9Fli, R\xC4\xABga") ==
                   "Sacre-Coeur, IJmker, Sisli, Riga",
               "every European letter folds: " + shown("Sacr\xC3\xA9-C\xC5\x93ur, \xC4\xB2mker, \xC5\x9Ei\xC5\x9Fli, R\xC4\xABga"));
      MP_CHECK(shown("St. Anne\xE2\x80\x99s \xE2\x80\x93 \xE2\x80\x9CSwell\xE2\x80\x9D\xC2\xA0II\xE2\x80\xA6") ==
                   "St. Anne's - \"Swell\" II...",
               "quotes, dashes and spaces fold");
      MP_CHECK(shown("Nasard 2\xE2\x85\x94, \xC2\xBD") == "Nasard 2 2/3, 1/2", "and fractions");
      MP_CHECK(shown("Ste\xCC\x81phane") == "Stephane", "an accent written after its letter leaves the letter");
    }

    // A name we have no folding for must still not break the stream.
    {
      const std::string cjk = mp::LcdPanels::toDisplayAscii("音");
      MP_CHECK(cjk == "?", "unfoldable becomes a placeholder, not a high byte");
    }

    // --- padding and truncation ------------------------------------------
    // A panel does not blank what it is not sent. "Valotti" replacing
    // "Werckmeister III" must overwrite the leftovers.
    {
      mp::LcdState s;
      s.temperament = "Valotti";
      const std::string line = mp::LcdPanels::renderLine(
          {mp::LcdField::Temperament, "Temp: "}, s, 16);
      MP_CHECK(line == "Temp: Valotti   ",
               "short value pads to width: '" + line + "'");

      s.temperament = "Werckmeister III";
      const std::string cut = mp::LcdPanels::renderLine(
          {mp::LcdField::Temperament, "Temp: "}, s, 16);
      MP_CHECK(cut.size() == 16 && cut == "Temp: Werckmeist",
               "long value truncates to width: '" + cut + "'");
    }

    // Transpose is the one field where the sign carries the meaning.
    {
      mp::LcdState s;
      s.transpose = 2;
      MP_CHECK(mp::LcdPanels::renderLine({mp::LcdField::Transpose, ""}, s, 4) ==
                   "+2  ", "up shows a plus");
      s.transpose = -3;
      MP_CHECK(mp::LcdPanels::renderLine({mp::LcdField::Transpose, ""}, s, 4) ==
                   "-3  ", "down shows a minus");
      s.transpose = 0;
      MP_CHECK(mp::LcdPanels::renderLine({mp::LcdField::Transpose, ""}, s, 4) ==
                   "0   ", "at pitch shows a bare zero");
    }

    // --- message framing --------------------------------------------------
    {
      auto p = twoLine();
      mp::LcdState s;
      s.organName = "Melcer";
      s.temperament = "Valotti";
      auto msgs = p.update(s);
      MP_CHECK(msgs.size() == 2, "both lines go out on the first update");

      const auto& m = msgs[0];
      MP_CHECK(m.front() == 0xF0 && m.back() == 0xF7, "framed F0..F7");
      MP_CHECK(m.size() == 1 + 1 + 1 + 1 + 16 + 1,
               "header, hardware id, line index, 16 chars");
      MP_CHECK(m[1] == 0x41, "the configured prefix follows F0");
      MP_CHECK(m[2] == 3, "hardware id addresses the panel");
      MP_CHECK(m[3] == 0 && msgs[1][3] == 1, "lines are numbered in order");
      for (size_t i = 1; i + 1 < m.size(); ++i)
        MP_CHECK(m[i] < 0x80, "every payload byte is seven-bit");
    }

    // --- the Hauptwerk LCD message -----------------------------------------
    // The default prefix. Byte for byte what Hauptwerk sent to display 0 with
    // St Anne's, Moseley loaded (captured 2026-12-11): F0 7D 01, the id low
    // byte first, colour 1 white, two lines of 16, F7.
    {
      mp::LcdPanels p;
      MP_CHECK(p.hauptwerkFrame(), "the default prefix is the Hauptwerk message");
      mp::LcdPanel panel;
      panel.hardwareId = 0;
      panel.lineWidth = 16;
      panel.lines.push_back({mp::LcdField::OrganName, ""});
      panel.lines.push_back({mp::LcdField::Literal, "Step 000 Cue 000"});
      p.addPanel(panel);
      mp::LcdState s;
      s.organName = "StAnnesMoseley";
      const auto msgs = p.update(s);
      const std::vector<uint8_t> captured{
          0xF0, 0x7D, 0x01, 0x00, 0x00, 0x01, 0x53, 0x74, 0x41, 0x6E, 0x6E, 0x65, 0x73,
          0x4D, 0x6F, 0x73, 0x65, 0x6C, 0x65, 0x79, 0x20, 0x20, 0x53, 0x74, 0x65, 0x70,
          0x20, 0x30, 0x30, 0x30, 0x20, 0x43, 0x75, 0x65, 0x20, 0x30, 0x30, 0x30, 0xF7};
      MP_CHECK(msgs.size() == 1 && msgs[0] == captured, "one message per panel, the same bytes as Hauptwerk");
      MP_CHECK(p.update(s).empty(), "an unchanged panel sends nothing");

      mp::LcdPanels q;
      panel.hardwareId = 130;
      panel.colour = 3;
      q.addPanel(panel);
      const auto m = q.update(s);
      MP_CHECK(m.size() == 1 && m[0][3] == 2 && m[0][4] == 1 && m[0][5] == 3,
               "display 130 goes out as 02 01, low byte first, then the colour");
    }

    // --- only what changed ------------------------------------------------
    // The reason update() caches: a full 16-character refresh is ~6 ms of wire
    // time, and re-sending a steady temperament every block would fill it.
    {
      auto p = twoLine();
      mp::LcdState s;
      s.organName = "Melcer";
      s.temperament = "Valotti";
      MP_CHECK(p.update(s).size() == 2, "first update sends everything");
      MP_CHECK(p.update(s).empty(), "an unchanged state sends nothing");

      s.temperament = "Kirnberger III";
      auto moved = p.update(s);
      MP_CHECK(moved.size() == 1 && moved[0][3] == 1,
               "only the line that moved is re-sent");

      // Fields the panel does not show must not cause traffic either.
      s.stopsDrawn = 12;
      MP_CHECK(p.update(s).empty(), "an unshown field sends nothing");

      MP_CHECK(p.refreshAll(s).size() == 2,
               "refreshAll re-sends regardless, for a console plugged in late");
    }

    // --- the step readout the crescendo line needs ------------------------
    // A crossing and a position are different things, and the bank is built
    // around crossings. stepAt must answer the position question without
    // disturbing any of that.
    {
      mp::OrganModel m;
      auto add = [&](mp::Id ctrl, int value, mp::Id sw, bool up, bool down) {
        mp::ContinuousControlStageSwitch row;
        row.controlId = ctrl;
        row.value = value;
        row.controlledSwitchId = sw;
        row.engageWhenIncreasing = up;
        row.engageWhenDecreasing = down;
        row.disengageWhenIncreasing = up;
        row.disengageWhenDecreasing = down;
        m.controlStageSwitches.push_back(row);
      };
      // A five-step crescendo on 51. All four flags, which is how a real one
      // is written — Cracow's 55 rows every one of them — because the step you
      // land on has to be the same whichever way the shoe was travelling.
      for (int i = 0; i < 5; ++i) add(51, 20 * (i + 1), 900 + i, true, true);
      // ... and a blower on 60, which is two rows and must not be mistaken for
      // a crescendo. Its second row acts on the way DOWN only: the hysteresis
      // case, where one switch has a start threshold and a lower stop one.
      add(60, 120, 800, true, false);
      add(60, 126, 800, false, true);

      mp::StageSwitchBank bank;
      bank.reset(m);
      std::vector<mp::StageSwitchBank::Change> out;

      MP_CHECK(bank.crescendoControl() == 51,
               "the control with the most steps is the crescendo");
      MP_CHECK(bank.stepMax(51) == 5, "five engaging rows, five steps");
      MP_CHECK(bank.stepMax(60) == 1,
               "a down-going row is not counted as a step");

      // The case that made this a readout of engaged state rather than of the
      // control's value: a control sitting at 127 having crossed nothing is on
      // no step at all. Cracow loads exactly like this, and counting
      // thresholds reported step 49 of an organ with no stops drawn.
      MP_CHECK(bank.currentStep(51) == 0, "nothing crossed is step 0");

      bank.moveControl(51, 0, 45, out);
      MP_CHECK(bank.currentStep(51) == 2, "two thresholds crossed is step 2");
      out.clear();
      bank.moveControl(51, 45, 127, out);
      MP_CHECK(bank.currentStep(51) == 5, "a fully swept shoe is the last step");
      out.clear();
      bank.moveControl(51, 127, 0, out);
      MP_CHECK(bank.currentStep(51) == 1,
               "sweeping back down lands on the lowest step, not on none");
      MP_CHECK(bank.currentStep(999) == 0, "a control with no rows reads 0");
    }

    // --- a header we cannot validate is still validated for legality ------
    {
      mp::LcdPanels p;
      MP_CHECK(!p.setHeader({0x41, 0x90}), "a high byte is refused");
      MP_CHECK(!p.setHeader({}), "an empty header is refused");
      MP_CHECK(p.setHeader({0x41, 0x10, 0x00}), "a legal vendor prefix takes");
      MP_CHECK(p.header().size() == 3, "and is kept");
    }
  }
};
static LcdPanelTest g_lcdPanels;

// The bass and melody couplers left out of the player's pistons, as on
// consoles where they belong to the hands (GrandOrgue #2487; asked of
// Hauptwerk too): with the option on, a general neither stores nor recalls
// them, and a general cancel still pushes them in. Off, they are
// registration like any coupler.
class PistonsLeaveBassTest final : public mp::test::Test {
public:
  PistonsLeaveBassTest() : Test("functional.control.pistons-leave-bass-coupler", Category::Functional) {}
  void run() override {
    using PC = mp::PlayerCombinations;
    mp::OrganModel m = PlayerCombinationsTest::organ();
    mp::Switch bass;
    bass.switchId = 310;
    bass.name = "Bass coupler";
    m.switches[310] = bass;
    mp::KeyAction a;
    a.sourceKeyboard = 2;
    a.destKeyboard = 1;
    a.conditionSwitchId = 310;
    a.actionType = 2;  // the lowest key held
    m.keyActions.push_back(a);

    const auto elements = PC::collect(m, nullptr);
    PC pc;
    pc.reset(elements, PC::divisionsOf(m, elements));
    bool flagged = false, plainFlagged = false;
    for (const auto& e : pc.elements()) {
      if (e.id == 310) flagged = e.bassOrMelody;
      if (e.id == 300) plainFlagged = e.bassOrMelody;
    }
    MP_CHECK(flagged && !plainFlagged, "the bass coupler is known as one; Pedal to Great is not");

    std::unordered_set<mp::Id> drawn{310, 300};
    const PC::Reader reader = [&](const PC::Element& e) { return drawn.count(e.id) != 0; };
    std::vector<PC::Change> out;

    // Off: stored and recalled like any coupler.
    MP_CHECK(pc.captureGeneral(1, reader), "general 1 stored");
    pc.recallGeneral(1, out);
    MP_CHECK(PlayerCombinationsTest::has(out, PC::ElementKind::Switch, 310, true), "off: recalled");

    // On: left alone by store and recall, still cancelled.
    pc.setLeaveBassAndMelody(true);
    MP_CHECK(pc.captureGeneral(2, reader), "general 2 stored");
    out.clear();
    pc.recallGeneral(2, out);
    bool touched = false;
    for (const auto& c : out) touched = touched || c.id == 310;
    MP_CHECK(!touched, "on: the bass coupler is not recalled");
    MP_CHECK(PlayerCombinationsTest::has(out, PC::ElementKind::Switch, 300, true), "and Pedal to Great is");
    out.clear();
    pc.recallGeneral(1, out);
    touched = false;
    for (const auto& c : out) touched = touched || c.id == 310;
    MP_CHECK(!touched, "on: not recalled from a general stored before either");
    out.clear();
    pc.generalCancel(out);
    MP_CHECK(PlayerCombinationsTest::has(out, PC::ElementKind::Switch, 310, false), "the cancel still pushes it in");

    // What general 2 stored for it: nothing drawn, so turning the option off
    // again recalls it pushed in.
    pc.setLeaveBassAndMelody(false);
    out.clear();
    pc.recallGeneral(2, out);
    MP_CHECK(PlayerCombinationsTest::has(out, PC::ElementKind::Switch, 310, false),
             "a general stored while it was left holds it pushed in");
  }
};
static PistonsLeaveBassTest g_pistonsLeaveBass;

// Bass and melody couplers (action types 2 and 3): of the keys held on a
// manual, only the lowest passes a bass coupler and only the highest a melody
// coupler. Augustine's sets offer both ("I+II_Mel").
class ExtremeCouplersTest final : public mp::test::Test {
public:
  ExtremeCouplersTest() : Test("functional.control.bass-melody-couplers", Category::Functional) {}
  void run() override {
    auto m = CouplerGraphTest::organ();
    auto melody = CouplerGraphTest::edge(2, 3, /*condition*/ 600);
    melody.actionType = 3;
    auto bass = CouplerGraphTest::edge(2, 1, /*condition*/ 601);
    bass.actionType = 2;
    m.keyActions.push_back(melody);
    m.keyActions.push_back(bass);
    mp::CouplerMatrix flow;
    flow.reset(m);
    MP_CHECK(flow.hasExtremeActions(), "the organ is known to have them");

    const std::unordered_set<mp::Id> drawn{600, 601};
    mp::KeyFlowScratch scratch;
    auto reached = [&](int extreme) {
      std::vector<mp::ExpandedNote> out;
      flow.expandInto(2, 60, 1.0f, drawn, scratch, out, extreme);
      return out;
    };
    using M = mp::CouplerMatrix;
    auto middle = reached(0);
    MP_CHECK(middle.size() == 1 && CouplerGraphTest::reaches(middle, 2, 60),
             "a key in the middle of a chord plays its own division only");
    auto top = reached(M::kHighestHeld);
    MP_CHECK(CouplerGraphTest::reaches(top, 3, 60) && !CouplerGraphTest::reaches(top, 1, 60),
             "the highest key passes the melody coupler, not the bass coupler");
    auto bottom = reached(M::kLowestHeld);
    MP_CHECK(CouplerGraphTest::reaches(bottom, 1, 60) && !CouplerGraphTest::reaches(bottom, 3, 60),
             "the lowest key passes the bass coupler, not the melody coupler");
    auto alone = reached(M::kLowestHeld | M::kHighestHeld);
    MP_CHECK(CouplerGraphTest::reaches(alone, 1, 60) && CouplerGraphTest::reaches(alone, 3, 60),
             "a key held alone is both");
    std::vector<mp::ExpandedNote> undrawn;
    flow.expandInto(2, 60, 1.0f, {}, scratch, undrawn, M::kHighestHeld);
    MP_CHECK(undrawn.size() == 1, "and neither coupler acts while it is not drawn");

    mp::CouplerMatrix plain;
    plain.reset(CouplerGraphTest::organ());
    MP_CHECK(!plain.hasExtremeActions(), "an organ without them is not charged for them");
  }
};
static ExtremeCouplersTest g_extremeCouplers;

class ProgramExtremeCouplersTest final : public mp::test::Test {
public:
  ProgramExtremeCouplersTest()
      : Test("functional.control.program-bass-melody-couplers", Category::Functional) {}
  void run() override {
    auto m = CouplerGraphTest::organ();
    m.keyActions.push_back(CouplerGraphTest::edge(2, 1, /*condition*/ 500));  // Great to Pedal, not drawn
    mp::CouplerMatrix flow;
    flow.reset(m);
    MP_CHECK(!flow.hasExtremeActions(), "the organ itself has none");
    using M = mp::CouplerMatrix;
    // Bass Pedal to Great, and Melody Swell to Great.
    flow.setProgramCouplers({{700, 2, 1, 0, M::kLowestHeld}, {701, 2, 3, 0, M::kHighestHeld}});
    MP_CHECK(flow.hasExtremeActions(), "the program's bass and melody couplers need the held keys");

    const std::unordered_set<mp::Id> drawn{700, 701};
    mp::KeyFlowScratch scratch;
    auto reached = [&](int extreme, const std::unordered_set<mp::Id>& engaged) {
      std::vector<mp::ExpandedNote> out;
      flow.expandInto(2, 60, 1.0f, engaged, scratch, out, extreme);
      return out;
    };
    auto middle = reached(0, drawn);
    MP_CHECK(middle.size() == 1 && CouplerGraphTest::reaches(middle, 2, 60),
             "a key in the middle of a chord plays the Great only");
    auto bottom = reached(M::kLowestHeld, drawn);
    MP_CHECK(CouplerGraphTest::reaches(bottom, 1, 60) && !CouplerGraphTest::reaches(bottom, 3, 60),
             "the lowest key sounds the Pedal, and not the Swell");
    auto top = reached(M::kHighestHeld, drawn);
    MP_CHECK(CouplerGraphTest::reaches(top, 3, 60) && !CouplerGraphTest::reaches(top, 1, 60),
             "the highest key sounds the Swell, and not the Pedal");
    auto alone = reached(M::kLowestHeld | M::kHighestHeld, drawn);
    MP_CHECK(CouplerGraphTest::reaches(alone, 1, 60) && CouplerGraphTest::reaches(alone, 3, 60),
             "a key held alone is both");
    MP_CHECK(reached(M::kLowestHeld | M::kHighestHeld, {}).size() == 1,
             "neither acts while it is not drawn");

    flow.setProgramCouplers({{702, 2, 3, 0, 0}});
    MP_CHECK(!flow.hasExtremeActions(), "plain program couplers alone are not charged for the held keys");
  }
};
static ProgramExtremeCouplersTest g_programExtremeCouplers;
