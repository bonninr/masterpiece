// SPDX-License-Identifier: GPL-3.0-only
// Where a release starts, found four reads at a time and from a table of
// turns (ReleaseAlign.cpp), against the same search done one read and one
// cosine at a time, which it replaced: a chord let go looks for a start for
// every pipe in one block.
#include "MpTest.h"

#ifdef MP_TEST_HAS_SAMPLER
#include "../src/mp_core/FlatIdSet.h"
#include "../src/mp_sampler/ReleaseAlign.h"

#include <chrono>
#include <cstdio>
#include <random>
#include <unordered_set>

namespace {
using namespace mp;
using mp::test::Category;

template <class ReadAttack, class ReadRelease>
ReleaseAlignment alignOneByOne(const SampleBuffer& attack, ReadAttack&& readAttack,
                                         double attackPos, int64_t loopStart, int64_t loopEnd,
                                         double attackStep, const SampleBuffer& release,
                                         ReadRelease&& readRelease, double releaseStart,
                                         double periodFrames) {
  using namespace releasealign;
  ReleaseAlignment none;
  const double P = periodFrames;
  if (!(P >= 4.0) || P > 16384.0 || !(attackStep > 0.0) || !std::isfinite(attackStep))
    return none;
  const int stride = std::max(1, static_cast<int>(P / kPerPeriod));
  const int n = static_cast<int>(2.0 * P / stride);
  if (n < 8) return none;
  // The release's two periods plus the one period the start may move by.
  if (releaseStart < 0.0 || releaseStart + 3.0 * P + 2.0 > static_cast<double>(release.numFrames))
    return none;
  const bool loops = loopStart >= 0 && loopEnd > loopStart + 1 && loopEnd <= attack.numFrames;
  const double loopLen = static_cast<double>(loopEnd - loopStart);
  if (!loops && attackPos + 2.0 * P * attackStep + 2.0 > static_cast<double>(attack.numFrames))
    return none;

  // One DFT bin per harmonic on each side, the phasors turned step by step.
  double aRe[kHarmonics] = {}, aIm[kHarmonics] = {};
  double rRe[kHarmonics] = {}, rIm[kHarmonics] = {};
  double aEnergy = 0.0, rEnergy = 0.0;
  const double step = 2.0 * 3.14159265358979323846 * stride / P;
  const double cs = std::cos(step), sn = std::sin(step);
  // One side's reads into its bins. The two sides' sums do not meet, so one
  // pass each gives the same numbers as one pass over both.
  const auto bins = [&](auto position, auto& read, int channels, double* re, double* im,
                        double& energy) {
    double c1 = 1.0, s1 = 0.0; // the fundamental's phasor at this read
    for (int k = 0; k < n; ++k) {
      const double x = summed(channels, read, position(k));
      energy += x * x;
      double ch = c1, sh = s1; // harmonic h's phasor, as a power of the fundamental's
      for (int h = 0; h < kHarmonics; ++h) {
        re[h] += x * ch;
        im[h] -= x * sh;
        const double nc = ch * c1 - sh * s1;
        sh = ch * s1 + sh * c1;
        ch = nc;
      }
      const double nc = c1 * cs - s1 * sn;
      s1 = c1 * sn + s1 * cs;
      c1 = nc;
    }
  };
  double pa = attackPos;
  const double paStep = attackStep * stride;
  // The attack's reads step on from where it is, round its loop.
  bins(
      [&](int k) {
        if (k > 0) pa += paStep;
        if (loops)
          while (pa >= static_cast<double>(loopEnd) - 1.0) pa -= loopLen;
        return pa;
      },
      readAttack, attack.numChannels, aRe, aIm, aEnergy);
  bins([&](int k) { return releaseStart + static_cast<double>(k) * stride; }, readRelease,
       release.numChannels, rRe, rIm, rEnergy);
  if (!(rEnergy > 0.0) || aEnergy < rEnergy * kSilentAttack) return none;
  double aHarm = 0.0, rHarm = 0.0;
  for (int h = 0; h < kHarmonics; ++h) {
    aHarm += aRe[h] * aRe[h] + aIm[h] * aIm[h];
    rHarm += rRe[h] * rRe[h] + rIm[h] * rIm[h];
  }
  // A pure tone at the bin puts all its energy there: |X|^2 = E * n / 2.
  const double half = static_cast<double>(n) / 2.0;
  if (aHarm < kMinHarmonicShare * aEnergy * half || rHarm < kMinHarmonicShare * rEnergy * half)
    return none;

  // Starting the release s frames later turns its harmonic h by h * w * s.
  // The match is the sum over the harmonics of |A||R| cos(arg A - arg R - h w s),
  // found on a grid over one period, then refined around the best point.
  double mag[kHarmonics], diff[kHarmonics];
  for (int h = 0; h < kHarmonics; ++h) {
    mag[h] = std::hypot(aRe[h], aIm[h]) * std::hypot(rRe[h], rIm[h]);
    diff[h] = std::atan2(aIm[h], aRe[h]) - std::atan2(rIm[h], rRe[h]);
  }
  const double w = 2.0 * 3.14159265358979323846 / P;
  auto score = [&](double s) {
    double v = 0.0;
    for (int h = 0; h < kHarmonics; ++h) v += mag[h] * std::cos(diff[h] - (h + 1) * w * s);
    return v;
  };
  constexpr int kGrid = 48;
  double best = -1e300, bestS = 0.0;
  for (int g = 0; g < kGrid; ++g) {
    const double s = P * g / kGrid;
    const double v = score(s);
    if (v > best) best = v, bestS = s;
  }
  const double cell = P / kGrid;
  const double centre = bestS;  // held still: moving it with each find missed the best by a step
  for (int g = -8; g <= 8; ++g) {
    const double s = centre + cell * g / 8.0;
    const double v = score(s);
    if (v > best) best = v, bestS = s;
  }
  bestS = std::fmod(bestS + P, P);
  return {bestS, true};
}

// A pipe's tone: five harmonics at phases of their own, some noise under it.
SampleBuffer pipeTone(std::mt19937& rng, double period, int channels, int frames, int storage, double level) {
  std::uniform_real_distribution<double> any(0.0, 1.0);
  double amp[5], phase[5];
  for (int h = 0; h < 5; ++h) amp[h] = any(rng) / (1.0 + h), phase[h] = 6.283185307179586 * any(rng);
  SampleBuffer b;
  b.numChannels = channels;
  b.numFrames = frames;
  b.sampleRate = 48000.0;
  for (int i = 0; i < frames; ++i) {
    double x = 0.01 * (any(rng) - 0.5);
    for (int h = 0; h < 5; ++h) x += amp[h] * std::sin(phase[h] + 6.283185307179586 * (h + 1) * i / period);
    for (int c = 0; c < channels; ++c) {
      const double v = level * 0.3 * x * (c == 0 ? 1.0 : 0.8);
      if (storage == 0) b.frames.push_back(static_cast<float>(v));
      if (storage == 1) b.pcm16.push_back(static_cast<int16_t>(std::lround(v * 32767.0)));
      if (storage == 2) {
        const auto x24 = static_cast<uint32_t>(std::lround(v * 8388607.0));
        b.pcm24.push_back(Pcm24{{static_cast<unsigned char>(x24), static_cast<unsigned char>(x24 >> 8),
                                 static_cast<unsigned char>(x24 >> 16)}});
      }
    }
  }
  b.pcmScale = storage == 0 ? 1.0f : storage == 1 ? 1.0f / 32768.0f : 1.0f / 8388608.0f;
  return b;
}

class ReleaseStartTest final : public mp::test::Test {
public:
  ReleaseStartTest() : Test("functional.voice.release-start", Category::Functional) {}
  void run() override {
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> any(0.0, 1.0);
    int tried = 0, same = 0, refused = 0;
    double furthest = 0.0;
    for (int round = 0; round < 1500; ++round) {
      // From the lowest 32' to the top of a mixture.
      const double period = 5.0 * std::pow(600.0, any(rng));
      const int channels = 1 + static_cast<int>(rng() % 2), storage = static_cast<int>(rng() % 3);
      const int frames = static_cast<int>(period * 6.0) + 700;
      const double step = 0.9 + 0.2 * any(rng);
      const SampleBuffer attack = pipeTone(rng, period * step, channels, frames, storage, round % 50 == 0 ? 0.0001 : 1.0);
      const SampleBuffer release = pipeTone(rng, period, channels, frames, storage, 1.0);
      const bool loops = round % 3 != 0;
      const int64_t loopEnd = loops ? static_cast<int64_t>(frames * (0.6 + 0.4 * any(rng))) : -1;
      const int64_t loopStart = loops ? static_cast<int64_t>(loopEnd * 0.3 * any(rng)) : -1;
      const double at = loops ? any(rng) * static_cast<double>(loopEnd - 2) : any(rng) * period;
      const auto readA = [&](int64_t i, int ch) { return attack.sample(i, ch); };
      const auto readR = [&](int64_t i, int ch) { return release.sample(i, ch); };
      const auto was = alignOneByOne(attack, readA, at, loopStart, loopEnd, step, release, readR, 0.0, period);
      const auto is = alignRelease(attack, at, loopStart, loopEnd, step, release, 0.0, period);
      MP_CHECK(was.aligned == is.aligned, "a start is found where it was, and refused where it was");
      if (!was.aligned) { ++refused; continue; }
      ++tried;
      // The two ends of a period are the same start.
      double off = std::fabs(was.offset - is.offset);
      off = std::min(off, period - off);
      furthest = std::max(furthest, off / period);
      if (std::round(was.offset) == std::round(is.offset)) ++same;
    }
    std::printf("    %d starts, %d the same frame, %d refused by both; furthest %.5f of a period\n", tried, same, refused, furthest);
    MP_CHECK(tried > 1000 && refused > 0, "enough of both kinds");
    MP_CHECK(furthest < 1.01 / 384.0, "never further than the step of the search");
    MP_CHECK(same * 1000 >= tried * 990, "the same frame, but for a tie");

    const SampleBuffer a = pipeTone(rng, 100.0, 2, 4096, 2, 1.0), r = pipeTone(rng, 100.0, 2, 4096, 2, 1.0);
    const auto readA = [&](int64_t i, int ch) { return a.sample(i, ch); };
    const auto readR = [&](int64_t i, int ch) { return r.sample(i, ch); };
    double sum = 0.0, took[2] = {};
    for (int way = 0; way < 2; ++way) {
      const auto t0 = std::chrono::steady_clock::now();
      for (int i = 0; i < 4000; ++i)
        sum += way == 0 ? alignOneByOne(a, readA, i % 900, 1000, 4000, 1.01, r, readR, 0.0, 100.0).offset
                        : alignRelease(a, i % 900, 1000, 4000, 1.01, r, 0.0, 100.0).offset;
      took[way] = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 4000.0;
    }
    std::printf("    one start: %.2f us one at a time, %.2f us now (%.0f)\n", took[0], took[1], sum);
  }
};
const ReleaseStartTest g_releaseStart;

// The flat set of ids against the standard one, moved the same way: taking an
// id out has to leave every other one where a search still finds it.
class FlatIdSetTest final : public mp::test::Test {
public:
  FlatIdSetTest() : Test("functional.core.flat-id-set", Category::Functional) {}
  void run() override {
    std::mt19937_64 rng(11);
    FlatIdSet flat;
    std::unordered_set<uint64_t> plain;
    MP_CHECK(!flat.contains(5) && !flat.erase(5), "an empty set holds nothing");
    for (int i = 0; i < 200000; ++i) {
      // Few enough ids to meet again, some next to each other, 0 among them.
      const uint64_t id = rng() % 3 == 0 ? rng() % 700 : (rng() % 40 << 32 | rng() % 40);
      if (i % 50000 == 49999) flat.clear(), plain.clear();
      if (rng() % 2 == 0) MP_CHECK(flat.insert(id) == plain.insert(id).second, "added alike");
      else MP_CHECK(flat.erase(id) == (plain.erase(id) != 0), "taken away alike");
      MP_CHECK(flat.size() == plain.size(), "as many in each");
      if (i % 5000 == 0)
        for (const uint64_t x : plain) MP_CHECK(flat.contains(x), "each one found");
    }
  }
};
const FlatIdSetTest g_flatIdSet;

}  // namespace
#endif  // MP_TEST_HAS_SAMPLER
