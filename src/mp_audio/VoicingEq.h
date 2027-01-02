// A ten-band equaliser for voicing a whole organ to a room or a pair of
// speakers. Off by default and per organ: the organ as recorded is the
// reference, and this is the player's own correction on top of it.
//
// Up to 32 bands, +-24 dB, each a peak, a shelf, a low or high pass or a notch
// (#1439); as they come, ten: peaks, and shelves at the two ends, where a peak
// would only add a bump. Each band's frequency and width are the player's,
// from 20 Hz to 20 kHz and Q 0.3 to 20; as they come, the bands stand an octave apart from
// 31 Hz to 16 kHz, each Q 1.4, so that neighbours blend. On a shelf the width
// sets the slope: Q 1.4 the steepest without a bump, less a gentler one. Then
// an output gain to make up for what the bands add or take.
//
// The coefficients are worked out on the message thread and handed to the
// audio thread with a try-lock: when the lock is busy for a block, that block
// keeps the previous filter. A band's frequency and width change its
// coefficients only, so the cost per sample is the same wherever they stand.
// Bands at 0 dB are skipped; off, it does nothing.
#pragma once

#include "OutputLimits.h"
#include "../mp_dsp/SilentBlock.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace mp {

// A band's filter: a peak, a shelf, a cut-off or a notch (#1439).
enum class EqBandType : int { Peak = 0, LowShelf = 1, HighShelf = 2, LowPass = 3, HighPass = 4, Notch = 5 };
inline constexpr int kEqBandTypes = 6;
// A band that boosts or cuts by its gain; the others shape the sound whatever
// the gain says, and are heard while they are in the list.
inline constexpr bool eqTypeHasGain(EqBandType t) {
  return t == EqBandType::Peak || t == EqBandType::LowShelf || t == EqBandType::HighShelf;
}

struct VoicingEqSettings {
  // The bands as they come: ten, an octave apart, a shelf at each end.
  static constexpr int kBands = 10;
  // As many as an imported correction needs (#1439).
  static constexpr int kMaxBands = 32;
  static constexpr std::array<double, kBands> kFrequencies{31.5, 63.0, 125.0, 250.0, 500.0,
                                                          1000.0, 2000.0, 4000.0, 8000.0, 16000.0};
  static constexpr double kMaxDb = 24.0;
  static constexpr double kMinHz = 20.0, kMaxHz = 20000.0;
  static constexpr double kDefaultQ = 1.4, kMinQ = 0.3, kMaxQ = 20.0;
  // A band added to the list: a peak at 1 kHz.
  static constexpr double kNewBandHz = 1000.0;

  bool on = false;
  int count = kBands;  // bands in use, the first `count` of each array
  std::array<double, kMaxBands> bandsDb{};
  double gainDb = 0.0;
  std::array<double, kMaxBands> hz = defaultHz();
  std::array<double, kMaxBands> q = filled(kDefaultQ);
  std::array<EqBandType, kMaxBands> type = defaultTypes();

  static constexpr EqBandType defaultType(int band) {
    return band == 0 ? EqBandType::LowShelf : band == kBands - 1 ? EqBandType::HighShelf : EqBandType::Peak;
  }

  bool flat() const {
    for (int i = 0; i < count; ++i) {
      const auto b = static_cast<size_t>(i);
      if (eqTypeHasGain(type[b]) ? bandsDb[b] != 0.0 : true) return false;
    }
    return gainDb == 0.0;
  }
  // Every band at its own frequency and width as they come.
  bool shapeAsDefault() const { return sameShape(VoicingEqSettings{}); }
  // The same bands, of the same types, at the same frequencies and widths, to
  // a tenth of a hertz and a hundredth of Q.
  bool sameShape(const VoicingEqSettings& o) const {
    if (count != o.count) return false;
    for (size_t i = 0; i < static_cast<size_t>(count); ++i)
      if (type[i] != o.type[i] || std::fabs(hz[i] - o.hz[i]) > 0.1 || std::fabs(q[i] - o.q[i]) > 0.005) return false;
    return true;
  }
  // Another number of bands, or a band of another type than it came as: the
  // settings line needs its list.
  bool listed() const {
    if (count != kBands) return true;
    for (int i = 0; i < kBands; ++i)
      if (type[static_cast<size_t>(i)] != defaultType(i)) return true;
    return false;
  }
  void resetShape() {
    hz = defaultHz();
    q = filled(kDefaultQ);
    type = defaultTypes();
    for (size_t i = kBands; i < bandsDb.size(); ++i) bandsDb[i] = 0.0;
    count = kBands;
  }
  // A band at the end of the list: a peak at 1 kHz, flat. False at 32.
  bool addBand() {
    if (count >= kMaxBands) return false;
    const auto b = static_cast<size_t>(count++);
    type[b] = EqBandType::Peak;
    hz[b] = kNewBandHz;
    q[b] = kDefaultQ;
    bandsDb[b] = 0.0;
    return true;
  }
  // The band taken out, the ones after it moved up. One band always stays.
  bool removeBand(int band) {
    if (count <= 1 || band < 0 || band >= count) return false;
    for (int i = band; i + 1 < count; ++i) {
      const auto a = static_cast<size_t>(i), b = static_cast<size_t>(i + 1);
      type[a] = type[b];
      hz[a] = hz[b];
      q[a] = q[b];
      bandsDb[a] = bandsDb[b];
    }
    const auto last = static_cast<size_t>(--count);
    type[last] = EqBandType::Peak;
    hz[last] = kNewBandHz;
    q[last] = kDefaultQ;
    bandsDb[last] = 0.0;
    return true;
  }

  // "<on> <gain> <band1> ... <band10>", the settings file's `eq` line, then
  // "<hz1> ... <hz10> <q1> ... <q10>" when a band has moved. A line without
  // them reads as the bands as they come. A list of another length or other
  // types follows the widths: "list <n>" then "<type> <hz> <q> <gain>" for
  // each band; a version without it reads the ten before it.
  std::string toLine() const {
    std::ostringstream o;
    o << (on ? 1 : 0) << " " << gainDb;
    for (size_t i = 0; i < static_cast<size_t>(kBands); ++i) o << " " << bandsDb[i];
    if (!shapeAsDefault()) o << " " << shapeLine();
    return o.str();
  }
  bool fromLine(const std::string& line) {
    std::istringstream in(line);
    int o = 0;
    VoicingEqSettings s;
    if (!(in >> o >> s.gainDb)) return false;
    s.on = o != 0;
    for (size_t i = 0; i < static_cast<size_t>(kBands); ++i)
      if (!(in >> s.bandsDb[i])) return false;
    s.gainDb = clampDb(s.gainDb);
    for (double& b : s.bandsDb) b = clampDb(b);
    s.readShape(in);
    *this = s;
    return true;
  }

  // "<hz1> ... <hz10> <q1> ... <q10>", then the list when there is one.
  std::string shapeLine() const {
    std::ostringstream o;
    for (size_t i = 0; i < static_cast<size_t>(kBands); ++i) o << (i ? " " : "") << hz[i];
    for (size_t i = 0; i < static_cast<size_t>(kBands); ++i) o << " " << q[i];
    if (listed()) {
      o << " list " << count;
      for (size_t i = 0; i < static_cast<size_t>(count); ++i)
        o << " " << static_cast<int>(type[i]) << " " << hz[i] << " " << q[i] << " " << bandsDb[i];
    }
    return o.str();
  }
  // Reads the frequencies and widths, and a list after them; when they are not
  // all there, the bands keep their shape as they come. Values out of range
  // are brought in.
  bool readShape(std::istream& in) {
    std::array<double, kBands> h{}, w{};
    for (double& v : h)
      if (!(in >> v)) return false;
    for (double& v : w)
      if (!(in >> v)) return false;
    for (size_t i = 0; i < h.size(); ++i) {
      hz[i] = std::clamp(h[i], kMinHz, kMaxHz);
      q[i] = std::clamp(w[i], kMinQ, kMaxQ);
    }
    std::string tag;
    int n = 0;
    if (!(in >> tag) || tag != "list" || !(in >> n) || n < 1) return true;
    n = std::min(n, kMaxBands);
    VoicingEqSettings l = *this;
    for (size_t i = 0; i < static_cast<size_t>(n); ++i) {
      int t = 0;
      double f = 0, w2 = 0, g = 0;
      if (!(in >> t >> f >> w2 >> g)) return true;  // a list cut short is left out
      l.type[i] = t >= 0 && t < kEqBandTypes ? static_cast<EqBandType>(t) : EqBandType::Peak;
      l.hz[i] = std::clamp(f, kMinHz, kMaxHz);
      l.q[i] = std::clamp(w2, kMinQ, kMaxQ);
      l.bandsDb[i] = clampDb(g);
    }
    l.count = n;
    for (size_t i = static_cast<size_t>(n); i < static_cast<size_t>(kMaxBands); ++i) {
      l.type[i] = EqBandType::Peak;
      l.hz[i] = kNewBandHz;
      l.q[i] = kDefaultQ;
      l.bandsDb[i] = 0.0;
    }
    *this = l;
    return true;
  }

  static double clampDb(double v) { return v < -kMaxDb ? -kMaxDb : v > kMaxDb ? kMaxDb : v; }

private:
  static constexpr std::array<double, kMaxBands> filled(double v) {
    std::array<double, kMaxBands> a{};
    for (auto& x : a) x = v;
    return a;
  }
  static constexpr std::array<double, kMaxBands> defaultHz() {
    std::array<double, kMaxBands> a{};
    for (size_t i = 0; i < a.size(); ++i) a[i] = i < kFrequencies.size() ? kFrequencies[i] : kNewBandHz;
    return a;
  }
  static constexpr std::array<EqBandType, kMaxBands> defaultTypes() {
    std::array<EqBandType, kMaxBands> a{};
    for (size_t i = 0; i < a.size(); ++i) a[i] = defaultType(static_cast<int>(i));
    return a;
  }
};

// A rank's and a division's EQ (#1771): the same parametric EQ as a pipe's,
// coming as two shelves, the bass below 200 Hz and the brightness above
// 3 kHz. Those two shelves are the Bass and the Brightness of earlier
// versions, to the coefficient: a shelf of Q 1.4 has the slope of 1 they had.
namespace toneeq {
inline constexpr double kBassHz = 200.0;
inline constexpr double kBrightHz = 3000.0;

inline VoicingEqSettings asComes() {
  VoicingEqSettings eq;
  eq.count = 2;
  for (size_t i = 0; i < eq.bandsDb.size(); ++i) {
    eq.type[i] = EqBandType::Peak;
    eq.hz[i] = VoicingEqSettings::kNewBandHz;
    eq.q[i] = VoicingEqSettings::kDefaultQ;
    eq.bandsDb[i] = 0.0;
  }
  eq.type[0] = EqBandType::LowShelf;
  eq.hz[0] = kBassHz;
  eq.type[1] = EqBandType::HighShelf;
  eq.hz[1] = kBrightHz;
  return eq;
}

// The band the Bass and the Brightness of a rank stand for: its first low
// shelf, its first high shelf; -1 when it has none.
inline int shelfBand(const VoicingEqSettings& eq, bool bright) {
  const EqBandType want = bright ? EqBandType::HighShelf : EqBandType::LowShelf;
  for (int i = 0; i < eq.count; ++i)
    if (eq.type[static_cast<size_t>(i)] == want) return i;
  return -1;
}
inline float shelfDb(const VoicingEqSettings& eq, bool bright) {
  const int b = shelfBand(eq, bright);
  return b < 0 ? 0.0f : static_cast<float>(eq.bandsDb[static_cast<size_t>(b)]);
}
// That shelf at `db`, on, from now: an EQ without one has one added at
// 200 Hz or 3 kHz, unless `db` is 0 or the list is full. False when nothing
// changed.
inline bool setShelfDb(VoicingEqSettings& eq, bool bright, float db) {
  const double v = VoicingEqSettings::clampDb(db);
  int b = shelfBand(eq, bright);
  if (b < 0) {
    if (v == 0.0 || eq.count >= VoicingEqSettings::kMaxBands) return false;
    b = eq.count++;
    const auto i = static_cast<size_t>(b);
    eq.type[i] = bright ? EqBandType::HighShelf : EqBandType::LowShelf;
    eq.hz[i] = bright ? kBrightHz : kBassHz;
    eq.q[i] = VoicingEqSettings::kDefaultQ;
  }
  const auto i = static_cast<size_t>(b);
  if (eq.bandsDb[i] == v) return false;
  eq.bandsDb[i] = v;
  eq.on = true;
  return true;
}
// An EQ with these two shelves, as earlier versions kept a rank's tone.
inline VoicingEqSettings fromShelves(float bassDb, float brightDb) {
  VoicingEqSettings eq = asComes();
  setShelfDb(eq, false, bassDb);
  setShelfDb(eq, true, brightDb);
  return eq;
}
// Heard: on, and some band doing something.
inline bool heard(const VoicingEqSettings& eq) { return eq.on && !eq.flat(); }
}  // namespace toneeq

class VoicingEq {
public:
  static constexpr int kMaxChannels = kMaxOutputChannels;  // each its own filter memory
  VoicingEq() = default;
  // An EQ for this many channels at most: an output's own takes two.
  explicit VoicingEq(int channels)
      : state_(static_cast<size_t>(std::clamp(channels, 1, kMaxChannels))) {}
  int channels() const { return static_cast<int>(state_.size()); }
  struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
  };
  struct Coefficients {
    bool on = false;
    int count = 0;
    std::array<Biquad, VoicingEqSettings::kMaxBands> bands{};
    std::array<bool, VoicingEqSettings::kMaxBands> active{};
    float gain = 1.0f;
  };

  // The filter for a band, from the RBJ audio-EQ cookbook: a peak at `hz`
  // with `q`; a shelf, its slope S = q / 1.4 up to 1; a low or high pass of
  // resonance q; a notch of width q.
  static Biquad design(EqBandType type, double db, double sampleRate, double hz, double q) {
    const double nyquistSafe = std::min(hz, sampleRate * 0.45);
    const double A = std::pow(10.0, db / 40.0);
    const double w0 = 2.0 * 3.14159265358979323846 * nyquistSafe / sampleRate;
    const double cw = std::cos(w0), sw = std::sin(w0);
    double b0, b1, b2, a0, a1, a2;
    if (type == EqBandType::LowShelf || type == EqBandType::HighShelf) {
      const double slope = std::min(1.0, q / VoicingEqSettings::kDefaultQ);
      // S = 1 gives sqrt(2), the steepest shelf without a bump.
      const double alpha =
          slope >= 1.0 ? sw / 2.0 * std::sqrt(2.0) : sw / 2.0 * std::sqrt((A + 1.0 / A) * (1.0 / slope - 1.0) + 2.0);
      const double sq = 2.0 * std::sqrt(A) * alpha;
      if (type == EqBandType::LowShelf) {
        b0 = A * ((A + 1) - (A - 1) * cw + sq);
        b1 = 2 * A * ((A - 1) - (A + 1) * cw);
        b2 = A * ((A + 1) - (A - 1) * cw - sq);
        a0 = (A + 1) + (A - 1) * cw + sq;
        a1 = -2 * ((A - 1) + (A + 1) * cw);
        a2 = (A + 1) + (A - 1) * cw - sq;
      } else {
        b0 = A * ((A + 1) + (A - 1) * cw + sq);
        b1 = -2 * A * ((A - 1) + (A + 1) * cw);
        b2 = A * ((A + 1) + (A - 1) * cw - sq);
        a0 = (A + 1) - (A - 1) * cw + sq;
        a1 = 2 * ((A - 1) - (A + 1) * cw);
        a2 = (A + 1) - (A - 1) * cw - sq;
      }
    } else {
      const double alpha = sw / (2.0 * q);
      switch (type) {
        case EqBandType::LowPass:
          b0 = (1 - cw) / 2, b1 = 1 - cw, b2 = (1 - cw) / 2;
          a0 = 1 + alpha, a1 = -2 * cw, a2 = 1 - alpha;
          break;
        case EqBandType::HighPass:
          b0 = (1 + cw) / 2, b1 = -(1 + cw), b2 = (1 + cw) / 2;
          a0 = 1 + alpha, a1 = -2 * cw, a2 = 1 - alpha;
          break;
        case EqBandType::Notch:
          b0 = 1, b1 = -2 * cw, b2 = 1;
          a0 = 1 + alpha, a1 = -2 * cw, a2 = 1 - alpha;
          break;
        default:
          b0 = 1 + alpha * A, b1 = -2 * cw, b2 = 1 - alpha * A;
          a0 = 1 + alpha / A, a1 = -2 * cw, a2 = 1 - alpha / A;
          break;
      }
    }
    return {b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
  }

  // A band heard: a peak or a shelf with a gain, or a cut-off or a notch.
  static bool heard(const VoicingEqSettings& s, int band) {
    const auto b = static_cast<size_t>(band);
    return eqTypeHasGain(s.type[b]) ? s.bandsDb[b] != 0.0 : true;
  }

  static Coefficients designAll(const VoicingEqSettings& s, double sampleRate) {
    Coefficients c;
    c.on = s.on;
    c.gain = static_cast<float>(std::pow(10.0, s.gainDb / 20.0));
    c.count = std::clamp(s.count, 0, VoicingEqSettings::kMaxBands);
    for (int i = 0; i < c.count; ++i) {
      const auto b = static_cast<size_t>(i);
      c.active[b] = heard(s, i);
      if (c.active[b]) c.bands[b] = design(s.type[b], s.bandsDb[b], sampleRate, s.hz[b], s.q[b]);
    }
    return c;
  }

  // The whole curve's level at `hz`, in dB, for drawing it.
  static double responseDb(const VoicingEqSettings& s, double hz, double sampleRate = 48000.0) {
    const auto c = designAll(s, sampleRate);
    const double w = 2.0 * 3.14159265358979323846 * hz / sampleRate;
    double db = s.gainDb;
    for (int i = 0; i < c.count; ++i) {
      if (!c.active[static_cast<size_t>(i)]) continue;
      const auto& q = c.bands[static_cast<size_t>(i)];
      // |H(e^jw)|^2 from the coefficients.
      const double c1 = std::cos(w), c2 = std::cos(2 * w), s1 = std::sin(w), s2 = std::sin(2 * w);
      const double nr = q.b0 + q.b1 * c1 + q.b2 * c2, ni = -(q.b1 * s1 + q.b2 * s2);
      const double dr = 1 + q.a1 * c1 + q.a2 * c2, di = -(q.a1 * s1 + q.a2 * s2);
      db += 10.0 * std::log10((nr * nr + ni * ni) / (dr * dr + di * di));
    }
    return db;
  }

  // Message thread.
  void configure(const VoicingEqSettings& s, double sampleRate) {
    const auto c = designAll(s, sampleRate);
    std::lock_guard<std::mutex> lock(mutex_);
    pending_ = c;
    dirty_.store(true, std::memory_order_release);
  }

  // Audio thread. `channels` interleaving-free channel pointers.
  void process(float* const* channels, int numChannels, int numFrames) {
    if (dirty_.load(std::memory_order_acquire)) {
      std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
      if (lock.owns_lock()) {
        // A band heard from here on starts at rest: what it held is from
        // before, and would sound as a click.
        for (size_t b = 0; b < pending_.active.size(); ++b)
          if (!live_.on || static_cast<int>(b) >= live_.count || !live_.active[b])
            for (auto& bands : state_) bands[b] = {0.0, 0.0};
        live_ = pending_;
        dirty_.store(false, std::memory_order_relaxed);
      }
    }
    if (!live_.on) return;
    const int chans = std::min(numChannels, static_cast<int>(state_.size()));
    const bool skipping = skipSwitch().load(std::memory_order_relaxed);
    for (int ch = 0; ch < chans; ++ch) {
      float* x = channels[ch];
      // A channel of silence through bands at rest stays silence.
      if (skipping && dsp::blockIsPlusZero(x, numFrames) && atRest(ch)) continue;
      for (int b = 0; b < live_.count; ++b) {
        if (!live_.active[static_cast<size_t>(b)]) continue;
        const auto& q = live_.bands[static_cast<size_t>(b)];
        auto& z = state_[static_cast<size_t>(ch)][static_cast<size_t>(b)];
        for (int i = 0; i < numFrames; ++i) {
          const double in = x[i];
          const double out = q.b0 * in + z[0];
          z[0] = q.b1 * in - q.a1 * out + z[1];
          z[1] = q.b2 * in - q.a2 * out;
          x[i] = static_cast<float>(out);
        }
      }
      if (live_.gain != 1.0f)
        for (int i = 0; i < numFrames; ++i) x[i] *= live_.gain;
    }
  }

  void reset() {
    for (auto& bands : state_)
      for (auto& z : bands) z = {0.0, 0.0};
  }

  // Tests only: the skip of silent channels off, to compare the output with
  // and without it.
  static void setSkipsForTest(bool on) { skipSwitch().store(on, std::memory_order_relaxed); }

private:
  static std::atomic<bool>& skipSwitch() {
    static std::atomic<bool> on{true};
    return on;
  }
  // Whether every band heard holds nothing on this channel: its memory is
  // zero and its b0 is not negative, so +0.0f in makes +0.0f out through the
  // bands and through the gain (a gain of zero or more), and the memory
  // stays zero. Bands passed over keep their memory and do not count.
  bool atRest(int ch) const {
    if (live_.gain < 0.0f) return false;
    const auto& bands = state_[static_cast<size_t>(ch)];
    for (int b = 0; b < live_.count; ++b) {
      if (!live_.active[static_cast<size_t>(b)]) continue;
      const auto& z = bands[static_cast<size_t>(b)];
      if (!(live_.bands[static_cast<size_t>(b)].b0 >= 0.0) || z[0] != 0.0 || z[1] != 0.0) return false;
    }
    return true;
  }
  std::mutex mutex_;
  std::atomic<bool> dirty_{false};
  Coefficients pending_, live_;
  // Filter memory for the channels this EQ is made for (#1396): an output's
  // two, or every device channel for the organ's own.
  std::vector<std::array<std::array<double, 2>, VoicingEqSettings::kMaxBands>> state_ =
      std::vector<std::array<std::array<double, 2>, VoicingEqSettings::kMaxBands>>(kMaxChannels);
};

}  // namespace mp
