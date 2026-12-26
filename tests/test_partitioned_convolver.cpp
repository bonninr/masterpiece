// The reverb's engine against the sum it stands for, in blocks of every size,
// and the reverb over it: a room comes in, plays exactly, and gives way.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO
#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "../src/mp_audio/Convolver.h"
#include "../src/mp_audio/PartitionedConvolver.h"

namespace {
using mp::test::Category;
using Path = mp::PartitionedConvolver::Path;

std::vector<Path> rooms(int count, int length, unsigned seed) {
  std::mt19937 rnd(seed);
  std::normal_distribution<float> g;
  std::vector<Path> out;
  for (int k = 0; k < count; ++k) {
    Path p;
    p.in = count > 2 ? k / 2 : k % 2;
    p.out = k % 2;
    p.taps.resize(static_cast<size_t>(std::max(1, length - 37 * k)));
    for (auto& t : p.taps) t = 0.01f * g(rnd);
    out.push_back(std::move(p));
  }
  return out;
}

double exactly(const std::vector<Path>& paths, const std::vector<float>* in, int out, int at) {
  double sum = 0.0;
  for (const auto& p : paths)
    if (p.out == out)
      for (int k = 0; k <= std::min(at, static_cast<int>(p.taps.size()) - 1); ++k)
        sum += static_cast<double>(p.taps[static_cast<size_t>(k)]) * in[p.in][static_cast<size_t>(at - k)];
  return sum;
}
}  // namespace

class PartitionedConvolverTest final : public mp::test::Test {
public:
  PartitionedConvolverTest() : Test("functional.dsp.partitioned-convolver", Category::Functional) {}
  void run() override {
    std::mt19937 rnd(5);
    std::normal_distribution<float> g;
    constexpr int kFrames = 14000;
    for (const int length : {1, 200, 256, 257, 4096, 4097, 9001, 20000})
      for (const int block : {0, 64, 256, 700}) {  // 0: a size of its own for every block
        const auto paths = rooms(4, length, 9);
        std::vector<float> in[2], out[2];
        for (auto& v : in) {
          v.resize(kFrames);
          for (auto& x : v) x = g(rnd);
        }
        mp::PartitionedConvolver room(paths);
        if (block == 64) {  // used, then emptied
          std::vector<float> a(3000, 1.0f), b(3000, 1.0f);
          room.process(a.data(), b.data(), 3000);
          room.reset();
        }
        for (int c = 0; c < 2; ++c) out[c] = in[c];
        for (int at = 0; at < kFrames;) {
          const int n = std::min(kFrames - at, block > 0 ? block : static_cast<int>(1 + rnd() % 600));
          room.process(out[0].data() + at, out[1].data() + at, n);
          at += n;
        }
        double worst = 0.0;
        for (int c = 0; c < 2; ++c)
          for (int i = 0; i < kFrames; i += 61)
            worst = std::max(worst, std::abs(exactly(paths, in, c, i) - out[c][static_cast<size_t>(i)]));
        MP_CHECK(worst < 1.0e-4, "a room of " + std::to_string(length) + " frames in blocks of " +
                                     std::to_string(block) + ": off by " + std::to_string(worst));
      }
  }
};
static PartitionedConvolverTest g_partitionedConvolver;

// A room gives the same sound to the bit wherever in its partitions a note
// begins: after silence it starts afresh, as an offline take does.
class RoomRestTest final : public mp::test::Test {
public:
  RoomRestTest() : Test("functional.dsp.room-rest", Category::Functional) {}
  void run() override {
    const auto paths = rooms(2, 20000, 5);
    constexpr int kBlocks = 300;
    // A burst after `idle` blocks of silence and, when asked, a burst before
    // them: what the room makes of the second.
    const auto take = [&](int idle, bool before) {
      mp::PartitionedConvolver room(paths);
      std::vector<float> l(256), r(256), out;
      const auto blocks = [&](int count, bool sound, bool keep) {
        for (int b = 0; b < count; ++b) {
          for (int i = 0; i < 256; ++i) {
            const float x = sound && b < 20 ? std::sin(0.07f * static_cast<float>(b * 256 + i)) : 0.0f;
            l[static_cast<size_t>(i)] = x;
            r[static_cast<size_t>(i)] = -0.5f * x;
          }
          room.process(l.data(), r.data(), 256);
          if (!keep) continue;
          out.insert(out.end(), l.begin(), l.end());
          out.insert(out.end(), r.begin(), r.end());
        }
      };
      if (before) blocks(23, true, false);
      blocks(idle, false, false);
      blocks(kBlocks, true, true);
      return out;
    };
    const auto first = take(0, false);
    float peak = 0.0f;
    for (const float x : first) peak = std::max(peak, std::fabs(x));
    MP_CHECK(peak > 0.1f, "the room sounds");
    for (const int idle : {1, 3, 100, 205}) MP_CHECK(take(idle, false) == first, "alike after " + std::to_string(idle) + " silent blocks");
    // 20,000 frames of room are over in 150 blocks.
    for (const int idle : {200, 203}) MP_CHECK(take(idle, true) == first, "and after another sound and " + std::to_string(idle));
    // Before its end nothing is cut short.
    const auto close = take(40, true);
    double rest = 0.0;
    for (size_t i = 0; i < 256; ++i) rest += std::fabs(static_cast<double>(close[i]) - first[i]);
    MP_CHECK(rest > 1.0e-6, "a tail still sounding sounds on");
  }
};
static RoomRestTest g_roomRest;

// Against the engine used before, on a room file: the same room, the same
// level, sample by sample, and the same again after a change of rate.
class RoomAsBeforeTest final : public mp::test::Test {
public:
  RoomAsBeforeTest() : Test("functional.dsp.room-as-before", Category::Functional) {}
  void run() override {
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-room-as-before");
    dir.deleteRecursively();
    dir.createDirectory();
    for (const int channels : {1, 2, 4}) {
      std::mt19937 rnd(static_cast<unsigned>(channels));
      std::normal_distribution<float> g;
      juce::AudioBuffer<float> ir(channels, 24000);
      ir.clear();
      for (int ch = 0; ch < channels; ++ch)
        for (int i = 300; i < ir.getNumSamples(); ++i)
          ir.setSample(ch, i, 0.2f * g(rnd) * std::exp(-static_cast<float>(i) / 4000.0f));
      const auto file = dir.getChildFile("room" + juce::String(channels) + ".wav");
      {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w(
            wav.createWriterFor(file.createOutputStream().release(), 48000.0, static_cast<unsigned>(channels), 32, {}, 0));
        w->writeFromAudioSampleBuffer(ir, 0, ir.getNumSamples());
      }
      for (const double rate : {48000.0, 44100.0}) {
        mp::Convolver now;
        now.prepare({96000.0, 256u, 2});
        MP_CHECK(now.loadImpulseResponse(file), "the room loads");
        now.prepare({rate, 256u, 2});
        now.setEnabled(true);
        now.setMix(1.0f);
        MP_CHECK(now.ready(), "prepared with its room, it is in place at once");
        // The engine before: one for each input. It cuts the room's silent
        // ends by level, so it is given the room at the level the reverb
        // sets: heard here from its first sounding tap.
        float gain = 0.0f;
        {
          mp::Convolver probe;
          probe.prepare({48000.0, 256u, 2});
          MP_CHECK(probe.loadImpulseResponse(file), "the room loads");
          probe.prepare({48000.0, 256u, 2});
          probe.setEnabled(true);
          probe.setMix(1.0f);
          juce::AudioBuffer<float> click(2, 256);
          click.clear();
          click.setSample(0, 0, 1.0f);
          probe.process(click);
          double heard = 0.0, own = 0.0;
          for (int i = 0; i < 200; ++i) {
            heard += static_cast<double>(click.getSample(0, i)) * ir.getSample(0, 300 + i);
            own += static_cast<double>(ir.getSample(0, 300 + i)) * ir.getSample(0, 300 + i);
          }
          gain = static_cast<float>(heard / own);
        }
        juce::dsp::Convolution before[2] = {juce::dsp::Convolution(juce::dsp::Convolution::NonUniform{256}),
                                            juce::dsp::Convolution(juce::dsp::Convolution::NonUniform{256})};
        for (int e = 0; e < (channels == 4 ? 2 : 1); ++e) {
          juce::AudioBuffer<float> pair(2, ir.getNumSamples());
          for (int c = 0; c < 2; ++c) pair.copyFrom(c, 0, ir, std::min(e * 2 + c, channels - 1), 0, ir.getNumSamples());
          pair.applyGain(gain);
          using C = juce::dsp::Convolution;
          before[e].prepare({rate, 256u, 2});
          before[e].loadImpulseResponse(std::move(pair), 48000.0, C::Stereo::yes, C::Trim::yes, C::Normalise::no);
          before[e].prepare({rate, 256u, 2});
          before[e].reset();
        }
        constexpr int kFrames = 256 * 150;
        juce::AudioBuffer<float> x(2, kFrames), a(2, kFrames), b(2, kFrames), r(2, 256);
        for (int c = 0; c < 2; ++c)
          for (int i = 0; i < kFrames; ++i) x.setSample(c, i, 0.1f * g(rnd));
        a.makeCopyOf(x);
        b.makeCopyOf(x);
        for (int at = 0; at < kFrames; at += 256) {
          juce::AudioBuffer<float> va(a.getArrayOfWritePointers(), 2, at, 256), vb(b.getArrayOfWritePointers(), 2, at, 256);
          now.process(va);
          if (channels == 4) {
            for (int c = 0; c < 2; ++c) r.copyFrom(c, 0, vb, 1, 0, 256);
            vb.copyFrom(1, 0, vb, 0, 0, 256);
          }
          juce::dsp::AudioBlock<float> one(vb), two(r);
          before[0].process(juce::dsp::ProcessContextReplacing<float>(one));
          if (channels != 4) continue;
          before[1].process(juce::dsp::ProcessContextReplacing<float>(two));
          for (int c = 0; c < 2; ++c) vb.addFrom(c, 0, r, c, 0, 256);
        }
        // The level between them, then what is left.
        double ab = 0.0, bb = 0.0, aa = 0.0, left = 0.0;
        const auto each = [&](auto fn) {
          for (int c = 0; c < 2; ++c)
            for (int i = 0; i < kFrames; ++i) fn(static_cast<double>(a.getSample(c, i)), static_cast<double>(b.getSample(c, i)));
        };
        each([&](double p, double q) { ab += p * q; bb += q * q; aa += p * p; });
        const double level = ab / bb;
        MP_CHECK(std::abs(level - 1.0) < 1.0e-4, "at the level before: " + std::to_string(level));
        each([&](double p, double q) { left += (p - level * q) * (p - level * q); });
        const double db = 10.0 * std::log10(left / aa + 1.0e-30);
        std::printf("    room-as-before: %d channels at %.0f: difference %.1f dB below the room\n", channels, rate, -db);
        MP_CHECK(db < -100.0, "the room as before, " + std::to_string(channels) + " channels at " +
                                  std::to_string(rate) + ": the difference is at " + std::to_string(db) + " dB");
      }
    }
    dir.deleteRecursively();
  }
};
static RoomAsBeforeTest g_roomAsBefore;

// A room chosen while the organ sounds comes in over the one before it
// without a step, and an offline render waits until it is in.
class RoomChangeTest final : public mp::test::Test {
public:
  RoomChangeTest() : Test("functional.dsp.room-change", Category::Functional) {}
  void run() override {
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-room-change");
    dir.deleteRecursively();
    dir.createDirectory();
    juce::File files[2] = {dir.getChildFile("a.wav"), dir.getChildFile("b.wav")};
    for (int f = 0; f < 2; ++f) {
      juce::AudioBuffer<float> ir(2, 9600);
      ir.clear();
      for (int c = 0; c < 2; ++c) ir.setSample(c, 0, f == 0 ? 0.5f : -0.5f);
      juce::WavAudioFormat wav;
      std::unique_ptr<juce::AudioFormatWriter> w(
          wav.createWriterFor(files[f].createOutputStream().release(), 48000.0, 2, 24, {}, 0));
      w->writeFromAudioSampleBuffer(ir, 0, ir.getNumSamples());
    }
    mp::Convolver room;
    room.prepare({48000.0, 256u, 2});
    room.setEnabled(true);
    room.setMix(1.0f);
    MP_CHECK(room.loadImpulseResponse(files[0]), "the first room loads");
    MP_CHECK(!room.ready(), "not in effect before a block has played");
    room.settleOffline(256, 5000);
    MP_CHECK(room.ready(), "an offline render waits for it");
    juce::AudioBuffer<float> x(2, 256);
    const auto play = [&] {
      for (int c = 0; c < 2; ++c) juce::FloatVectorOperations::fill(x.getWritePointer(c), 0.25f, 256);
      room.process(x);
    };
    play();
    const float first = x.getSample(0, 255);
    float last = first, step = 0.0f;
    // Three changes, one before the last has finished coming in.
    for (int change = 0; change < 3; ++change) {
      MP_CHECK(room.loadImpulseResponse(files[1 - change % 2]), "another room loads while it plays");
      for (int b = 0; b < (change == 1 ? 3 : 60); ++b) {
        play();
        for (int i = 0; i < 256; ++i) {
          step = std::max(step, std::abs(x.getSample(0, i) - last));
          last = x.getSample(0, i);
        }
      }
    }
    MP_CHECK(room.ready(), "the last one is in effect");
    MP_CHECK(std::abs(last + first) < 1.0e-4f, "and heard: " + std::to_string(last));
    MP_CHECK(step < 0.002f, "no step between rooms: " + std::to_string(step));
    dir.deleteRecursively();
  }
};
static RoomChangeTest g_roomChange;

class RoomCostTest final : public mp::test::Test {
public:
  RoomCostTest() : Test("perf.dsp.room", Category::Perf) {}
  void run() override {
    for (const int seconds : {3, 8}) {
      const auto paths = rooms(2, 48000 * seconds, 3);
      mp::PartitionedConvolver now(paths);
      juce::dsp::Convolution before{juce::dsp::Convolution::NonUniform{256}};
      juce::AudioBuffer<float> ir(2, 48000 * seconds);
      ir.clear();
      for (int c = 0; c < 2; ++c) ir.copyFrom(c, 0, paths[static_cast<size_t>(c)].taps.data(), static_cast<int>(paths[static_cast<size_t>(c)].taps.size()));
      using C = juce::dsp::Convolution;
      before.prepare({48000.0, 256u, 2});
      before.loadImpulseResponse(std::move(ir), 48000.0, C::Stereo::yes, C::Trim::no, C::Normalise::no);
      before.prepare({48000.0, 256u, 2});
      juce::AudioBuffer<float> x(2, 256);
      const auto timed = [&](auto fn) {
        std::vector<double> us;
        for (int b = 0; b < 800; ++b) {
          for (int c = 0; c < 2; ++c) juce::FloatVectorOperations::fill(x.getWritePointer(c), 0.01f, 256);
          const auto t0 = std::chrono::steady_clock::now();
          fn();
          us.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count());
        }
        std::sort(us.begin(), us.end());
        double sum = 0.0;
        for (const double u : us) sum += u;
        return std::make_pair(sum / static_cast<double>(us.size()), us[us.size() * 99 / 100]);
      };
      const auto was = timed([&] {
        juce::dsp::AudioBlock<float> block(x);
        before.process(juce::dsp::ProcessContextReplacing<float>(block));
      });
      const auto is = timed([&] { now.process(x.getWritePointer(0), x.getWritePointer(1), 256); });
      std::printf("    room: %d s, a block of 256: before %.0f us (worst 1%% %.0f), now %.0f us (%.0f), %.1fx\n", seconds,
                  was.first, was.second, is.first, is.second, was.first / is.first);
      MP_CHECK(is.first < was.first, "the new engine takes less time");
    }
  }
};
static RoomCostTest g_roomCost;
#endif
