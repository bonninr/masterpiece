#include "Recipes.h"

#include "OrganEar.h"

#include "../mp_core/OrganEdits.h"

#include <algorithm>
#include <cmath>

namespace mp::synth {
namespace {

juce::String utf8(const std::string& s) { return juce::String::fromUTF8(s.c_str(), static_cast<int>(s.size())); }

struct Key {
  const char* name;
  float Voicing::*field;
  float neutral, lowest, highest, step;
};
constexpr Key kKeys[] = {
    {"LevelDb", &Voicing::levelDb, 0.0f, -60.0f, 40.0f, 0.5f},
    {"TiltDb", &Voicing::tiltDb, 0.0f, -6.0f, 6.0f, 0.1f},
    {"EvenDb", &Voicing::evenDb, 0.0f, -18.0f, 18.0f, 0.5f},
    {"CelesteCents", &Voicing::celesteCents, 0.0f, -20.0f, 20.0f, 0.5f},
    {"Attack", &Voicing::attack, 1.0f, 0.25f, 4.0f, 0.05f},
    {"ChiffDb", &Voicing::chiffDb, 0.0f, -24.0f, 24.0f, 0.5f},
    {"WindDb", &Voicing::windDb, 0.0f, -24.0f, 24.0f, 0.5f},
    {"Release", &Voicing::release, 1.0f, 0.25f, 4.0f, 0.05f},
};

std::string written(double v) {
  auto s = juce::String(v, 3);
  while (s.endsWithChar('0')) s = s.dropLastCharacters(1);
  return (s.endsWithChar('.') ? s.dropLastCharacters(1) : s).toStdString();
}

// "north-german" reads "North German".
juce::String styleName(const std::string& key) {
  auto words = juce::StringArray::fromTokens(utf8(key), "-", "");
  for (auto& w : words) w = w.substring(0, 1).toUpperCase() + w.substring(1);
  return words.joinIntoString(" ");
}

}  // namespace

RecipeRank rankOf(const Recipe& recipe) {
  RecipeRank out;
  const auto text = [&](const char* key, std::string& to) {
    if (const auto* v = recipeValue(recipe, key)) to = *v;
  };
  text("StopType", out.rank.type);
  // A file written by hand may call the kind by another of its names.
  if (!out.rank.type.empty() && !StopTypes::get().known(out.rank.type)) {
    std::string like = typeNamed(out.rank.type);
    if (StopTypes::get().known(like)) out.rank.type = std::move(like);
  }
  text("Footage", out.rank.feet);
  text("Breaks", out.rank.breaks);
  text("Style", out.style);
  for (const auto& k : kKeys)
    if (const auto* v = recipeValue(recipe, k.name)) {
      const float x = utf8(*v).getFloatValue();
      if (std::isfinite(x)) out.rank.voicing.*(k.field) = std::clamp(x, k.lowest, k.highest);
    }
  if (const auto* v = recipeValue(recipe, "Harmonics")) out.rank.voicing.harmonics = std::clamp(utf8(*v).getIntValue(), 0, kMaxHarmonics);
  if (const auto* v = recipeValue(recipe, "Reverb"))
    if (const float x = utf8(*v).getFloatValue(); std::isfinite(x)) out.reverb = std::clamp(x / 100.0f, 0.0f, 1.0f);
  return out;
}

Recipe recipeOf(const RecipeRank& r) {
  Recipe out{{"StopType", r.rank.type}, {"Footage", r.rank.feet}};
  if (!r.rank.breaks.empty()) out["Breaks"] = r.rank.breaks;
  if (!r.style.empty()) out["Style"] = r.style;
  for (const auto& k : kKeys)
    if (const float v = r.rank.voicing.*(k.field); v != k.neutral) out[k.name] = written(v);
  if (r.rank.voicing.harmonics > 0) out["Harmonics"] = std::to_string(r.rank.voicing.harmonics);
  if (r.reverb > 0.0f) out["Reverb"] = written(std::round(r.reverb * 100.0f));
  return out;
}

VoicedPipe voicedPipe(const RecipeRank& r, int key) {
  VoicedPipe out;
  float typeDb = 0.0f;
  if (!StopTypes::get().pipe(r.rank.type, r.rank.feetAt(key), key, r.style, r.rank.voicing, out.params, typeDb)) return out;
  const float rms = PipeVoice::sustainRms(out.params, 48000.0);
  if (!(rms > 0.0f)) return out;
  out.gain = static_cast<float>(std::pow(10.0, (kPipeDb + r.rank.voicing.levelDb + typeDb) / 20.0) / rms);
  out.reverb = r.reverb;
  return out;
}

std::vector<RecipeField> recipeFields() {
  using Kind = RecipeField::Kind;
  std::vector<RecipeField> out;
  const auto& types = StopTypes::get();
  {
    RecipeField f{"StopType", Kind::Choice, TRANS("Kind"), {}, {}, 0, 0, 1, 0, {}};
    const std::pair<const char*, juce::String> classes[] = {{"principal", TRANS("Principals")}, {"flute", TRANS("Flutes")}, {"string", TRANS("Strings")},
                                                            {"mixture", TRANS("Mixtures")},     {"reed", TRANS("Reeds")}};
    for (const auto& [cls, group] : classes)
      for (const auto& t : types.names())
        if (types.classOf(t) == cls) f.choices.push_back({t, utf8(t), group});
    out.push_back(std::move(f));
  }
  {
    RecipeField f{"Footage", Kind::Choice, TRANS("Footage"), {}, {}, 0, 0, 1, 0, {}};
    for (const char* feet : {"64", "32", "21-1/3", "16", "12-4/5", "10-2/3", "8", "6-2/5", "5-1/3", "4", "3-1/5", "2-2/3", "2", "1-3/5", "1-1/3", "1-1/7", "1", "8/9", "4/5", "2/3", "1/2", "1/3", "1/4"})
      f.choices.push_back({feet, juce::String(feet) + "'", {}});
    out.push_back(std::move(f));
  }
  out.push_back({"Breaks", Kind::Text, TRANS("Breaks"),
                 TRANS("For a mixture: the footage from a key on, as in 48:2, 60:2-2/3. The keys are MIDI notes; 60 is middle C."), {}, 0, 0, 1, 0, {}});
  {
    RecipeField f{"Style", Kind::Choice, TRANS("Style"), TRANS("How the pipes are voiced: by country and period."), {}, 0, 0, 1, 0, {}};
    f.choices.push_back({"", TRANS("None"), {}});
    for (const auto& s : types.styleNames()) f.choices.push_back({s, styleName(s), {}});
    out.push_back(std::move(f));
  }
  const auto number = [&out](const char* key, const juce::String& name, const juce::String& tip, const juce::String& unit) {
    for (const auto& k : kKeys)
      if (juce::String(k.name) == key) out.push_back({key, Kind::Number, name, tip, {}, k.lowest, k.highest, k.step, k.neutral, unit});
  };
  number("TiltDb", TRANS("Brightness"), TRANS("Tilts the harmonics, by this much an octave."), " dB");
  number("EvenDb", TRANS("Even harmonics"), TRANS("The 2nd, 4th, 6th and so on. With less of them a pipe sounds hollow, as a stopped one does."), " dB");
  out.push_back({"Harmonics", Kind::Number, TRANS("Harmonics"), TRANS("At most this many."), {}, 1, kMaxHarmonics, 1, kMaxHarmonics, {}});
  number("CelesteCents", TRANS("Detune"), TRANS("Beside the organ's pitch, for a celeste."), " cents");
  number("Attack", TRANS("Speech time"), TRANS("How long the pipes take to speak."), "x");
  number("ChiffDb", TRANS("Chiff"), TRANS("The puff of air at the start of a note."), " dB");
  number("WindDb", TRANS("Wind noise"), TRANS("The air heard while a pipe sounds."), " dB");
  number("Release", TRANS("Release time"), TRANS("How long the pipes take to stop."), "x");
  out.push_back({"Reverb", Kind::Number, TRANS("Reverb"), TRANS("How much of the sound is reverb."), {}, 0, 100, 1, 0, "%"});
  return out;
}

std::vector<ReadyPanel> recipePanels() {
  std::vector<ReadyPanel> out;
  for (const auto& organ : presets())
    for (const auto& panel : organ.panels) {
      ReadyPanel p{organ.name, panel.name, panel.pedal, !organ.style.empty(), {}};
      for (const auto& stop : panel.stops) {
        ReadyStop s{stop.name, stop.from, {}};
        for (const auto& rank : stop.ranks) s.ranks.push_back(recipeOf({rank, organ.style, 0.0f}));
        p.stops.push_back(std::move(s));
      }
      out.push_back(std::move(p));
    }
  return out;
}

}  // namespace mp::synth
