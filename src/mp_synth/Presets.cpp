#include "Presets.h"

#include "SynthData.h"

#include <juce_core/juce_core.h>

#include <algorithm>

namespace mp::synth {
namespace {

std::string word(const juce::var& o, const char* key, const char* fallback = "") {
  return o.getProperty(key, fallback).toString().toStdString();
}
double number(const juce::var& o, const char* key, double fallback) {
  const auto v = o.getProperty(key, juce::var());
  return v.isVoid() ? fallback : static_cast<double>(v);
}

struct VoicingKey {
  const char* name;
  float Voicing::*field;
  float neutral;
};
constexpr VoicingKey kVoicingKeys[] = {
    {"levelDb", &Voicing::levelDb, 0.0f},  {"tiltDb", &Voicing::tiltDb, 0.0f},   {"evenDb", &Voicing::evenDb, 0.0f},
    {"attack", &Voicing::attack, 1.0f},    {"chiffDb", &Voicing::chiffDb, 0.0f}, {"windDb", &Voicing::windDb, 0.0f},
    {"release", &Voicing::release, 1.0f},  {"celesteCents", &Voicing::celesteCents, 0.0f},
};

RankSpec readRank(const juce::var& v) {
  RankSpec r;
  r.type = word(v, "type", "Principal");
  r.feet = word(v, "feet", "8");
  r.breaks = word(v, "breaks");
  for (const auto& k : kVoicingKeys) r.voicing.*(k.field) = static_cast<float>(number(v, k.name, k.neutral));
  if (!(r.voicing.attack > 0.0f)) r.voicing.attack = 1.0f;
  if (!(r.voicing.release > 0.0f)) r.voicing.release = 1.0f;
  r.voicing.harmonics = std::clamp(static_cast<int>(number(v, "harmonics", 0)), 0, kMaxHarmonics);
  return r;
}

PresetStop readStop(const juce::var& v) {
  PresetStop s;
  s.name = word(v, "name");
  s.from = std::clamp(static_cast<int>(number(v, "from", 0)), 0, 127);
  if (const auto* ranks = v.getProperty("ranks", juce::var()).getArray())
    for (const auto& r : *ranks) s.ranks.push_back(readRank(r));
  return s;
}

}  // namespace

double RankSpec::feetAt(int key) const { return mp::feetAt(feet, breaks, key); }

const std::vector<PresetOrgan>& presets() {
  static const auto all = [] {
    std::vector<PresetOrgan> out;
    const auto root = juce::JSON::parse(juce::String::fromUTF8(SynthData::divisions_json, SynthData::divisions_jsonSize));
    if (const auto* organs = root.getProperty("organs", juce::var()).getArray())
      for (const auto& o : *organs) {
        PresetOrgan organ;
        organ.name = word(o, "name");
        organ.style = word(o, "style");
        if (const auto* list = o.getProperty("panels", juce::var()).getArray())
          for (const auto& p : *list) {
            PresetPanel panel;
            panel.name = word(p, "name");
            panel.pedal = static_cast<bool>(p.getProperty("pedal", false));
            if (const auto* stops = p.getProperty("stops", juce::var()).getArray())
              for (const auto& s : *stops) panel.stops.push_back(readStop(s));
            organ.panels.push_back(std::move(panel));
          }
        out.push_back(std::move(organ));
      }
    return out;
  }();
  return all;
}

}  // namespace mp::synth
