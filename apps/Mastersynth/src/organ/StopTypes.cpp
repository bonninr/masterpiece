#include "StopTypes.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace mastersynth::organ {
namespace {

constexpr float kReleaseSeconds = 0.5f;

float num(const juce::var& o, const char* name, float fallback = 0.0f) {
  const auto v = o.getProperty(name, juce::var());
  return v.isVoid() ? fallback : static_cast<float>(static_cast<double>(v));
}

ms::PipeParams readPipe(const juce::var& p) {
  ms::PipeParams q;
  q.f0 = num(p, "f0", 440.0f);
  if (const auto* h = p.getProperty("h", juce::var()).getArray()) {
    q.harmonics = std::min<int>(ms::kMaxHarmonics, h->size());
    for (int i = 0; i < q.harmonics; ++i) q.hDb[static_cast<size_t>(i)] = static_cast<float>(static_cast<double>((*h)[i]));
  }
  q.tau1 = num(p, "tau1");
  q.slope = num(p, "slope");
  q.tauMax = num(p, "tauMax");
  q.ovDb = num(p, "ovDb");
  q.ovDecay = num(p, "ovDecay");
  q.chiffDb = num(p, "chiffDb");
  q.cMul = num(p, "cMul");
  q.cQ = num(p, "cQ");
  q.cDecay = num(p, "cDecay");
  q.windDb = num(p, "windDb");
  q.wMul = num(p, "wMul");
  q.glideCents = num(p, "glide");
  q.glideTau = num(p, "glideTau");
  q.releaseSeconds = kReleaseSeconds;
  return q;
}

// Every speech key: its name in data/speech.json and its field.
struct SpeechKey { const char* name; float Speech::*field; };
constexpr SpeechKey kSpeechKeys[] = {
    {"attackPeriods", &Speech::attackPeriods}, {"attackMin", &Speech::attackMin},
    {"attackMax", &Speech::attackMax},         {"slope", &Speech::slope},
    {"glideScale", &Speech::glideScale},       {"glideMax", &Speech::glideMax},
    {"glideTauMin", &Speech::glideTauMin},     {"glideTauAttacks", &Speech::glideTauAttacks},
    {"ovScale", &Speech::ovScale},             {"ovMax", &Speech::ovMax},
    {"ovDecayMin", &Speech::ovDecayMin},       {"ovDecayAttacks", &Speech::ovDecayAttacks},
    {"chiffDb", &Speech::chiffDb},             {"releasePeriods", &Speech::releasePeriods},
    {"releaseMin", &Speech::releaseMin},       {"releaseMax", &Speech::releaseMax},
    {"releaseTaper", &Speech::releaseTaper},   {"wobDb", &Speech::wobDb},
    {"lifeRateHz", &Speech::lifeRateHz},       {"jitCents", &Speech::jitCents},
    {"wobHarmonics", &Speech::wobHarmonics},   {"levelAt", &Speech::levelAt},
    {"lifeFit", &Speech::lifeFit},             {"wobMax", &Speech::wobMax}, {"jitMax", &Speech::jitMax},
    {"attackFit", &Speech::attackFit},         {"chiffMax", &Speech::chiffMax}, {"chiffMin", &Speech::chiffMin}, {"fundamentalDb", &Speech::fundamentalDb}, {"brightDb", &Speech::brightDb},
    {"windMax", &Speech::windMax},
};

// The keys `o` sets, on top of `s`.
void readSpeech(const juce::var& o, Speech& s) {
  for (const auto& k : kSpeechKeys) {
    const auto v = o.getProperty(k.name, juce::var());
    if (!v.isVoid()) s.*(k.field) = static_cast<float>(static_cast<double>(v));
  }
}

}  // namespace

void applySpeech(const Speech& s, ms::PipeParams& q) {
  // The fits rose their upper harmonics over seconds (slope up to 2.5), so a
  // loud nominal level could stay unheard inside the fitted window. With a
  // faster rise those levels sound as written, far too bright: take the
  // level actually reached at levelAt instead.
  if (s.levelAt > 0.0f && q.tau1 > 0.0f)
    for (int i = 0; i < q.harmonics; ++i) {
      const double tau = ms::PipeVoice::riseTau(q, i);
      const double reached = 1.0 - std::exp(-static_cast<double>(s.levelAt) / tau);
      q.hDb[static_cast<size_t>(i)] += static_cast<float>(20.0 * std::log10(std::max(reached, 1.0e-6)));
    }
  if (q.harmonics > 0) q.hDb[0] += s.fundamentalDb;
  for (int i = 1; i < q.harmonics; ++i)
    q.hDb[static_cast<size_t>(i)] += s.brightDb * static_cast<float>(std::log2(static_cast<double>(i + 1)));
  const float f0 = std::max(20.0f, q.f0);
  const float rule = std::clamp(s.attackPeriods / f0, s.attackMin, s.attackMax);
  q.tau1 = s.attackFit > 0.5f ? std::min(q.tau1 > 0.0f ? q.tau1 : 1.0f, rule) : rule;
  q.slope = s.slope;
  q.glideCents = std::clamp(q.glideCents * s.glideScale, -s.glideMax, s.glideMax);
  q.glideTau = std::clamp(q.glideTau, s.glideTauMin, std::max(s.glideTauMin, s.glideTauAttacks * q.tau1));
  q.ovDb = std::clamp(q.ovDb * s.ovScale, 0.0f, s.ovMax);
  q.ovDecay = std::clamp(q.ovDecay, s.ovDecayMin, std::max(s.ovDecayMin, s.ovDecayAttacks * q.tau1));
  q.chiffDb = std::clamp(q.chiffDb + s.chiffDb, std::min(s.chiffMin, s.chiffMax), s.chiffMax);
  q.windDb = std::min(q.windDb, s.windMax);
  q.releaseSeconds *= std::clamp(s.releasePeriods / f0, s.releaseMin, s.releaseMax) / kReleaseSeconds;
  q.releaseTaper = s.releaseTaper;
  q.wobDb = s.wobDb;
  q.lifeRateHz = s.lifeRateHz;
  q.jitCents = s.jitCents;
  q.wobHarmonics = static_cast<int>(s.wobHarmonics);
}

Speech StopTypes::speechFor(const Voicing& v, const std::string& type, double feet) const {
  // "all", then the class ("stopped" for a stopped flute), then the footage, then the type.
  Speech s;
  const auto layer = [&](const std::string& name) {
    if (const auto c = speech_.find(name); c != speech_.end()) readSpeech(c->second, s);
  };
  layer("all");
  const bool stopped = v.family.find("Gedackt") != std::string::npos || v.family.find("Subbass") != std::string::npos ||
                       v.family.find("Quintadena") != std::string::npos;
  layer(v.cls == "flute" && stopped ? "stopped" : v.cls);
  // The life measured on the family's real pipes, under the footage and the
  // type. Its wobble is capped: on mutations and high principals the
  // measure caught beating with the reference rank as well.
  if (s.lifeFit > 0.5f)
    if (const auto f = families_.find(v.family); f != families_.end() && f->second.hasLife) {
      s.wobDb = std::min(f->second.wobDb, s.wobMax);
      s.lifeRateHz = f->second.lifeRateHz;
      s.jitCents = std::min(f->second.jitCents, s.jitMax);
    }
  // The footage: its own keys, then its "flue" or "reed" object.
  const juce::var* foot = nullptr;
  for (const auto& [f, o] : feetSpeech_)
    if (f <= feet + 0.01) foot = &o;
  if (foot != nullptr) {
    readSpeech(*foot, s);
    const auto part = foot->getProperty(v.cls == "reed" ? "reed" : "flue", juce::var());
    if (part.isObject()) readSpeech(part, s);
  }
  if (const auto t = typeSpeech_.find(type); t != typeSpeech_.end()) readSpeech(t->second, s);
  return s;
}

juce::var Speech::toVar() const {
  auto* o = new juce::DynamicObject();
  for (const auto& k : kSpeechKeys) o->setProperty(k.name, this->*(k.field));
  return juce::var(o);
}

double parseFeet(const std::string& text) {
  // "2-2/3", "2 2/3", "1 3/5", "2/3", "8", "2.667"
  std::string s = text;
  std::replace(s.begin(), s.end(), '-', ' ');
  double whole = 0, num = 0, den = 0;
  const auto slash = s.find('/');
  if (slash == std::string::npos) return std::atof(s.c_str());
  const auto space = s.rfind(' ', slash);
  if (space != std::string::npos) whole = std::atof(s.substr(0, space).c_str());
  num = std::atof(s.substr(space == std::string::npos ? 0 : space + 1, slash).c_str());
  den = std::atof(s.substr(slash + 1).c_str());
  return whole + (den > 0 ? num / den : 0.0);
}

namespace {

// The class a family's pipes belong to when the type names none.
std::string classOfFamily(const std::string& family) {
  for (const char* f : {"Gedackt", "Rohrfloete", "Subbass", "Quintadena"})
    if (family.find(f) != std::string::npos) return "flute";
  if (family.find("Salicional") != std::string::npos) return "string";
  if (family.find("Trumpet") != std::string::npos || family.find("Krummhorn") != std::string::npos) return "reed";
  return "principal";
}

Voicing readVoicing(const juce::var& t, float defaultFactor) {
  Voicing v;
  v.family = t.getProperty("family", "").toString().toStdString();
  v.cls = t.getProperty("class", "").toString().toStdString();
  v.levelDb = num(t, "levelDb");
  v.tiltDb = num(t, "tiltDb");
  v.evenDb = num(t, "evenDb");
  v.harmonics = static_cast<int>(num(t, "harmonics"));
  v.attack = num(t, "attack", defaultFactor);
  v.chiffDb = num(t, "chiffDb");
  v.windDb = num(t, "windDb");
  v.celesteCents = num(t, "celesteCents");
  v.release = num(t, "release", defaultFactor);
  v.ovDb = num(t, "ovDb");
  return v;
}

}  // namespace

bool StopTypes::load(const juce::File& dir) {
  families_.clear();
  types_.clear();
  typeSpeech_.clear();
  fingerprint_.clear();
  for (const auto& file : dir.findChildFiles(juce::File::findFiles, false, "*-pipes.json")) {
    fingerprint_ << file.getFileName() << ":" << file.getSize() << ":" << file.getLastModificationTime().toMilliseconds() << ";";
    const auto root = juce::JSON::parse(file);
    const auto* stops = root.getProperty("stops", juce::var()).getArray();
    if (stops == nullptr) continue;
    for (const auto& s : *stops) {
      Family f;
      f.name = s.getProperty("name", "").toString().toStdString();
      f.feet = num(s, "harmonicNumber", 8.0f);
      f.firstKey = static_cast<int>(num(s, "firstKey", 36.0f));
      f.gainDb = num(s, "gainDb");
      if (const auto life = s.getProperty("life", juce::var()); life.isObject()) {
        f.hasLife = true;
        f.wobDb = num(life, "wobDb");
        f.lifeRateHz = num(life, "lifeRateHz", 2.6f);
        f.jitCents = num(life, "jitCents");
      }
      if (const auto* pipes = s.getProperty("pipes", juce::var()).getArray())
        for (const auto& p : *pipes) f.pipes.push_back(readPipe(p));
      if (!f.name.empty() && !f.pipes.empty()) families_[f.name] = std::move(f);
    }
  }
  const auto typesFile = dir.getChildFile("stop-types.json");
  if (typesFile.existsAsFile()) {
    fingerprint_ << "types:" << typesFile.getSize() << ":" << typesFile.getLastModificationTime().toMilliseconds();
    const auto root = juce::JSON::parse(typesFile);
    if (const auto* obj = root.getProperty("types", juce::var()).getDynamicObject())
      for (const auto& [name, t] : obj->getProperties()) {
        Voicing v = readVoicing(t, 1.0f);
        if (v.cls.empty()) v.cls = classOfFamily(v.family);
        if (families_.count(v.family) == 0) continue;
        types_[name.toString().toStdString()] = v;
        const auto sp = t.getProperty("speech", juce::var());
        if (sp.isObject()) typeSpeech_[name.toString().toStdString()] = sp;
      }
  }
  speech_.clear();
  feetSpeech_.clear();
  const auto speechFile = dir.getChildFile("speech.json");
  if (speechFile.existsAsFile()) {
    fingerprint_ << ";speech:" << speechFile.getSize() << ":" << speechFile.getLastModificationTime().toMilliseconds();
    const auto root = juce::JSON::parse(speechFile);
    if (const auto* obj = root.getProperty("classes", juce::var()).getDynamicObject())
      for (const auto& [name, c] : obj->getProperties())
        if (c.isObject()) speech_[name.toString().toStdString()] = c;
    if (const auto* obj = root.getProperty("feet", juce::var()).getDynamicObject())
      for (const auto& [name, c] : obj->getProperties())
        if (c.isObject()) feetSpeech_[name.toString().getDoubleValue()] = c;
  }
  styles_.clear();
  const auto stylesFile = dir.getChildFile("styles.json");
  if (stylesFile.existsAsFile()) {
    fingerprint_ << ";styles:" << stylesFile.getSize() << ":" << stylesFile.getLastModificationTime().toMilliseconds();
    const auto root = juce::JSON::parse(stylesFile);
    if (const auto* obj = root.getProperty("styles", juce::var()).getDynamicObject())
      for (const auto& [name, st] : obj->getProperties()) {
        Style style;
        if (const auto* classes = st.getDynamicObject())
          for (const auto& [cls, v] : classes->getProperties())
            if (v.isObject()) style.classes[cls.toString().toStdString()] = readVoicing(v, 1.0f);
        styles_[name.toString().toStdString()] = std::move(style);
      }
  }
  return !families_.empty();
}

bool StopTypes::known(const std::string& type) const {
  return types_.count(type) != 0 || families_.count(type) != 0;
}

bool StopTypes::pipe(const std::string& type, double feet, int key, ms::PipeParams& out, float& levelDb,
                     const std::string& style, const Voicing* own) const {
  Voicing v;
  if (const auto t = types_.find(type); t != types_.end()) v = t->second;
  else {
    v.family = type;
    v.cls = classOfFamily(type);
  }
  // The style's voicing of this class, then of every class ("all"), on top.
  if (const auto s = styles_.find(style); s != styles_.end())
    for (const char* cls : {v.cls.c_str(), "all"})
      if (const auto c = s->second.classes.find(cls); c != s->second.classes.end()) {
        const Voicing& d = c->second;
        v.levelDb += d.levelDb;
        v.tiltDb += d.tiltDb;
        v.evenDb += d.evenDb;
        v.attack *= d.attack;
        v.chiffDb += d.chiffDb;
        v.windDb += d.windDb;
        v.release *= d.release;
        v.ovDb += d.ovDb;
        v.celesteCents += d.celesteCents;
      }
  // The rank's own settings, last.
  if (own != nullptr) {
    v.tiltDb += own->tiltDb;
    v.evenDb += own->evenDb;
    v.chiffDb += own->chiffDb;
    v.windDb += own->windDb;
    v.release *= own->release;
    v.celesteCents += own->celesteCents;
    if (own->harmonics > 0) v.harmonics = v.harmonics > 0 ? std::min(v.harmonics, own->harmonics) : own->harmonics;
  }
  const auto f = families_.find(v.family);
  if (f == families_.end() || !(feet > 0.0)) return false;
  const Family& fam = f->second;
  // The fitted pipe that sounds nearest this pitch: the family's key that
  // gives the same frequency at the family's own footage.
  const int shift = static_cast<int>(std::lround(12.0 * std::log2(fam.feet / feet)));
  const int index = std::clamp(key + shift - fam.firstKey, 0, static_cast<int>(fam.pipes.size()) - 1);
  out = fam.pipes[static_cast<size_t>(index)];
  out.f0 = static_cast<float>(440.0 * std::pow(2.0, (key - 69) / 12.0) * 8.0 / feet *
                              std::pow(2.0, v.celesteCents / 1200.0));
  // Revoicing.
  for (int i = 0; i < out.harmonics; ++i) {
    const int k = i + 1;
    float db = out.hDb[static_cast<size_t>(i)] + v.tiltDb * static_cast<float>(std::log2(static_cast<double>(k)));
    if (k % 2 == 0) db += v.evenDb;
    out.hDb[static_cast<size_t>(i)] = db;
  }
  if (v.harmonics > 0) out.harmonics = std::min(out.harmonics, v.harmonics);
  out.tau1 *= v.attack;
  out.ovDecay *= v.attack;
  out.chiffDb += v.chiffDb;
  out.ovDb += v.ovDb;
  out.windDb += v.windDb;
  out.releaseSeconds *= v.release;
  applySpeech(speechFor(v, type, feet), out);
  // The rank's own speech time, last: the speech rules cap a slower rise.
  if (own != nullptr) {
    out.tau1 *= own->attack;
    out.ovDecay *= own->attack;
    out.glideTau *= own->attack;
  }
  levelDb = fam.gainDb + v.levelDb;
  return true;
}

}  // namespace mastersynth::organ
