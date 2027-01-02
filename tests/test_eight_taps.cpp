// A frame between two of a sample's made from eight of them (simd::Taps): the
// same bits from every vector unit as from the plain formula, at every step,
// place, length and format a voice reads with; nothing read outside the frames
// held; and a partial up to 14 kHz left as it is, where four taps add a hiss.
#include "MpTest.h"
#include "../src/mp_sampler/SimdRun.h"
#include "../src/mp_sampler/VoiceEngine.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

namespace {

using mp::test::Category;

// The same numbers on every machine.
struct Dice {
  uint32_t seed = 20261225u;
  uint32_t next() {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
  }
  double unit() { return static_cast<double>(next()) / 4294967296.0; }
  int upTo(int n) { return static_cast<int>(next() % static_cast<uint32_t>(n)); }
};

// Noise in a block of exactly the frames held: a memory checker sees any read
// past them.
template <typename T>
struct Held {
  std::unique_ptr<T[]> data;
  int frames = 0, channels = 1;
  Held(int n, int ch, Dice& dice) : frames(n), channels(ch) {
    const auto values = static_cast<size_t>(n) * static_cast<size_t>(ch);
    if constexpr (std::is_same_v<T, mp::Pcm20>) {
      data = std::make_unique<T[]>(mp::pcm20Bytes(values));
      for (size_t i = 0; i < values; ++i)
        mp::pcm20Put(data.get(), i, static_cast<int32_t>((dice.unit() * 2.0 - 1.0) * 500000.0));
    } else {
      data = std::make_unique<T[]>(values);
      for (size_t i = 0; i < values; ++i) {
        const double v = dice.unit() * 2.0 - 1.0;
        if constexpr (std::is_same_v<T, mp::Pcm24>) {
          const auto x = static_cast<int32_t>(v * 8000000.0);
          data[i].b[0] = static_cast<unsigned char>(x & 0xff);
          data[i].b[1] = static_cast<unsigned char>((x >> 8) & 0xff);
          data[i].b[2] = static_cast<unsigned char>((x >> 16) & 0xff);
        } else if constexpr (std::is_same_v<T, int16_t>) {
          data[i] = static_cast<int16_t>(v * 32000.0);
        } else {
          data[i] = static_cast<float>(v);
        }
      }
    }
  }
  float at(int64_t frame, int ch) const {
    if (frame < 0) return 0.0f;  // silence before the sample
    if (frame >= frames) return std::numeric_limits<float>::quiet_NaN();
    const auto i = static_cast<size_t>(frame * channels + ch);
    if constexpr (std::is_same_v<T, mp::Pcm20>) return static_cast<float>(mp::pcm20At(data.get(), i));
    else return static_cast<float>(data[i]);
  }
};

struct Case {
  int frames = 0, outputs = 2;
  double cursor = 0.0, ratio = 1.0, grow = 0.0;
  int64_t base = 0;
};

// The run by the formula, a frame at a time.
template <typename T>
std::vector<float> plain(const Held<T>& s, const Case& c, const std::vector<float>& envs) {
  std::vector<float> out(static_cast<size_t>(c.outputs) * 700, 0.01f);
  const bool stored = c.grow == 0.0 && c.ratio == 1.0 && c.cursor == std::floor(c.cursor);
  for (int j = 0; j < c.frames; ++j) {
    const double p = mp::simd::sweepAt(c.cursor, c.ratio, c.grow, j);
    const auto k = static_cast<int64_t>(p);
    const auto t = static_cast<float>(p - static_cast<double>(k));
    for (int ch = 0; ch < c.outputs; ++ch) {
      const int from = std::min(ch, s.channels - 1);
      float x[8];
      for (int m = 0; m < 8; ++m) x[m] = s.at(k - c.base - 3 + m, from);
      out[static_cast<size_t>(ch) * 700 + 5 + static_cast<size_t>(j)] +=
          (stored ? x[3] : mp::simd::eightTaps(x, t)) * envs[static_cast<size_t>(j)];
    }
  }
  return out;
}

template <typename T>
std::vector<float> run(mp::simd::Isa isa, const Held<T>& s, const Case& c, const std::vector<float>& envs,
                       double* end) {
  std::vector<float> out(static_cast<size_t>(c.outputs) * 700, 0.01f);
  std::vector<float*> planes;
  for (int ch = 0; ch < c.outputs; ++ch) planes.push_back(out.data() + ch * 700);
  *end = mp::simd::renderRunSweep(isa, s.data.get(), s.channels, c.cursor, c.ratio, c.grow, envs.data(),
                                  planes.data(), c.outputs, 5, c.frames, c.base, mp::simd::Taps::Eight);
  return out;
}

template <typename T>
std::string sameEverywhere(const char* name, int channels, Dice& dice, int* runs) {
  constexpr int kHeld = 1500;
  const Held<T> s(kHeld, channels, dice);
  std::vector<mp::simd::Isa> units = {mp::simd::Isa::None};
  for (const auto isa : mp::simd::available()) units.push_back(isa);
  for (int n = 0; n < 700; ++n) {
    Case c;
    c.frames = 1 + dice.upTo(n % 5 == 0 ? 600 : 70);
    c.outputs = 1 + n % 3;
    // Near the recorded pitch, as organ pipes are; at another rate; far off.
    const double r = dice.unit();
    c.ratio = mp::simd::onGrid(n % 4 == 0 ? 1.0 : n % 4 == 1 ? 1.0 + (r - 0.5) * 0.06 : n % 4 == 2 ? 0.45 + r * 0.6 : 0.5 + r * 2.5);
    c.grow = n % 3 == 0 ? 0.0 : mp::simd::growOnGrid((dice.unit() - 0.5) * 0.02 / c.frames);
    c.base = n % 6 == 0 ? 1000000 : 0;
    // From the first position a run may read at to the last one.
    const double span = mp::simd::sweepAt(0.0, c.ratio, c.grow, c.frames - 1);
    const double first = c.base > 0 ? 3.0 : 1.0;
    const double room = static_cast<double>(kHeld - mp::simd::kRunMargin) - 1.0e-6 - span - first;
    if (room <= 0.0) continue;
    const double place = n % 7 == 0 ? 0.0 : n % 7 == 1 ? 1.0 : dice.unit();
    double at = first + place * room;
    if (n % 9 == 0) at = std::floor(at);
    // On the grid, and still short of the last position.
    c.cursor = std::floor((static_cast<double>(c.base) + at) * 268435456.0) / 268435456.0;
    std::vector<float> envs(static_cast<size_t>(c.frames));
    for (auto& e : envs) e = static_cast<float>(dice.unit());
    const std::vector<float> want = plain(s, c, envs);
    for (const auto isa : units) {
      double end = 0.0;
      const std::vector<float> got = run(isa, s, c, envs, &end);
      ++*runs;
      const std::string what = std::string(name) + " " + std::to_string(channels) + "ch " + mp::simd::isaName(isa) +
                               ", " + std::to_string(c.frames) + " frames at " + std::to_string(c.cursor) +
                               " by " + std::to_string(c.ratio);
      if (end != mp::simd::sweepAt(c.cursor, c.ratio, c.grow, c.frames)) return what + ": the run ends elsewhere";
      for (size_t i = 0; i < got.size(); ++i)
        if (!(got[i] == want[i]))
          return what + ": output " + std::to_string(i / 700) + " frame " + std::to_string(static_cast<int>(i % 700) - 5) +
                 " is " + std::to_string(got[i]) + ", the formula gives " + std::to_string(want[i]);
    }
  }
  return {};
}

class EightTapsUnitsTest final : public mp::test::Test {
public:
  EightTapsUnitsTest() : Test("functional.voice.eight-taps-units", Category::Functional) {}
  void run() override {
    Dice dice;
    int runs = 0;
    for (int channels = 1; channels <= 2; ++channels) {
      std::string f = sameEverywhere<float>("float", channels, dice, &runs);
      MP_CHECK(f.empty(), f);
      f = sameEverywhere<int16_t>("16-bit", channels, dice, &runs);
      MP_CHECK(f.empty(), f);
      f = sameEverywhere<mp::Pcm24>("24-bit", channels, dice, &runs);
      MP_CHECK(f.empty(), f);
      f = sameEverywhere<mp::Pcm20>("20-bit", channels, dice, &runs);
      MP_CHECK(f.empty(), f);
    }
    std::printf("        %d runs, the same to the bit as the formula\n", runs);
    MP_CHECK(runs > 8000, "enough runs compared");
    // A constant keeps its level at every fraction.
    float worst = 0.0f;
    const float ones[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    for (int i = 0; i <= 1000; ++i)
      worst = std::max(worst, std::fabs(mp::simd::eightTaps(ones, static_cast<float>(i) / 1000.0f) - 1.0f));
    MP_CHECK(worst < 1.0e-6f, "a constant keeps its level at every fraction");
  }
};
static EightTapsUnitsTest g_eightTapsUnits;

// One partial read three thousandths fast, so its positions pass over every
// fraction: what is in the output beside the partial, and the partial's level.
class EightTapsSoundTest final : public mp::test::Test {
public:
  EightTapsSoundTest() : Test("functional.voice.eight-taps-sound", Category::Functional) {}

  struct Read {
    double beside = 0.0;  // dB under the partial
    double level = 0.0;   // dB from the partial's own
  };
  static Read partial(double hz, mp::simd::Taps taps) {
    constexpr int kFrames = 24000;
    constexpr double kTurn = 2.0 * 3.14159265358979323846 / 48000.0;
    std::vector<float> s(kFrames + 200), l(kFrames), r(kFrames), envs(kFrames, 1.0f);
    for (size_t i = 0; i < s.size(); ++i) s[i] = static_cast<float>(std::sin(kTurn * hz * static_cast<double>(i)));
    float* out[2] = {l.data(), r.data()};
    const double ratio = mp::simd::onGrid(1.003);
    mp::simd::renderRunSweep(mp::simd::detect(), s.data(), 1, 10.0, ratio, 0.0, envs.data(), out, 2, 0, kFrames, 0, taps);
    double ss = 0, cc = 0, sc = 0, ys = 0, yc = 0;
    for (int j = 0; j < kFrames; ++j) {
      const double a = kTurn * hz * (10.0 + j * ratio), u = std::sin(a), v = std::cos(a);
      ss += u * u;
      cc += v * v;
      sc += u * v;
      ys += l[static_cast<size_t>(j)] * u;
      yc += l[static_cast<size_t>(j)] * v;
    }
    const double det = ss * cc - sc * sc, p = (ys * cc - yc * sc) / det, q = (yc * ss - ys * sc) / det;
    double other = 0.0, own = 0.0;
    for (int j = 0; j < kFrames; ++j) {
      const double a = kTurn * hz * (10.0 + j * ratio), fit = p * std::sin(a) + q * std::cos(a);
      own += fit * fit;
      other += (l[static_cast<size_t>(j)] - fit) * (l[static_cast<size_t>(j)] - fit);
    }
    return {10.0 * std::log10(other / own + 1.0e-30), 10.0 * std::log10(p * p + q * q)};
  }

  void run() override {
    struct Row {
      double hz, most;
    };
    for (const Row row : {Row{1000, -95}, Row{4000, -85}, Row{6000, -70}, Row{8000, -68}, Row{10000, -59}, Row{12000, -53}, Row{14000, -46}}) {
      const Read four = partial(row.hz, mp::simd::Taps::Four), eight = partial(row.hz, mp::simd::Taps::Eight);
      std::printf("        %5.0f Hz: beside it %.1f dB from four taps, %.1f dB from eight; its level %+.2f and %+.2f dB\n",
                  row.hz, four.beside, eight.beside, four.level, eight.level);
      const std::string what = std::to_string(static_cast<int>(row.hz)) + " Hz";
      MP_CHECK(eight.beside < row.most, what + ": what eight taps add stays under " + std::to_string(row.most) + " dB");
      MP_CHECK(eight.beside < four.beside - 8.0, what + ": less than what four add");
      MP_CHECK(std::fabs(eight.level) < 0.1, what + ": eight taps keep its level");
    }
  }
};
static EightTapsSoundTest g_eightTapsSound;

} // namespace
