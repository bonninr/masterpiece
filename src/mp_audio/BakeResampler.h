#pragma once
// Resampling done once, at load, where nobody is listening: a 64-tap windowed
// sinc, against the four taps a voice can afford while it plays. A sample
// stored at the pitch and the rate it will sound at is then played with no
// interpolation at all.
//
// The positions follow a time map: a knot for every position that has to stay
// a whole frame -- a loop's start and end, the release marker -- each put on a
// whole output frame, the frames between spread evenly. A loop keeps its seam:
// the frame at its start and the frame at its end are the frames the file had
// there. Between two knots the step differs from the one asked for by under
// one frame in the stretch.
//
// JUCE-free.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace mp {

class BakeResampler {
 public:
  static constexpr int kTaps = 64;
  static constexpr int kPhases = 1024;

  struct Knot {
    double in = 0.0;   // a position in the source
    int64_t out = 0;   // the output frame it lands on
  };

  // The knots for `frames` source frames at `step` source frames an output
  // frame, the positions in `keep` each on a whole output frame. Sorted, the
  // first at 0 and the last at the end; `outFrames` is the output's length.
  static std::vector<Knot> knots(int64_t frames, double step, std::vector<int64_t> keep,
                                 int64_t& outFrames) {
    std::sort(keep.begin(), keep.end());
    keep.erase(std::unique(keep.begin(), keep.end()), keep.end());
    std::vector<Knot> k;
    k.push_back({0.0, 0});
    for (int64_t pos : keep) {
      if (pos <= 0 || pos >= frames) continue;
      const int64_t out = std::max<int64_t>(k.back().out + 1, std::llround(static_cast<double>(pos) / step));
      k.push_back({static_cast<double>(pos), out});
    }
    outFrames = std::max<int64_t>(k.back().out + 1,
                                  static_cast<int64_t>(std::floor(static_cast<double>(frames) / step)));
    k.push_back({static_cast<double>(frames), outFrames});
    return k;
  }

  // Where a source position landed: for a marker that is a knot, its frame.
  static int64_t moved(const std::vector<Knot>& knots, int64_t pos) {
    for (const Knot& k : knots)
      if (k.in == static_cast<double>(pos)) return k.out;
    return -1;
  }

  // `step` sets the filter: above 1 the output holds less bandwidth than the
  // source and the filter stops at the output's.
  explicit BakeResampler(double step) {
    const double cutoff = step > 1.0 ? 1.0 / step : 1.0;
    table_.resize(static_cast<size_t>(kPhases + 1) * kTaps);
    // The window is the same for every sample: worked out once for all of
    // them. Each sample's own part, the sinc at its cutoff, steps along a
    // phase's taps by a fixed angle, so a rotation gives each sine from the
    // last: a set of thirty thousand samples no longer pays sixty-five
    // thousand window sums a sample at load.
    const std::vector<double>& window = windowTable();
    const int half = kTaps / 2;
    const double turn = 3.141592653589793 * cutoff;
    const double cosTurn = std::cos(turn), sinTurn = std::sin(turn);
    for (int ph = 0; ph <= kPhases; ++ph) {
      const double t = static_cast<double>(ph) / kPhases;
      double sum = 0.0;
      const double a0 = (static_cast<double>(-(half - 1)) - t) * turn;
      double sa = std::sin(a0), ca = std::cos(a0);
      for (int k = 0; k < kTaps; ++k) {
        const double d = static_cast<double>(k - (half - 1)) - t;
        const double a = d * turn;
        const double s = std::fabs(a) < 1.0e-12 ? 1.0 : sa / a;
        const double w = cutoff * s * window[static_cast<size_t>(ph) * kTaps + static_cast<size_t>(k)];
        table_[static_cast<size_t>(ph) * kTaps + static_cast<size_t>(k)] = static_cast<float>(w);
        sum += w;
        const double next = sa * cosTurn + ca * sinTurn;
        ca = ca * cosTurn - sa * sinTurn;
        sa = next;
      }
      // Unity at zero frequency for every phase: a level that held in the
      // file holds in the output.
      for (int k = 0; k < kTaps; ++k)
        table_[static_cast<size_t>(ph) * kTaps + static_cast<size_t>(k)] /= static_cast<float>(sum);
    }
  }

  // One channel: `in` holds `frames` source frames, `out` takes the output
  // frames of the knots' span. Past either end the source reads as silence.
  void process(const float* in, int64_t frames, const std::vector<Knot>& knots, float* out) const {
    const int half = kTaps / 2;
    for (size_t s = 0; s + 1 < knots.size(); ++s) {
      const Knot& a = knots[s];
      const Knot& b = knots[s + 1];
      const int64_t n = b.out - a.out;
      if (n <= 0) continue;
      const double step = (b.in - a.in) / static_cast<double>(n);
      for (int64_t j = 0; j < n; ++j) {
        const double pos = a.in + static_cast<double>(j) * step;
        const auto base = static_cast<int64_t>(std::floor(pos));
        const double frac = (pos - static_cast<double>(base)) * kPhases;
        const int ph = static_cast<int>(frac);
        const float mix = static_cast<float>(frac - ph);
        const float* w0 = &table_[static_cast<size_t>(ph) * kTaps];
        const float* w1 = w0 + kTaps;
        const int64_t first = base - (half - 1);
        float acc = 0.0f;
        if (first >= 0 && first + kTaps <= frames) {
          // Eight sums side by side, added at the end: the compiler keeps
          // them in vector registers, where one running sum is a chain of
          // sixty-four dependent adds.
          const float* x = in + first;
          float part[8] = {0, 0, 0, 0, 0, 0, 0, 0};
          for (int k = 0; k < kTaps; k += 8)
            for (int l = 0; l < 8; ++l) part[l] += x[k + l] * (w0[k + l] + (w1[k + l] - w0[k + l]) * mix);
          acc = ((part[0] + part[4]) + (part[1] + part[5])) + ((part[2] + part[6]) + (part[3] + part[7]));
        } else {
          for (int k = 0; k < kTaps; ++k) {
            const int64_t i = first + k;
            if (i >= 0 && i < frames) acc += in[i] * (w0[k] + (w1[k] - w0[k]) * mix);
          }
        }
        out[a.out + j] = acc;
      }
    }
  }

 private:
  // The Kaiser window (beta 9) at every phase and tap, computed once.
  static const std::vector<double>& windowTable() {
    static const std::vector<double> table = [] {
      std::vector<double> w(static_cast<size_t>(kPhases + 1) * kTaps);
      constexpr double kBeta = 9.0;
      const double i0b = bessel(kBeta);
      const int half = kTaps / 2;
      for (int ph = 0; ph <= kPhases; ++ph) {
        const double t = static_cast<double>(ph) / kPhases;
        for (int k = 0; k < kTaps; ++k) {
          const double x = (static_cast<double>(k - (half - 1)) - t) / half;
          w[static_cast<size_t>(ph) * kTaps + static_cast<size_t>(k)] =
              std::fabs(x) >= 1.0 ? 0.0 : bessel(kBeta * std::sqrt(1.0 - x * x)) / i0b;
        }
      }
      return w;
    }();
    return table;
  }
  static double bessel(double x) {
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 40; ++k) {
      term *= (x / (2.0 * k)) * (x / (2.0 * k));
      sum += term;
    }
    return sum;
  }
  std::vector<float> table_;
};

}  // namespace mp
