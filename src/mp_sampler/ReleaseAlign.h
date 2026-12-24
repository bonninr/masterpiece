// SPDX-License-Identifier: GPL-3.0-only
// Where a release starts, so that it meets the attack it follows in phase.
//
// At a note-off the attack keeps sounding through its loop while the release
// fades in over the set's crossfade. A release always started at its first
// frame meets the loop at whatever point of its cycle the key was let go: in
// phase the two add, out of phase they cancel, and the level through the
// crossfade then depends on the timing of the key, by as much as 9 dB on one
// pipe of a Sonus Paradisi set (#525). Sets ask for the alignment on their
// releases with PhaseAlignAutomatically; GrandOrgue aligns every release.
//
// The match is made on the first three harmonics of the pipe, at its recorded
// pitch: their phases in two periods of the attack from the note-off point,
// against their phases in two periods of the release from its start. That
// scores the same as a full cross-correlation over the same windows (measured
// on the set's own files) and costs a few hundred operations a voice. The
// start moves forward by less than one period.
//
// Left alone, as recorded: an attack too quiet to hold a phase (a silent loop
// standing in for an attack, as some sets build key noises), a signal whose
// pitch does not show at the stated frequency, and a release whose head is
// not in memory.
#pragma once
#include "VoiceEngine.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mp {

struct ReleaseAlignment {
  double offset = 0.0; // release frames to move the start forward by
  bool aligned = false;
};

namespace releasealign {

// The sum of a buffer's channels at a fractional frame, linearly interpolated.
// `read(frame, channel)` answers as SampleBuffer::sample() does.
template <class Read>
inline double summed(int channels, Read& read, double pos) {
  const auto i = static_cast<int64_t>(pos);
  const double t = pos - static_cast<double>(i);
  double a = 0.0, c = 0.0;
  for (int ch = 0; ch < channels; ++ch) {
    a += read(i, ch);
    c += read(i + 1, ch);
  }
  return a + (c - a) * t;
}

constexpr int kHarmonics = 3;
// At most this many reads a period; a low pipe is read with a stride.
constexpr int kPerPeriod = 64;
// The share of a window's energy the three harmonics must hold for the pitch
// to be trusted. A trumpet holds 21-51 %, flue pipes over 70 %.
constexpr double kMinHarmonicShare = 0.05;
// An attack this far below the release (in energy) holds no phase to meet.
constexpr double kSilentAttack = 1e-6;

// The most reads of two periods: a stride of one up to 128 frames a period.
constexpr int kMostReads = 2 * 2 * kPerPeriod;

// One side in the pitch's own terms: a DFT bin for each harmonic, and the
// energy of what was read.
struct Bins {
  double re[kHarmonics] = {}, im[kHarmonics] = {};
  double energy = 0.0;
};
// The bins of `n` reads of each side, `step` radians of the fundamental apart.
void bins(const float* attack, const float* release, int n, double step, Bins& a, Bins& r);
// The share of a period, 0 to 1, by which the release's start best meets the
// attack: the largest sum over the harmonics of |A||R| cos(arg A - arg R - h t).
double bestStart(const Bins& a, const Bins& r);

// Where the reads of one side go: from `pos` on by `step`, round the loop
// that ends at `loopEnd` when `loopLen` is not 0.
struct Path {
  double pos = 0.0, step = 1.0;
  double loopEnd = 0.0, loopLen = 0.0;
  // To the next read.
  void go() {
    pos += step;
    wrap();
  }
  void wrap() {
    if (loopLen > 0.0)
      while (pos >= loopEnd - 1.0) pos -= loopLen;
  }
};

// `n` reads along `path`, the channels summed, from the frames as they are
// held: `value(i)` is the i-th number of the buffer.
template <class Value>
inline void sumsOf(Value value, int channels, double scale, Path path, int n, float* out) {
  const auto gain = static_cast<float>(scale);
  // Whole frames, as every release is read: nothing lies between them.
  if (path.loopLen == 0.0 && path.pos == std::floor(path.pos) && path.step == std::floor(path.step)) {
    auto at = static_cast<size_t>(path.pos) * static_cast<size_t>(channels);
    const auto by = static_cast<size_t>(path.step) * static_cast<size_t>(channels);
    for (int k = 0; k < n; ++k, at += by) {
      float a = 0.0f;
      for (int ch = 0; ch < channels; ++ch) a += static_cast<float>(value(at + static_cast<size_t>(ch)));
      out[k] = a * gain;
    }
    return;
  }
  path.wrap();
  for (int k = 0; k < n; ++k, path.go()) {
    const auto i = static_cast<int64_t>(path.pos);
    const auto t = static_cast<float>(path.pos - static_cast<double>(i));
    const auto at = static_cast<size_t>(i * channels);
    float a = 0.0f, b = 0.0f;
    for (int ch = 0; ch < channels; ++ch) {
      a += static_cast<float>(value(at + static_cast<size_t>(ch)));
      b += static_cast<float>(value(at + static_cast<size_t>(channels + ch)));
    }
    out[k] = (a + (b - a) * t) * gain;
  }
}

// Frames of a coded sample a voice's window holds, `count` of them from frame
// `start` on, as counts of two bytes or of three.
struct Unpacked {
  const unsigned char* data = nullptr;
  bool wide = false;
  int64_t start = 0, count = 0;
};
// Whether `u` holds every frame `n` reads along `path` need, none of them
// past the end of the loop.
inline bool holds(const Unpacked& u, const Path& path, int n) {
  if (u.data == nullptr) return false;
  const double last = path.pos + path.step * (n - 1);
  if (path.loopLen > 0.0 && last >= path.loopEnd - 1.0) return false;
  return path.pos >= static_cast<double>(u.start) && last + 1.0 < static_cast<double>(u.start + u.count);
}

// The same from a buffer, once for each way it may be held; false for a coded
// one, unless `unpacked` holds what is read. The caller has made sure that
// every frame read is there.
inline bool sumsOf(const SampleBuffer& b, const Unpacked& unpacked, const Path& path, int n, float* out) {
  if (b.coded != nullptr) {
    if (!holds(unpacked, path, n)) return false;
    Path from = path;
    from.pos -= static_cast<double>(unpacked.start);
    from.loopLen = 0.0;
    if (unpacked.wide)
      sumsOf([p = reinterpret_cast<const Pcm24*>(unpacked.data)](size_t i) { return static_cast<float>(p[i]); },
             b.numChannels, b.pcmScale, from, n, out);
    else
      sumsOf([p = reinterpret_cast<const int16_t*>(unpacked.data)](size_t i) { return p[i]; }, b.numChannels,
             b.pcmScale, from, n, out);
    return true;
  }
  if (!b.pcm20.empty())
    sumsOf([p = b.pcm20.data()](size_t i) { return pcm20At(p, i); }, b.numChannels, b.pcmScale, path, n, out);
  else if (!b.pcm24.empty())
    sumsOf([p = b.pcm24.data()](size_t i) { return static_cast<float>(p[i]); }, b.numChannels, b.pcmScale, path, n, out);
  else if (!b.pcm16.empty())
    sumsOf([p = b.pcm16.data()](size_t i) { return p[i]; }, b.numChannels, b.pcmScale, path, n, out);
  else
    sumsOf([p = b.frames.data()](size_t i) { return p[i]; }, b.numChannels, 1.0, path, n, out);
  return true;
}

}  // namespace releasealign

// attackPos: where the attack is, in its own frames. attackStep: attack frames
// per release frame. periodFrames: the pipe's period, in release frames.
// readAttack and readRelease answer for each buffer as SampleBuffer::sample()
// does, and are asked only for a sample held coded whose frames `attackHeld`
// or `releaseHeld` do not hold. Each side is read in a pass of its own, so a reader that decodes
// reads one sample at a time, in order.
template <class ReadAttack, class ReadRelease>
inline ReleaseAlignment alignReleaseWith(const SampleBuffer& attack, ReadAttack&& readAttack,
                                         double attackPos, int64_t loopStart, int64_t loopEnd,
                                         double attackStep, const SampleBuffer& release,
                                         ReadRelease&& readRelease, double releaseStart,
                                         double periodFrames,
                                         const releasealign::Unpacked& attackHeld = {},
                                         const releasealign::Unpacked& releaseHeld = {}) {
  using namespace releasealign;
  ReleaseAlignment none;
  const double P = periodFrames;
  if (!(P >= 4.0) || P > 16384.0 || !(attackStep > 0.0) || !std::isfinite(attackStep))
    return none;
  const int stride = std::max(1, static_cast<int>(P / kPerPeriod));
  const int n = std::min(kMostReads, static_cast<int>(2.0 * P / stride));
  if (n < 8) return none;
  // The release's two periods plus the one period the start may move by.
  if (releaseStart < 0.0 || releaseStart + 3.0 * P + 2.0 > static_cast<double>(release.numFrames))
    return none;
  const bool loops = loopStart >= 0 && loopEnd > loopStart + 1 && loopEnd <= attack.numFrames;
  if (!(attackPos >= 0.0) ||
      (!loops && attackPos + 2.0 * P * attackStep + 2.0 > static_cast<double>(attack.numFrames)))
    return none;

  // The attack's reads step on from where it is, round its loop.
  Path pa{attackPos, attackStep * stride, static_cast<double>(loopEnd), loops ? static_cast<double>(loopEnd - loopStart) : 0.0};
  Path pr{releaseStart, static_cast<double>(stride)};
  float a[kMostReads], r[kMostReads];
  const auto through = [n](int channels, auto& read, Path path, float* out) {
    path.wrap();
    for (int k = 0; k < n; ++k, path.go()) out[k] = static_cast<float>(summed(channels, read, path.pos));
  };
  if (!sumsOf(attack, attackHeld, pa, n, a)) through(attack.numChannels, readAttack, pa, a);
  if (!sumsOf(release, releaseHeld, pr, n, r)) through(release.numChannels, readRelease, pr, r);
  Bins A, R;
  bins(a, r, n, 2.0 * 3.14159265358979323846 * stride / P, A, R);
  if (!(R.energy > 0.0) || A.energy < R.energy * kSilentAttack) return none;
  double aHarm = 0.0, rHarm = 0.0;
  for (int h = 0; h < kHarmonics; ++h) {
    aHarm += A.re[h] * A.re[h] + A.im[h] * A.im[h];
    rHarm += R.re[h] * R.re[h] + R.im[h] * R.im[h];
  }
  // A pure tone at the bin puts all its energy there: |X|^2 = E * n / 2.
  const double half = static_cast<double>(n) / 2.0;
  if (aHarm < kMinHarmonicShare * A.energy * half || rHarm < kMinHarmonicShare * R.energy * half)
    return none;
  // Starting the release s frames later turns its harmonic h by h * w * s.
  return {bestStart(A, R) * P, true};
}

// GrandOrgue's way (GOSoundReleaseAlignTable): the attack's last two frames
// give a level and a slope, each into a bin, 32 levels across the pipe's
// range and 2 slopes, rising or not; the release starts after the first frame
// of its first 50 ms that falls in the same bins, or the nearest bin found.
// The range here is the larger of the two sides' peaks over that window.
template <class ReadAttack, class ReadRelease>
inline ReleaseAlignment alignReleaseTableWith(const SampleBuffer& attack, ReadAttack&& readAttack,
                                              double attackPos, int64_t loopStart, int64_t loopEnd,
                                              double attackStep, const SampleBuffer& release,
                                              ReadRelease&& readRelease, double releaseStart) {
  using namespace releasealign;
  ReleaseAlignment none;
  constexpr int kLevels = 32;
  const int len = static_cast<int>(release.sampleRate / 20.0);
  if (len < 2 * kLevels * 2 || !(attackStep > 0.0) || !std::isfinite(attackStep)) return none;
  if (releaseStart < 0.0 || releaseStart + len + 2.0 > static_cast<double>(release.numFrames)) return none;
  const bool loops = loopStart >= 0 && loopEnd > loopStart + 1 && loopEnd <= attack.numFrames;
  const double loopLen = static_cast<double>(loopEnd - loopStart);
  if (attackPos < 2.0 * attackStep + 1.0) return none;
  if (!loops && attackPos + len * attackStep + 2.0 > static_cast<double>(attack.numFrames)) return none;
  const double f = summed(attack.numChannels, readAttack, attackPos - attackStep);
  const double fPrev = summed(attack.numChannels, readAttack, attackPos - 2.0 * attackStep);
  // The range: both sides' peaks over the window, the attack read on round
  // its loop as it goes on sounding.
  double peak = 0.0;
  double pa = attackPos;
  for (int i = 0; i < len; ++i) {
    peak = std::max(peak, std::fabs(summed(release.numChannels, readRelease, releaseStart + i)));
    if (loops)
      while (pa >= static_cast<double>(loopEnd) - 1.0) pa -= loopLen;
    peak = std::max(peak, std::fabs(summed(attack.numChannels, readAttack, pa)));
    pa += attackStep;
  }
  if (!(peak > 0.0)) return none;
  const auto level = [&](double x) {
    return std::clamp(static_cast<int>(std::floor((x + peak) * kLevels / (2.0 * peak))), 0, kLevels - 1);
  };
  const int wantLevel = level(f);
  const bool wantRising = f - fPrev > 0.0;
  int bestI = -1, bestGap = 1 << 30;
  double prev = summed(release.numChannels, readRelease, releaseStart);
  for (int i = 1; i < len; ++i) {
    const double x = summed(release.numChannels, readRelease, releaseStart + i);
    const bool rising = x - prev > 0.0;
    prev = x;
    const int gap = std::abs(level(x) - wantLevel) * 2 + (rising == wantRising ? 0 : 1);
    if (gap < bestGap) {
      bestGap = gap;
      bestI = i;
      if (gap == 0) break;
    }
  }
  if (bestI < 0) return none;
  return {static_cast<double>(bestI + 1), true};
}

// Both samples read as they are held, through SampleBuffer::sample().
inline ReleaseAlignment alignRelease(const SampleBuffer& attack, double attackPos,
                                     int64_t loopStart, int64_t loopEnd, double attackStep,
                                     const SampleBuffer& release, double releaseStart,
                                     double periodFrames) {
  return alignReleaseWith(
      attack, [&](int64_t i, int ch) { return attack.sample(i, ch); }, attackPos, loopStart,
      loopEnd, attackStep, release, [&](int64_t i, int ch) { return release.sample(i, ch); },
      releaseStart, periodFrames);
}

}  // namespace mp
