// EQ bands of any number and type (#1439): each type's response against its
// analogue prototype, today's settings lines read unchanged, and the list of
// bands kept through a settings line and a preset.
#include "MpTest.h"
#include "../src/mp_audio/VoicingEq.h"
#include "../src/mp_audio/VoicingEqPresets.h"
#ifdef MP_TEST_HAS_AUDIO
#include "../src/mp_ui/EqBandStrip.h"
#endif

#include <cmath>
#include <string>

namespace {

using mp::EqBandType;
using mp::VoicingEqSettings;
using mp::test::Category;

constexpr double kRate = 48000.0;
constexpr double kPi = 3.14159265358979323846;

// One band of `type`, the EQ on.
VoicingEqSettings oneBand(EqBandType type, double hz, double db, double q) {
  VoicingEqSettings eq;
  eq.on = true;
  eq.count = 1;
  eq.type[0] = type;
  eq.hz[0] = hz;
  eq.bandsDb[0] = db;
  eq.q[0] = q;
  return eq;
}

// The cookbook's analogue prototype at the warped frequency: the bilinear
// transform with the band's frequency prewarped gives it exactly.
double formulaDb(EqBandType type, double hz, double db, double q, double f) {
  const double W = std::tan(kPi * f / kRate) / std::tan(kPi * hz / kRate);
  const double W2 = W * W;
  const double A = std::pow(10.0, db / 40.0);
  auto dB = [](double power) { return 10.0 * std::log10(power); };
  const double den = (1 - W2) * (1 - W2) + (W / q) * (W / q);
  switch (type) {
    case EqBandType::LowPass: return dB(1.0 / den);
    case EqBandType::HighPass: return dB(W2 * W2 / den);
    case EqBandType::Notch: return dB((1 - W2) * (1 - W2) / den);
    case EqBandType::Peak:
      return dB(((1 - W2) * (1 - W2) + (W * A / q) * (W * A / q)) /
                ((1 - W2) * (1 - W2) + (W / (A * q)) * (W / (A * q))));
    default: {
      const double slope = std::min(1.0, q / VoicingEqSettings::kDefaultQ);
      const double invQ = std::sqrt((A + 1 / A) * (1 / slope - 1) + 2);
      const double m = std::sqrt(A) * W * invQ;
      const double lo = (A - W2) * (A - W2) + m * m, hi = (1 - A * W2) * (1 - A * W2) + m * m;
      return type == EqBandType::LowShelf ? dB(A * A * lo / hi) : dB(A * A * hi / lo);
    }
  }
}

class EqBandTypesTest final : public mp::test::Test {
public:
  EqBandTypesTest() : Test("functional.eq.band-types", Category::Functional) {}
  void run() override {
    struct Case {
      EqBandType type;
      double hz, db, q;
    };
    const Case cases[] = {
        {EqBandType::Peak, 1000.0, 9.0, 4.0},       {EqBandType::Peak, 250.0, -24.0, 0.7},
        {EqBandType::Peak, 3000.0, 6.0, 20.0},      {EqBandType::LowShelf, 120.0, 10.0, 1.4},
        {EqBandType::LowShelf, 300.0, -8.0, 0.6},   {EqBandType::HighShelf, 6000.0, -12.0, 1.4},
        {EqBandType::HighShelf, 2500.0, 24.0, 0.9}, {EqBandType::LowPass, 5000.0, 0.0, 0.7071},
        {EqBandType::LowPass, 800.0, 0.0, 4.0},     {EqBandType::HighPass, 80.0, 0.0, 0.7071},
        {EqBandType::HighPass, 400.0, 0.0, 2.0},    {EqBandType::Notch, 1000.0, 0.0, 8.0},
        {EqBandType::Notch, 60.0, 0.0, 1.0},
    };
    for (const auto& c : cases) {
      const auto eq = oneBand(c.type, c.hz, c.db, c.q);
      double worst = 0.0;
      for (double f = 20.0; f < 20000.0; f *= 1.07) {
        const double want = formulaDb(c.type, c.hz, c.db, c.q, f);
        if (want < -80.0) continue;  // a notch's floor or a cut-off's stop band
        worst = std::max(worst, std::fabs(mp::VoicingEq::responseDb(eq, f, kRate) - want));
      }
      MP_CHECK(worst < 0.01, "type " + std::to_string(static_cast<int>(c.type)) + " at " + std::to_string(c.hz) +
                                 " Hz follows its formula; off by " + std::to_string(worst) + " dB");
    }
    // The landmarks a player knows each type by.
    MP_CHECK(std::fabs(mp::VoicingEq::responseDb(oneBand(EqBandType::LowPass, 2000, 0, 0.7071), 2000, kRate) + 3.01) <
                 0.02,
             "a Butterworth low pass is 3 dB down at its frequency");
    MP_CHECK(mp::VoicingEq::responseDb(oneBand(EqBandType::Notch, 1000, 0, 8), 1000, kRate) < -60.0,
             "a notch takes out its frequency");
    MP_CHECK(std::fabs(mp::VoicingEq::responseDb(oneBand(EqBandType::Peak, 1000, -24, 2), 1000, kRate) + 24.0) < 0.01,
             "a peak reaches 24 dB down");
    // A cut-off or a notch is heard whatever its gain; a peak at 0 dB is not.
    MP_CHECK(!oneBand(EqBandType::LowPass, 2000, 0, 0.7).flat(), "a low pass is not flat");
    MP_CHECK(oneBand(EqBandType::Peak, 2000, 0, 0.7).flat(), "a peak at 0 dB is flat");
  }
};
static EqBandTypesTest g_eqBandTypes;

class EqLegacyLinesTest final : public mp::test::Test {
public:
  EqLegacyLinesTest() : Test("functional.eq.legacy-lines", Category::Functional) {}
  void run() override {
    // Lines as today's version writes them: the bands as they come, and moved.
    const std::string plain = "1 -2 6 -4 3 -6 0 9 -3 0 5 -8";
    const std::string moved =
        "0 1.5 1 2 3 4 5 6 7 8 9 10 31.5 63 125 300 500 1500 2000 4000 8000 16000 1.4 1.4 1.4 0.7 1.4 4 1.4 1.4 1.4 1.4";
    for (const auto& line : {plain, moved}) {
      VoicingEqSettings eq;
      MP_CHECK(eq.fromLine(line), "today's line reads: " + line);
      MP_CHECK(eq.count == VoicingEqSettings::kBands && !eq.listed(), "ten bands of the types they come as");
      MP_CHECK(eq.toLine() == line, "written back the same: " + eq.toLine());
    }
    VoicingEqSettings eq;
    eq.fromLine(moved);
    MP_CHECK(eq.type[0] == EqBandType::LowShelf && eq.type[5] == EqBandType::Peak &&
                 eq.type[9] == EqBandType::HighShelf && eq.hz[5] == 1500.0 && eq.q[3] == 0.7 && eq.bandsDb[9] == 10.0,
             "the bands, frequencies and widths kept");
    // Today's response for today's line: the shelves and peaks it drew.
    VoicingEqSettings asCome;
    asCome.fromLine(plain);
    double worst = 0.0;
    for (double f = 20.0; f < 20000.0; f *= 1.1) {
      double want = 0.0;
      for (int b = 0; b < VoicingEqSettings::kBands; ++b) {
        const auto i = static_cast<size_t>(b);
        if (asCome.bandsDb[i] != 0.0)
          want += formulaDb(VoicingEqSettings::defaultType(b), asCome.hz[i], asCome.bandsDb[i], asCome.q[i], f);
      }
      worst = std::max(worst, std::fabs(mp::VoicingEq::responseDb(asCome, f, kRate) - want - asCome.gainDb));
    }
    MP_CHECK(worst < 0.01, "today's curve unchanged; off by " + std::to_string(worst) + " dB");
    // A preset of the player's, as today's file keeps it.
    mp::VoicingEqPresets presets;
    MP_CHECK(presets.readLine("101 -1 0 0 1 2 3 0 0 0 -2 -3 Warm hall"), "today's preset reads");
    MP_CHECK(presets.readShapeLine(
                 "101 31.5 63 125 250 700 1000 2000 4000 8000 16000 1.4 1.4 1.4 1.4 2 1.4 1.4 1.4 1.4 1.4"),
             "its shape reads");
    const auto lines = presets.toLines();
    MP_CHECK(lines.size() == 3 && lines[0] == "eqpreset 101 -1 0 0 1 2 3 0 0 0 -2 -3 Warm hall" &&
                 lines[1] == "eqpresetshape 101 31.5 63 125 250 700 1000 2000 4000 8000 16000 1.4 1.4 1.4 1.4 2 1.4 "
                             "1.4 1.4 1.4 1.4",
             "the preset written back the same: " + (lines.empty() ? std::string() : lines[0]));
  }
};
static EqLegacyLinesTest g_eqLegacyLines;

class EqBandListTest final : public mp::test::Test {
public:
  EqBandListTest() : Test("functional.eq.band-list", Category::Functional) {}
  void run() override {
    VoicingEqSettings eq;
    eq.on = true;
    eq.gainDb = -1.0;
    while (eq.addBand()) {
    }
    MP_CHECK(eq.count == VoicingEqSettings::kMaxBands, "bands added to 32");
    eq.type[10] = EqBandType::HighPass;
    eq.hz[10] = 35.0;
    eq.q[10] = 0.7071;
    eq.type[11] = EqBandType::Notch;
    eq.hz[11] = 50.0;
    eq.q[11] = 12.0;
    eq.type[31] = EqBandType::LowPass;
    eq.hz[31] = 18000.0;
    eq.bandsDb[12] = 23.5;
    eq.q[12] = 20.0;
    VoicingEqSettings back;
    MP_CHECK(back.fromLine(eq.toLine()), "the line with its list reads");
    MP_CHECK(back.count == 32 && back.sameShape(eq) && back.bandsDb == eq.bandsDb && back.gainDb == eq.gainDb,
             "every band back, of its type: " + eq.toLine());
    // Taken out: the ones after move up; one band always stays.
    MP_CHECK(back.removeBand(10) && back.count == 31 && back.type[10] == EqBandType::Notch, "a band taken out");
    while (back.removeBand(0)) {
    }
    MP_CHECK(back.count == 1, "one band stays");
    VoicingEqSettings one;
    MP_CHECK(one.fromLine(back.toLine()) && one.count == 1 && one.type[0] == back.type[0], "a list of one reads");
    // The version before reads the ten before the list and stops there.
    std::istringstream old(eq.toLine());
    int on = 0;
    double v = 0.0;
    old >> on;
    int numbers = 0;
    while (numbers < 31 && old >> v) ++numbers;
    MP_CHECK(numbers == 31, "the ten bands, gain, frequencies and widths lead the line");
    // Out of range values are brought in.
    VoicingEqSettings wild;
    MP_CHECK(wild.fromLine("1 0 0 0 0 0 0 0 0 0 0 0 31.5 63 125 250 500 1000 2000 4000 8000 16000 "
                           "1.4 1.4 1.4 1.4 1.4 1.4 1.4 1.4 1.4 1.4 list 2 9 5 99 40 3 30000 0.01 -40"),
             "a wild list reads");
    MP_CHECK(wild.count == 2 && wild.type[0] == EqBandType::Peak && wild.q[0] == VoicingEqSettings::kMaxQ &&
                 wild.bandsDb[0] == VoicingEqSettings::kMaxDb && wild.hz[1] == VoicingEqSettings::kMaxHz &&
                 wild.q[1] == VoicingEqSettings::kMinQ && wild.bandsDb[1] == -VoicingEqSettings::kMaxDb,
             "its values brought in");
    // A preset keeps its list too.
    mp::VoicingEqPresets presets;
    const int id = presets.add("Room", eq);
    mp::VoicingEqPresets again;
    for (const auto& line : presets.toLines()) {
      const auto key = line.substr(0, line.find(' '));
      const auto value = line.substr(line.find(' ') + 1);
      if (key == "eqpreset") again.readLine(value);
      else if (key == "eqpresetshape") again.readShapeLine(value);
    }
    MP_CHECK(again.matching(eq) == id, "the preset of 32 bands back as it was");
  }
};
static EqBandListTest g_eqBandList;

// A band taken out of the sound and put back starts at rest.
class EqBandAtRestTest final : public mp::test::Test {
public:
  EqBandAtRestTest() : Test("functional.eq.band-at-rest", Category::Functional) {}
  void run() override {
    VoicingEqSettings with;
    with.on = true;
    with.count = 2;
    with.hz[0] = 1000.0;
    with.bandsDb[0] = 3.0;
    with.hz[1] = 40.0;
    with.bandsDb[1] = 18.0;
    with.q[1] = 8.0;
    VoicingEqSettings without = with;
    without.bandsDb[1] = 0.0;

    mp::VoicingEq eq;
    std::array<float, 480> block{};
    float* channels[] = {block.data()};
    int at = 0;
    const auto run = [&](const VoicingEqSettings& set, bool tone, int blocks) {
      eq.configure(set, kRate);
      float most = 0.0f;
      for (int k = 0; k < blocks; ++k) {
        for (float& x : block) x = tone ? static_cast<float>(0.5 * std::sin(2.0 * kPi * 40.0 * at++ / kRate)) : 0.0f;
        eq.process(channels, 1, static_cast<int>(block.size()));
        for (const float x : block) most = std::max(most, std::abs(x));
      }
      return most;
    };
    MP_CHECK(run(with, true, 100) > 0.5f, "the band is heard");
    run(without, false, 200);
    const float left = run(with, false, 1);
    MP_CHECK(left < 1.0e-6f, "put back in a silence it stays silent: " + std::to_string(left));
  }
};
static EqBandAtRestTest g_eqBandAtRest;

#ifdef MP_TEST_HAS_AUDIO
// The only band of an EQ stays: its list does not offer to take it out.
class EqOnlyBandTest final : public mp::test::Test {
public:
  EqOnlyBandTest() : Test("functional.eq.only-band-stays", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    mp::EqBandStrip strip({-12.0, 0.0, 12.0}, juce::Colours::orange);
    juce::ComboBox* type = nullptr;
    for (auto* c : strip.getChildren())
      if (auto* box = dynamic_cast<juce::ComboBox*>(c); box != nullptr && type == nullptr) type = box;
    MP_CHECK(type != nullptr, "the first band's type");
    if (type == nullptr) return;
    const auto removable = [type] { return type->isItemEnabled(mp::EqBandStrip::kRemove); };
    auto eq = oneBand(EqBandType::Notch, 1000.0, 0.0, 2.0);
    strip.show(eq);
    MP_CHECK(!removable(), "the only band is not taken out");
    eq.addBand();
    strip.show(eq);
    MP_CHECK(removable(), "one of two is");
    type->setSelectedId(mp::EqBandStrip::kRemove, juce::sendNotificationSync);
    MP_CHECK(strip.read().count == 1 && !removable(), "and the other stays");
  }
};
static EqOnlyBandTest g_eqOnlyBand;
#endif

}  // namespace
