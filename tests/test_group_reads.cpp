// A sample coded in groups is decoded as far as an audio block plays it
// (#1676): the same values as its whole blocks give, the same sound as a
// plain sample, and what a chord of a full registration costs.
#include "MpTest.h"

#include "../src/mp_sampler/SplitRice.h"
#include "../src/mp_sampler/VoiceEngine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {
using mp::test::Category;
using Clock = std::chrono::steady_clock;

int32_t toneAt(int f, int c, double step, uint32_t& state, double peak) {
  state = state * 1664525u + 1013904223u;
  const double noise = (static_cast<double>(state >> 8) / 16777216.0 - 0.5) * 0.002;
  const double x = step * f + 0.4 * c;
  return static_cast<int32_t>(std::lround((0.5 * std::sin(x) + 0.2 * std::sin(2.0 * x) + noise) * peak));
}

mp::SampleBuffer tone(int frames, double hz, double rate, uint32_t seed, bool wide) {
  mp::SampleBuffer b;
  b.numChannels = 2;
  b.sampleRate = rate;
  b.numFrames = frames;
  const size_t n = static_cast<size_t>(frames) * 2;
  if (wide) b.pcm24.resize(n);
  else b.pcm16.resize(n);
  b.pcmScale = wide ? 1.0f / 8388607.0f : 1.0f / 32767.0f;
  const double step = 2.0 * 3.141592653589793 * hz / rate;
  for (size_t i = 0; i < n; ++i) {
    const int32_t v = toneAt(static_cast<int>(i / 2), static_cast<int>(i % 2), step, seed, wide ? 8388607.0 : 32767.0);
    if (wide) {
      b.pcm24[i].b[0] = static_cast<unsigned char>(v & 0xFF);
      b.pcm24[i].b[1] = static_cast<unsigned char>((v >> 8) & 0xFF);
      b.pcm24[i].b[2] = static_cast<unsigned char>((v >> 16) & 0xFF);
    } else {
      b.pcm16[i] = static_cast<int16_t>(v);
    }
  }
  return b;
}

class GroupDecodeTest final : public mp::test::Test {
public:
  GroupDecodeTest() : Test("functional.codec.split-rice-groups", Category::Functional) {}
  void run() override {
    for (const int bits : {16, 24}) {
      const int frames = 3 * 4096 + 700;
      std::vector<int32_t> in(static_cast<size_t>(frames) * 2);
      uint32_t seed = 7;
      for (size_t i = 0; i < in.size(); ++i)
        in[i] = toneAt(static_cast<int>(i / 2), static_cast<int>(i % 2), 0.03, seed, bits == 24 ? 8388607.0 : 32767.0);
      mp::SplitRiceStream s;
      MP_CHECK(mp::encodeSplitRice(in.data(), static_cast<uint64_t>(frames), 2, bits, s, nullptr,
                                   mp::SplitRiceLevel::UltraLight),
               "the sample codes");
      MP_CHECK(mp::splitRiceHasGroups(s), "an ultra light stereo sample has groups");
      mp::SplitRiceStream other;
      mp::encodeSplitRice(in.data(), static_cast<uint64_t>(frames), 2, bits, other, nullptr,
                          mp::SplitRiceLevel::Medium);
      MP_CHECK(!mp::splitRiceHasGroups(other), "a medium one has none");
      mp::SplitRiceScratch scratch;
      for (const bool vector : {true, false})
        for (const bool avx2 : {true, false})
          for (const auto form : {mp::valueFormFor(bits), mp::ValueForm::F32}) {
            mp::setSplitRiceVectorKernels(vector);
            mp::setSplitRiceAvx2Kernels(avx2);
            const size_t frameBytes = 2 * mp::valueBytes(form);
            std::vector<unsigned char> whole(4100 * frameBytes), part(4100 * frameBytes);
            bool same = true, ok = true;
            for (int count = 1; count <= 5; count += 2)
              for (const bool onward : {true, false}) {
                mp::SplitRiceGroupCursor cur;
                const int groups = (frames + 255) / 256;
                for (int k = 0; k < groups; ++k) {
                  const int g = onward ? k : groups - 1 - k;
                  const int inBlock = (g / 16 == 3 ? groups - 48 : 16) - g % 16;
                  const int take = std::min(count, inBlock);
                  int got = 0;
                  ok = ok && mp::decodeSplitRiceBlockInto(s, static_cast<size_t>(g / 16), form, whole.data(), scratch);
                  ok = ok && mp::decodeSplitRiceGroups(s, g, take, form, part.data(), scratch, cur, &got);
                  ok = ok && got == std::min(take * 256, frames - g * 256);
                  same = same && std::memcmp(part.data(), whole.data() + static_cast<size_t>(g % 16) * 256 * frameBytes,
                                             static_cast<size_t>(got) * frameBytes) == 0;
                  if (onward) k += take - 1;
                }
              }
            MP_CHECK(ok, std::to_string(bits) + " bits: every group decodes");
            MP_CHECK(same, std::to_string(bits) + " bits: groups give what the whole block gives");
          }
      mp::setSplitRiceVectorKernels(true);
      mp::setSplitRiceAvx2Kernels(true);
      mp::SplitRiceGroupCursor cur;
      std::vector<unsigned char> part(4100 * 8);
      int got = 0;
      MP_CHECK(!mp::decodeSplitRiceGroups(s, 15, 2, mp::valueFormFor(bits), part.data(), scratch, cur, &got),
               "groups of two blocks are refused");
    }
  }
};
static GroupDecodeTest g_groupDecode;

// Samples each played by pipes of their own, plain or coded.
struct Rank {
  std::vector<mp::SampleBuffer> attacks, releases;
  std::vector<mp::Pipe> pipes;
  mp::SampleProvider provider() {
    return [this](mp::Id id) -> const mp::SampleBuffer* {
      const auto i = static_cast<size_t>(id - 1);
      return i < attacks.size() ? &attacks[i] : i - attacks.size() < releases.size() ? &releases[i - attacks.size()] : nullptr;
    };
  }
  void makePipes() {
    for (size_t i = 0; i < attacks.size(); ++i) {
      mp::Pipe p;
      p.pipeId = static_cast<mp::Id>(i + 1);
      p.midiNote = 36 + static_cast<int>(i % 60);
      mp::PipeLayer l;
      l.layerId = static_cast<mp::Id>(i + 1);
      mp::AttackSample a;
      a.id = static_cast<mp::Id>(i + 1);
      a.sample.sampleId = static_cast<mp::Id>(i + 1);
      l.attacks.push_back(a);
      if (!releases.empty()) {
        mp::ReleaseSample r;
        r.id = static_cast<mp::Id>(i + 1);
        r.sample.sampleId = static_cast<mp::Id>(attacks.size() + i % releases.size() + 1);
        r.releaseCrossfadeMs = 12.0;
        r.phaseAlign = i % 2 == 0;
        l.releases.push_back(r);
      }
      p.layers.push_back(std::move(l));
      pipes.push_back(std::move(p));
    }
  }
};

class GroupReadsSoundTest final : public mp::test::Test {
public:
  GroupReadsSoundTest() : Test("functional.voice.group-reads", Category::Functional) {}
  static std::vector<float> play(Rank& rank, bool coded, bool groups, int block, uint64_t* decoded, bool tails = true) {
    mp::VoiceEngine eng;
    eng.setCodedWindows(coded);
    eng.prepare(48000.0, 64, 2, block);
    eng.setSampleProvider(rank.provider());
    eng.setReleasePhaseAlign(true);
    eng.setReleaseCutoff(3.0e-5f);
    eng.setGroupReads(groups, tails);
    const int n = static_cast<int>(rank.pipes.size());
    std::vector<float> out, l(static_cast<size_t>(block)), r(static_cast<size_t>(block));
    float* planes[2] = {l.data(), r.data()};
    const int blocks = 96000 / block;
    for (int k = 0; k < blocks; ++k) {
      for (int i = 0; i < n; ++i) {
        // Some let go in the attack, some in the loop.
        if (k * block / 64 == (i * 37) / 64 && (k == 0 || (k - 1) * block / 64 < (i * 37) / 64)) {
          mp::VoiceStart st;
          st.pipe = &rank.pipes[static_cast<size_t>(i)];
          st.layer = &rank.pipes[static_cast<size_t>(i)].layers[0];
          st.gain = 0.1f;
          st.ratio = i % 3 == 0 ? 1.0 : 0.7 + 0.11 * i;
          st.loopCrossfadeMs = i % 4 == 1 ? 20.0 : 0.0;
          st.startOffset = i % 5 == 2 ? block / 3 : 0;
          eng.startVoice(st, static_cast<uint64_t>(i + 1));
        }
        const int off = 6000 + i * 4000;
        if (off / block == k) eng.noteOff(static_cast<uint64_t>(i + 1), mp::NoteRelease{});
      }
      std::fill(l.begin(), l.end(), 0.0f);
      std::fill(r.begin(), r.end(), 0.0f);
      eng.render(planes, 2, block);
      out.insert(out.end(), l.begin(), l.end());
      out.insert(out.end(), r.begin(), r.end());
    }
    if (decoded != nullptr) *decoded = eng.blocksDecoded();
    return out;
  }
  void run() override {
    {
      mp::VoiceEngine eng;
      eng.setCodedWindows(true);
      eng.prepare(48000.0, 64, 2, 512);
      MP_CHECK(!eng.groupReads(), "one thread decodes whole blocks");
      eng.setRenderThreads(8, 32);
      MP_CHECK(!eng.groupReads(), "eight too");
      eng.setRenderThreads(mp::VoiceEngine::kGroupReadThreads, 32);
      MP_CHECK(eng.groupReads(), "from sixteen up they decode by groups");
      eng.setRenderThreads(4, 32);
      MP_CHECK(!eng.groupReads(), "and whole blocks again with fewer");
      eng.setGroupReads(true);
      eng.setRenderThreads(8, 32);
      MP_CHECK(eng.groupReads(), "chosen by hand, it stays");
    }
    for (const bool wide : {false, true}) {
      Rank plain, coded;
      for (int i = 0; i < 12; ++i) {
        auto b = tone(40000, 110.0 * (1 + i % 5), 48000.0, 11u + static_cast<uint32_t>(i), wide);
        if (i != 7) {
          b.loopStart = i == 3 ? 900 : 9000 + i * 900;
          b.loopEnd = b.loopStart + 7000 + i * 13;
        }
        auto t = tone(21000 + i * 100, 110.0 * (1 + i % 5), 48000.0, 91u + static_cast<uint32_t>(i), wide);
        plain.attacks.push_back(b);
        plain.releases.push_back(t);
        MP_CHECK(mp::codeSampleBuffer(b, mp::SplitRiceLevel::UltraLight), "codes");
        MP_CHECK(mp::codeSampleBuffer(t, mp::SplitRiceLevel::UltraLight), "codes");
        coded.attacks.push_back(std::move(b));
        coded.releases.push_back(std::move(t));
      }
      plain.makePipes();
      coded.makePipes();
      for (const int block : {64, 512, 2048}) {
        uint64_t whole = 0, groups = 0;
        const auto a = play(plain, false, false, block, nullptr);
        const auto b = play(coded, true, false, block, &whole);
        const auto c = play(coded, true, true, block, &groups);
        double ab = 0.0, ac = 0.0, level = 0.0;
        for (size_t i = 0; i < a.size(); ++i) {
          ab = std::max(ab, static_cast<double>(std::fabs(a[i] - b[i])));
          ac = std::max(ac, static_cast<double>(std::fabs(a[i] - c[i])));
          level = std::max(level, static_cast<double>(std::fabs(a[i])));
        }
        const std::string what = std::string(wide ? "24" : "16") + " bits, blocks of " + std::to_string(block);
#if defined(__aarch64__) || defined(__arm__) || defined(_M_ARM64)
        constexpr double kNear = 1e-6;
#else
        constexpr double kNear = 0.0;
#endif
        MP_CHECK(level > 0.05, what + ": it sounds");
        MP_CHECK(ab <= kNear, what + ": whole blocks play what plain samples play, " + std::to_string(ab));
        MP_CHECK(ac <= kNear, what + ": groups play what plain samples play, " + std::to_string(ac));
        {
          const auto d = play(coded, true, true, block, nullptr, false);
          double ad = 0.0;
          for (size_t i = 0; i < a.size(); ++i) ad = std::max(ad, static_cast<double>(std::fabs(a[i] - d[i])));
          MP_CHECK(ad <= kNear, what + ": and with the tails whole, " + std::to_string(ad));
        }
        MP_CHECK(groups < whole, what + ": fewer whole blocks decoded, " + std::to_string(groups) + " of " +
                                     std::to_string(whole));
      }
    }
  }
};
static GroupReadsSoundTest g_groupReadsSound;

// An adaptive sample is unpacked as far as each block plays, on every number
// of threads: a chord struck and let go before its loops unpacks no whole
// block, and sounds as the plain samples do. It took a block of 4,096 frames
// for each pipe below six threads, and the next chord of other pipes came too
// late.
class AdaptiveReadsTest final : public mp::test::Test {
public:
  AdaptiveReadsTest() : Test("functional.voice.adaptive-reads", Category::Functional) {}
  static std::vector<float> play(Rank& rank, bool coded, int threads, int block, uint64_t& whole) {
    mp::VoiceEngine eng;
    eng.setCodedWindows(coded);
    eng.prepare(48000.0, 128, 2, block);
    eng.setSampleProvider(rank.provider());
    eng.setReleasePhaseAlign(true);
    eng.setReleaseCutoff(3.0e-5f);
    eng.setRenderThreads(threads, 4);
    std::vector<float> out, l(static_cast<size_t>(block)), r(static_cast<size_t>(block));
    float* planes[2] = {l.data(), r.data()};
    const int letGo = 5000 / block, blocks = 24000 / block;
    for (int k = 0; k < blocks; ++k) {
      if (k == 0)
        for (size_t i = 0; i < rank.pipes.size(); ++i) {
          mp::VoiceStart st;
          st.pipe = &rank.pipes[i];
          st.layer = &rank.pipes[i].layers[0];
          st.gain = 0.05f;
          st.ratio = i % 3 == 0 ? 1.003 : 1.0;
          eng.startVoice(st, 1);
        }
      if (k == letGo) eng.noteOff(1, mp::NoteRelease{});
      std::fill(l.begin(), l.end(), 0.0f);
      std::fill(r.begin(), r.end(), 0.0f);
      eng.render(planes, 2, block);
      out.insert(out.end(), l.begin(), l.end());
      out.insert(out.end(), r.begin(), r.end());
    }
    whole = eng.blocksDecoded();
    return out;
  }
  void run() override {
    for (const bool wide : {false, true}) {
      Rank plain, coded;
      for (int i = 0; i < 32; ++i) {
        auto b = tone(30000, 65.0 * (1 + i % 9), 48000.0, 11u + static_cast<uint32_t>(i), wide);
        b.loopStart = 20000 + i * 11;
        b.loopEnd = b.loopStart + 6000;
        auto t = tone(18000 + i * 100, 65.0 * (1 + i % 9), 48000.0, 91u + static_cast<uint32_t>(i), wide);
        plain.attacks.push_back(b);
        plain.releases.push_back(t);
        MP_CHECK(mp::codeSampleBuffer(b, mp::SplitRiceLevel::Adaptive) && mp::codeSampleBuffer(t, mp::SplitRiceLevel::Adaptive), "packs");
        coded.attacks.push_back(std::move(b));
        coded.releases.push_back(std::move(t));
      }
      plain.makePipes();
      coded.makePipes();
      for (const int block : {128, 512})
        for (const int threads : {1, 2, 4, 6}) {
          uint64_t none = 0, whole = 0;
          const auto a = play(plain, false, threads, block, none);
          const auto b = play(coded, true, threads, block, whole);
          double off = 0.0, level = 0.0;
          for (size_t i = 0; i < a.size(); ++i) {
            off = std::max(off, static_cast<double>(std::fabs(a[i] - b[i])));
            level = std::max(level, static_cast<double>(std::fabs(a[i])));
          }
          const std::string what = std::string(wide ? "24" : "16") + " bits, blocks of " + std::to_string(block) + ", " +
                                   std::to_string(threads) + (threads == 1 ? " thread" : " threads");
#if defined(__aarch64__) || defined(__arm__) || defined(_M_ARM64)
          constexpr double kAlone = 1e-6;
#else
          constexpr double kAlone = 0.0;
#endif
          // The threads' shares add up in the order they end.
          MP_CHECK(level > 0.05, what + ": it sounds");
          MP_CHECK(off <= (threads == 1 ? kAlone : 1e-6), what + ": it plays what plain samples play, " + std::to_string(off));
          MP_CHECK(whole == 0, what + ": no whole block unpacked, " + std::to_string(whole));
        }
    }
  }
};
static AdaptiveReadsTest g_adaptiveReads;

// A chord of a full registration: 1,760 pipes struck in one audio block of
// 512 at 96 kHz over 4,000 sounding, every one a sample of its own, as on a
// large set. The audio thread's time to start them, the struck block's
// render, and the slowest of the twenty after it.
class StrikePerfTest final : public mp::test::Test {
public:
  StrikePerfTest() : Test("perf.voice.strike", Category::Perf) {}
  struct Result {
    double start, strike, after, steady, letGo;
  };
  static Result measure(Rank& rank, bool groups, bool tails, int threads) {
    constexpr int kBlock = 512, kStrike = 1760, kHeld = 4000;
    const int n = static_cast<int>(rank.pipes.size());
    std::vector<double> starts, strikes, afters, steadies, letGos;
    mp::VoiceEngine eng;
    eng.setCodedWindows(true);
    // Every sample is in memory: no voice streams, and 16,384 rings of two
    // seconds would ask the system for 25 GB.
    eng.setStreamRings(false);
    eng.prepare(96000.0, 16384, 2, kBlock);
    eng.setSampleProvider(rank.provider());
    eng.setBusCount(1);
    eng.setGroupReads(groups, tails);
    eng.setShareFrom(0.15);
    eng.setRenderThreads(threads, 32);
    std::vector<float> l(kBlock), r(kBlock);
    float* planes[2] = {l.data(), r.data()};
    float* const* bus[1] = {planes};
    const auto strike = [&](int from, int count, uint64_t note) {
      for (int i = 0; i < count; ++i) {
        const auto s = static_cast<size_t>((from + i) % n);
        mp::VoiceStart st;
        st.pipe = &rank.pipes[s];
        st.layer = &rank.pipes[s].layers[0];
        st.gain = 0.001f;
        eng.startVoice(st, note);
      }
    };
    const auto render = [&] {
      std::fill(l.begin(), l.end(), 0.0f);
      std::fill(r.begin(), r.end(), 0.0f);
      const auto t0 = Clock::now();
      eng.beginBlock(kBlock);
      eng.renderBuses(bus, 1, 2, kBlock, -1);
      const double us = std::chrono::duration<double, std::micro>(Clock::now() - t0).count();
      // The card's pace: the next block comes when its time is over.
      const auto next = t0 + std::chrono::microseconds(5333);
      std::this_thread::sleep_until(next);
      return us;
    };
    strike(0, kHeld, 1);
    for (int k = 0; k < 150; ++k) render();
    int from = kHeld;
    for (uint64_t chord = 0; chord < 12; ++chord) {
      eng.wakeForStarts(5333);
      const auto t0 = Clock::now();
      strike(from, kStrike, 100 + chord);
      starts.push_back(std::chrono::duration<double, std::micro>(Clock::now() - t0).count());
      from = (from + kStrike) % n;
      strikes.push_back(render());
      double worst = 0.0;
      for (int k = 0; k < 20; ++k) worst = std::max(worst, render());
      afters.push_back(worst);
      eng.noteOff(100 + chord, mp::NoteRelease{});
      letGos.push_back(render());
      for (int k = 0; k < 29; ++k) steadies.push_back(render());
    }
    const auto mid = [](std::vector<double>& v) {
      std::sort(v.begin(), v.end());
      return v[v.size() / 2];
    };
    return {mid(starts), mid(strikes), mid(afters), mid(steadies), mid(letGos)};
  }
  void run() override {
    const int cores = static_cast<int>(std::thread::hardware_concurrency());
    const char* want = std::getenv("MP_STRIKE_SAMPLES");
    const int samples = want != nullptr ? std::atoi(want) : 1000;
    Rank rank, plain;
    for (Rank* r : {&rank, &plain}) {
      r->attacks.resize(static_cast<size_t>(samples));
      r->releases.resize(static_cast<size_t>(samples));
    }
    std::vector<std::thread> makers;
    for (int t = 0; t < cores; ++t)
      makers.emplace_back([&, t] {
        for (int i = t; i < samples; i += cores) {
          auto a = tone(96000, 60.0 + i % 700, 96000.0, static_cast<uint32_t>(i) + 1u, true);
          a.loopStart = 30000 + (i * 97) % 20000;
          a.loopEnd = 95000;
          plain.attacks[static_cast<size_t>(i)] = a;
          mp::codeSampleBuffer(a, mp::SplitRiceLevel::UltraLight);
          auto r = tone(48000, 60.0 + i % 700, 96000.0, static_cast<uint32_t>(i) + 9001u, true);
          plain.releases[static_cast<size_t>(i)] = r;
          mp::codeSampleBuffer(r, mp::SplitRiceLevel::UltraLight);
          rank.attacks[static_cast<size_t>(i)] = std::move(a);
          rank.releases[static_cast<size_t>(i)] = std::move(r);
        }
      });
    for (auto& m : makers) m.join();
    rank.makePipes();
    plain.makePipes();
    for (const int threads : {8, 12, 16, 24}) {
      if (threads > cores) break;
      // The ways taken in turn, round after round, each starting a place
      // later, so a slow spell of the machine falls on all of them.
      struct Way {
        const char* name;
        bool plain, groups;
        bool tails;
        std::vector<Result> runs;
      };
      std::vector<Way> ways{{"whole blocks     ", false, false, false, {}}, {"by groups        ", false, true, true, {}},
                            {"attacks by groups", false, true, false, {}}, {"uncompressed     ", true, false, false, {}}};
      constexpr int kRounds = 7;
      for (int round = 0; round < kRounds; ++round)
        for (size_t k = 0; k < ways.size(); ++k) {
          Way& w = ways[(k + static_cast<size_t>(round)) % ways.size()];
          w.runs.push_back(measure(w.plain ? plain : rank, w.groups, w.tails, threads));
        }
      for (auto& w : ways) {
        const auto of = [&](double Result::*part) {
          std::vector<double> v;
          for (const auto& r : w.runs) v.push_back(r.*part);
          std::sort(v.begin(), v.end());
          char text[64];
          std::snprintf(text, sizeof text, "%5.0f (%5.0f-%5.0f)", v[v.size() / 2], v.front(), v.back());
          return std::string(text);
        };
        std::printf("        %2d threads, %s: struck block %s, slowest of the 20 after %s, let go %s, steady %s us\n", threads,
                    w.name, of(&Result::strike).c_str(), of(&Result::after).c_str(), of(&Result::letGo).c_str(), of(&Result::steady).c_str());
      }
    }
  }
};
static StrikePerfTest g_strikePerf;

}  // namespace
