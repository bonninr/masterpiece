#include "Sound.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace composite {

const std::vector<ElementInfo>& elements() {
  using E = Element;
  static const std::vector<ElementInfo> all{
      {E::Harmonics, "harmonics", "Upper harmonics", "Tone", "dB", -12, 12, 0.1, "The third harmonic and those above it, against the first two"},
      {E::Treble, "treble", "Treble", "Tone", "dB", -12, 12, 0.1, "All above the treble frequency, up or down"},
      {E::TrebleFrom, "treble-from", "Treble frequency", "Tone", "%", -75, 300, 1, "Moves the frequency where the treble begins, from the recorded one (usually 2 kHz)"},
      {E::TrebleWidth, "treble-width", "Treble slope", "Tone", "%", -75, 300, 1, "How gradually the treble begins"},
      {E::ReleaseLevel, "release-level", "Release level", "Release", "dB", -24, 12, 0.1, "The room after the key: louder or softer than recorded"},
      {E::ReleaseDecay, "release-decay", "Release decay", "Release", "dB/s", 0, 120, 0.5, "Makes the room die away faster, so that a large church and a small one end together"},
      {E::ReleaseBlend, "release-blend", "Release crossfade", "Release", "ms", -200, 300, 1, "How long the sustain fades into the release"},
      {E::TremulantLevel, "tremulant-level", "Tremulant, level", "Tremulant", "%", -100, 300, 1, "How far the tremulant moves the level"},
      {E::TremulantPitch, "tremulant-pitch", "Tremulant, pitch", "Tremulant", "%", -100, 300, 1, "How far the tremulant moves the pitch"},
      {E::TremulantWander, "tremulant-wander", "Tremulant, wander", "Tremulant", "points", -50, 50, 0.5, "How unevenly each pipe follows the tremulant"},
      {E::TremulantHarmonics, "tremulant-harmonics", "Tremulant, harmonics", "Tremulant", "dB", -12, 12, 0.1, "How far the tremulant moves the third harmonic", false, false},
      {E::WindLevel, "wind-level", "Wind, level", "Wind", "%", -100, 300, 1, "How far the wind moves the level", true},
      {E::WindPitch, "wind-pitch", "Wind, pitch", "Wind", "%", -100, 300, 1, "How far the wind moves the pitch", true},
      {E::WindHarmonics, "wind-harmonics", "Wind, brightness", "Wind", "%", -100, 300, 1, "How much duller the pipe gets as its wind falls", true},
      {E::WindThirdHarmonic, "wind-third-harmonic", "Wind, third harmonic", "Wind", "dB", -12, 12, 0.1, "How far the wind moves the third harmonic", true, false},
      {E::AirFlow, "air-flow", "Air it draws", "Wind", "%", -100, 300, 1, "How much wind the pipe takes from its chest", true},
      {E::WindDrift, "wind-drift", "Wind, wander", "Wind", "points", -50, 50, 0.5, "How unevenly the pipe draws its wind", true},
      {E::Touch, "touch", "Touch", "Touch", "dB", -24, 24, 0.5, "How much softer the pipe is under the softest touch"},
      {E::TuningError, "tuning-error", "Tuning, at random", "Touch", "ct", 0, 20, 0.1, "The largest error of tuning a pipe can have, another for each pipe"},
  };
  return all;
}

const ElementInfo& info(Element e) {
  const auto& all = elements();
  return *std::find_if(all.begin(), all.end(), [&](const ElementInfo& i) { return i.id == e; });
}

void Sound::set(Element e, double v) {
  if (!std::isfinite(v)) return;
  if (std::abs(v) < 0.0005) values_.erase(e);
  else values_[e] = v;
}

void Sound::add(const Sound& o) {
  for (const auto& [e, v] : o.values_) set(e, get(e) + v);
}

void Sound::take(const Sound& o, const std::string& group) {
  for (const ElementInfo& i : elements())
    if (group.empty() || group == i.group) set(i.id, o.get(i.id));
}

std::string Sound::text() const {
  std::string out;
  for (const auto& [e, v] : values_) {
    char t[80];
    std::snprintf(t, sizeof t, "%s%s=%.3f", out.empty() ? "" : " ", info(e).key, v);
    out += t;
  }
  return out;
}

Sound Sound::read(const std::string& text) {
  Sound s;
  std::istringstream in(text);
  for (std::string word; in >> word;) {
    const size_t eq = word.find('=');
    if (eq == std::string::npos) continue;
    for (const ElementInfo& i : elements())
      if (word.compare(0, eq, i.key) == 0) s.set(i.id, std::clamp(std::strtod(word.c_str() + eq + 1, nullptr), i.lowest, i.highest));
  }
  return s;
}

namespace {

std::string written(double v) {
  char b[40];
  std::snprintf(b, sizeof b, "%.6g", v);
  return b;
}

constexpr const char* kPipe = "Pipe_SoundEngine01";
constexpr const char* kLayer = "Pipe_SoundEngine01_Layer";
constexpr const char* kRelease = "Pipe_SoundEngine01_ReleaseSample";

void plus(Row& row, const Column& c, double by, double own) {
  if (by != 0.0) c.set(row, written(c.number(row, own) + by));
}
// `by` percent more of it.
void times(Row& row, const Column& c, double by, double own) {
  if (by != 0.0) c.set(row, written(c.number(row, own) * std::max(0.0, 1.0 + by / 100.0)));
}

// A wander: its size in points, with the walk of most sets where the row has
// none switched on.
struct Walk {
  Column on, accel, damping, fn, most;
};
void wander(Row& row, const Walk& w, double by, const char* accel, const char* damping, const char* fn) {
  if (by == 0.0) return;
  const std::string is = w.on.text(row);
  const bool had = !is.empty() && (is.front() == 'Y' || is.front() == 'y');
  const double most = std::clamp((had ? w.most.number(row, 0.0) : 0.0) + by, 0.0, 100.0);
  if (!had && most <= 0.0) return;
  if (!had) {
    w.accel.set(row, accel);
    w.damping.set(row, damping);
    w.fn.set(row, fn);
  }
  w.on.set(row, most > 0.0 ? "Y" : "N");
  w.most.set(row, written(most));
}

}  // namespace

void shape(const Sound& s, Row& pipe) {
  if (s.plain()) return;
  static const Column flow = column(kPipe, "WindSupply_MassFlowRateKilogramsPerSecAtReferencePressureDiff"),
                      cents = column(kPipe, "Pitch_Tempered_RandomTuningError_MaxDetuningPctSemitones"),
                      hertz = column(kPipe, "Pitch_Tempered_RandomTuningError_MaxDetuningHz");
  static const auto walk = [](const std::string& of, const char* on, const char* most) {
    return Walk{column(kPipe, of + on), column(kPipe, of + "PositiveAcceleratingCoeff"), column(kPipe, of + "PositiveDampingCoeff"),
                column(kPipe, of + "IndexGeneratingProbabilityFn"), column(kPipe, of + most)};
  };
  static const Walk tremulant = walk("TremulantDepthRandomisation_", "RandomiseTremDepth", "MaxDepthFluctuationPct"),
                    wind = walk("WindSupply_FlowRandomisation_", "RandomiseFlow", "MaxFlowFluctuationPct");
  times(pipe, flow, s.get(Element::AirFlow), 0.0);
  wander(pipe, tremulant, s.get(Element::TremulantWander), "44", "5", "50");
  wander(pipe, wind, s.get(Element::WindDrift), "200", "7", "500");
  if (const double by = s.get(Element::TuningError); by != 0.0) {
    // Both limits bound the error. A pipe that states neither takes the
    // cents, and a limit in hertz that never rules.
    const double was = hertz.number(pipe, 0.0) > 0.0 ? cents.number(pipe, 0.0) : 0.0;
    if (was <= 0.0 || was > 100.0) hertz.set(pipe, was > 100.0 ? written(hertz.number(pipe, 0.0) + by * 0.15) : std::string("50"));
    if (was <= 100.0) cents.set(pipe, written(was + by));
  }
}

void shapeLayer(const Sound& s, Row& layer) {
  if (s.plain()) return;
  static const Column harmonics = column(kLayer, "HarmonicShaping_ThirdAndUpperHarmonicsLevelAdjustDecibels"),
                      treble = column(kLayer, "VoicingEQ01_HighFrequencyBoostDecibels"),
                      from = column(kLayer, "VoicingEQ01_TransitionFrequencyKHertz"),
                      width = column(kLayer, "VoicingEQ01_TransitionWidthAsPercentOfTransitionFrequency"),
                      tremulantPitch = column(kLayer, "PitchLvl_TremulantModDepthAdjustPercent"),
                      windPitch = column(kLayer, "PitchLvl_WindModelModDepthAdjustPercent"),
                      windHarmonics = column(kLayer, "HarmonicShaping_ThirdAndUpperHarmonicsAttnAtThisFlowRateDecibls"),
                      tremulantThird = column(kLayer, "HarmonicShaping_TremulantModDepthAdjustDecibelsAtThirdHarmonic"),
                      windThird = column(kLayer, "HarmonicShaping_WindModelModDepthAdjustDecibelsAtThirdHarmonic"),
                      touch = column(kLayer, "AmpLvl_VelocitySensitivityMaxAttenuationDecibels"),
                      releaseLevel = column(kLayer, "MasterpieceReleaseLevelDecibels"),
                      releaseDecay = column(kLayer, "MasterpieceReleaseDecayDecibelsPerSecond");
  // Percentages from version 5 on, the one the compiler writes.
  static const Column tremulantLevel{nameId("AmpLvl_TremulantModDepthAdjustPercent"), nameId("p")},
                      windLevel{nameId("AmpLvl_WindModelModDepthAdjustPercent"), nameId("n")};
  plus(layer, harmonics, s.get(Element::Harmonics), 0.0);
  plus(layer, treble, s.get(Element::Treble), 0.0);
  times(layer, from, s.get(Element::TrebleFrom), 2.0);
  times(layer, width, s.get(Element::TrebleWidth), 100.0);
  times(layer, tremulantLevel, s.get(Element::TremulantLevel), 100.0);
  times(layer, tremulantPitch, s.get(Element::TremulantPitch), 100.0);
  times(layer, windLevel, s.get(Element::WindLevel), 100.0);
  times(layer, windPitch, s.get(Element::WindPitch), 100.0);
  times(layer, windHarmonics, s.get(Element::WindHarmonics), 2.0);
  plus(layer, tremulantThird, s.get(Element::TremulantHarmonics), 0.0);
  plus(layer, windThird, s.get(Element::WindThirdHarmonic), 0.0);
  // Sets write it with either sign; its size is what counts.
  if (const double by = s.get(Element::Touch); by != 0.0) touch.set(layer, written(-std::max(0.0, std::abs(touch.number(layer, 0.0)) + by)));
  plus(layer, releaseLevel, s.get(Element::ReleaseLevel), 0.0);
  if (const double by = s.get(Element::ReleaseDecay); by != 0.0) releaseDecay.set(layer, written(std::max(0.0, releaseDecay.number(layer, 0.0) + by)));
}

void shapeRelease(const Sound& s, Row& release, int note) {
  static const Column blend = column(kRelease, "ReleaseCrossfadeLengthMs");
  const double by = s.get(Element::ReleaseBlend);
  if (by == 0.0) return;
  // Left out: 45 ms in a compact row; in a full one, by the pipe's note, as
  // Masterpiece's loader reads it.
  double own = blend.number(release, -1.0);
  if (own < 0.0)
    own = release.compact ? 45.0 : note <= 0 || note >= 133 ? 46.0 : note < 42 ? 184.0 : note > 86 ? 6.0 : 184.0 - std::floor((note - 42) / 44.0 * 178.0);
  blend.set(release, written(std::max(0.0, own + by)));
}

}  // namespace composite
