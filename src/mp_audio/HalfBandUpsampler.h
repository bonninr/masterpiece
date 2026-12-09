// Two times the rate, for the buses of voices rendered at the samples' rate on
// a device that runs at twice that rate (#1591).
//
// A polyphase half-band filter. The ideal half-band low-pass, cutoff a
// quarter of the output rate, has h[m] = sin(pi m / 2) / (pi m): zero at every
// even m but 0. The design takes 4K + 3 taps (K = 28: 115), centre at
// c = 2K + 1, h[c + m] = 2 sin(pi m / 2) / (pi m) for odd m (the 2 restores
// the level the zero between the inputs takes away), a Kaiser window of beta
// 8.96 (stopband 90 dB: 0.1102 * (90 - 8.7)), and the taps of one phase
// scaled to sum to one so a constant passes with gain one. With these taps
// the transition runs from 0.45 to 0.55 of the low rate, which holds the
// passband to 21.6 kHz at 48 kHz and the images 90 dB down from 26.4 kHz.
//
// Zero-stuffed, the odd phase of the output is the centre tap alone: the
// input delayed by K frames. The even phase is a 2K + 2 tap dot product over
// the last inputs. The group delay is c = 2K + 1 output frames.
//
// Each stream (one bus's channel) keeps its last 2K + 1 inputs and the one
// output a block of odd length leaves for the next. A stream whose input and
// memory are silent costs a scan of the input.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace mp {

class HalfBandUpsampler {
public:
  static constexpr int kK = 28;
  static constexpr int kHistory = 2 * kK + 1;     // inputs kept, and taps - 1 of the even phase
  static constexpr int kDelay = 2 * kK + 1;       // group delay in output frames

  HalfBandUpsampler() { design(); }

  // `streams` channels of memory, blocks of at most `maxInFrames` inputs. Off
  // the audio thread.
  void prepare(int streams, int maxInFrames) {
    streams_ = std::max(0, streams);
    hist_.assign(static_cast<size_t>(streams_) * kHistory, 0.0f);
    carry_.assign(static_cast<size_t>(streams_), 0.0f);
    quiet_.assign(static_cast<size_t>(streams_), kHistory);
    work_.assign(static_cast<size_t>(kHistory + std::max(1, maxInFrames)), 0.0f);
    spill_.assign(kHistory, 0.0f);
    capacity_ = std::max(1, maxInFrames);
  }

  void reset() {
    std::fill(hist_.begin(), hist_.end(), 0.0f);
    std::fill(carry_.begin(), carry_.end(), 0.0f);
    std::fill(quiet_.begin(), quiet_.end(), kHistory);
  }

  // Adds the upsampled `in` (`inFrames` inputs) to `out` (`outFrames` frames).
  // `pending` is 1 when the first output frame is the one the last block left
  // over, 0 when not; outFrames - pending must be 2 * inFrames or one less.
  // A stream beyond those prepared plays with no memory.
  void addInto(int stream, const float* in, int inFrames, float* out, int outFrames, int pending) {
    if (outFrames <= 0 || inFrames < 0 || inFrames > capacity_) return;
    const bool own = stream >= 0 && stream < streams_;
    if (inFrames == 0) {
      // Only what the last block left over.
      if (pending != 0 && own) {
        out[0] += carry_[static_cast<size_t>(stream)];
        carry_[static_cast<size_t>(stream)] = 0.0f;
      }
      return;
    }
    float* hist = own ? &hist_[static_cast<size_t>(stream) * kHistory] : spill_.data();
    float& carry = own ? carry_[static_cast<size_t>(stream)] : spillCarry_;
    int& quiet = own ? quiet_[static_cast<size_t>(stream)] : spillQuiet_;
    if (!own) {
      std::fill(spill_.begin(), spill_.end(), 0.0f);
      spillCarry_ = 0.0f;
      spillQuiet_ = kHistory;
    }
    float peak = 0.0f;
    for (int i = 0; i < inFrames; ++i) peak = std::max(peak, std::fabs(in[i]));
    if (peak == 0.0f && quiet >= kHistory) {
      carry = 0.0f;
      return;
    }
    float* w = work_.data();
    std::copy(hist, hist + kHistory, w);
    std::copy(in, in + inFrames, w + kHistory);
    const float* taps = taps_.data();
    const int q = pending;  // the output frame of the first input's even phase
    if (pending != 0) out[0] += carry;
    float last = 0.0f;
    for (int i = 0; i < inFrames; ++i) {
      const float* x = w + i;
      float even = 0.0f;
      for (int j = 0; j <= kHistory; ++j) even += taps[j] * x[j];
      const float odd = w[kHistory + i - kK];
      const int e = q + 2 * i, o = e + 1;
      if (e >= 0 && e < outFrames) out[e] += even;
      if (o >= 0 && o < outFrames) out[o] += odd;
      else if (o == outFrames) last = odd;
    }
    carry = last;
    std::copy(w + inFrames, w + inFrames + kHistory, hist);
    int trailing = 0;
    while (trailing < inFrames && in[inFrames - 1 - trailing] == 0.0f) ++trailing;
    quiet = trailing == inFrames ? std::min(kHistory, quiet + inFrames) : trailing;
  }

private:
  void design() {
    constexpr double kPi = 3.14159265358979323846;
    constexpr double kBeta = 8.96;
    const int n = 4 * kK + 3, c = 2 * kK + 1;
    const auto i0 = [](double x) {
      double sum = 1.0, term = 1.0;
      for (int k = 1; k < 60; ++k) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
      }
      return sum;
    };
    taps_.assign(kHistory + 1, 0.0f);
    std::vector<double> t(taps_.size());
    double sum = 0.0;
    for (int j = 0; j <= kHistory; ++j) {
      const int m = 2 * j - c;  // odd
      const double r = static_cast<double>(2 * j - c) / static_cast<double>(c);
      const double window = i0(kBeta * std::sqrt(std::max(0.0, 1.0 - r * r))) / i0(kBeta);
      t[static_cast<size_t>(j)] = 2.0 * std::sin(kPi * m / 2.0) / (kPi * m) * window;
      sum += t[static_cast<size_t>(j)];
    }
    for (int j = 0; j <= kHistory; ++j) taps_[static_cast<size_t>(j)] = static_cast<float>(t[static_cast<size_t>(j)] / sum);
    (void)n;
  }

  std::vector<float> taps_, hist_, carry_, work_, spill_;
  std::vector<int> quiet_;
  float spillCarry_ = 0.0f;
  int spillQuiet_ = kHistory;
  int streams_ = 0, capacity_ = 1;
};

}  // namespace mp
