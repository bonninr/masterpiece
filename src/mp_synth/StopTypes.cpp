#include "StopTypes.h"

#include "SynthData.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace mp::synth {
namespace {

constexpr float kReleaseSeconds = 0.5f;

float num(const juce::var& o, const char* name, float fallback = 0.0f) {
  const auto v = o.getProperty(name, juce::var());
  return v.isVoid() ? fallback : static_cast<float>(static_cast<double>(v));
}

std::string text(const juce::var& o, const char* name) { return o.getProperty(name, "").toString().toStdString(); }

juce::var data(const char* bytes, int size) { return juce::JSON::parse(juce::String::fromUTF8(bytes, size)); }

PipeParams readPipe(const juce::var& p) {
  PipeParams q;
  q.f0 = num(p, "f0", 440.0f);
  if (const auto* h = p.getProperty("h", juce::var()).getArray()) {
    q.harmonics = std::min<int>(kMaxHarmonics, h->size());
    for (int i = 0; i < q.harmonics; ++i)
      q.hDb[static_cast<size_t>(i)] = static_cast<float>(static_cast<double>((*h)[i]));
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

Voicing readVoicing(const juce::var& t) {
  Voicing v;
  v.levelDb = num(t, "levelDb");
  v.tiltDb = num(t, "tiltDb");
  v.evenDb = num(t, "evenDb");
  v.harmonics = static_cast<int>(num(t, "harmonics"));
  v.attack = num(t, "attack", 1.0f);
  v.chiffDb = num(t, "chiffDb");
  v.windDb = num(t, "windDb");
  v.celesteCents = num(t, "celesteCents");
  v.release = num(t, "release", 1.0f);
  v.ovDb = num(t, "ovDb");
  return v;
}

struct SpeechKey {
  const char* name;
  float Speech::*field;
};
constexpr SpeechKey kSpeechKeys[] = {
    {"attackPeriods", &Speech::attackPeriods},
    {"attackMin", &Speech::attackMin},
    {"attackMax", &Speech::attackMax},
    {"slope", &Speech::slope},
    {"glideScale", &Speech::glideScale},
    {"glideMax", &Speech::glideMax},
    {"glideTauMin", &Speech::glideTauMin},
    {"glideTauAttacks", &Speech::glideTauAttacks},
    {"ovScale", &Speech::ovScale},
    {"ovMax", &Speech::ovMax},
    {"ovDecayMin", &Speech::ovDecayMin},
    {"ovDecayAttacks", &Speech::ovDecayAttacks},
    {"chiffDb", &Speech::chiffDb},
    {"releaseSeconds", &Speech::releaseSeconds},
    {"releasePower", &Speech::releasePower},
    {"releaseMin", &Speech::releaseMin},
    {"releaseMax", &Speech::releaseMax},
    {"releaseTaper", &Speech::releaseTaper},
    {"wobDb", &Speech::wobDb},
    {"lifeRateHz", &Speech::lifeRateHz},
    {"jitCents", &Speech::jitCents},
    {"wobHarmonics", &Speech::wobHarmonics},
    {"levelAt", &Speech::levelAt},
    {"lifeFit", &Speech::lifeFit},
    {"wobMax", &Speech::wobMax},
    {"jitMax", &Speech::jitMax},
    {"attackFit", &Speech::attackFit},
    {"chiffMax", &Speech::chiffMax},
    {"chiffMin", &Speech::chiffMin},
    {"windMax", &Speech::windMax},
    {"fundamentalDb", &Speech::fundamentalDb},
    {"brightDb", &Speech::brightDb},
    {"pitchDb", &Speech::pitchDb},
    {"feetDb", &Speech::feetDb},
};

// The keys `o` sets, on top of `s`.
void readSpeech(const juce::var& o, Speech& s) {
  for (const auto& k : kSpeechKeys)
    if (const auto v = o.getProperty(k.name, juce::var()); !v.isVoid())
      s.*(k.field) = static_cast<float>(static_cast<double>(v));
}

void applySpeech(const Speech& s, PipeParams& q) {
  // The fits rose their upper harmonics over seconds (slope up to 2.5), so a
  // loud figure could stay unheard inside the fitted stretch. With a faster
  // rise it would sound as written, far too bright: take the level the pipe
  // really had at levelAt instead.
  if (s.levelAt > 0.0f && q.tau1 > 0.0f)
    for (int i = 0; i < q.harmonics; ++i) {
      const double reached = 1.0 - std::exp(-static_cast<double>(s.levelAt) / PipeVoice::riseTau(q, i));
      q.hDb[static_cast<size_t>(i)] += static_cast<float>(20.0 * std::log10(std::max(reached, 1.0e-6)));
    }
  if (q.harmonics > 0) q.hDb[0] += s.fundamentalDb;
  for (int i = 1; i < q.harmonics; ++i)
    q.hDb[static_cast<size_t>(i)] += s.brightDb * static_cast<float>(std::log2(static_cast<double>(i + 1)));
  const float f0 = std::max(8.0f, q.f0);
  const float rule = std::clamp(s.attackPeriods / f0, s.attackMin, s.attackMax);
  q.tau1 = s.attackFit > 0.5f ? std::min(q.tau1 > 0.0f ? q.tau1 : 1.0f, rule) : rule;
  q.slope = s.slope;
  q.glideCents = std::clamp(q.glideCents * s.glideScale, -s.glideMax, s.glideMax);
  q.glideTau = std::clamp(q.glideTau, s.glideTauMin, std::max(s.glideTauMin, s.glideTauAttacks * q.tau1));
  q.ovDb = std::clamp(q.ovDb * s.ovScale, 0.0f, s.ovMax);
  q.ovDecay = std::clamp(q.ovDecay, s.ovDecayMin, std::max(s.ovDecayMin, s.ovDecayAttacks * q.tau1));
  q.chiffDb = std::clamp(q.chiffDb + s.chiffDb, std::min(s.chiffMin, s.chiffMax), s.chiffMax);
  q.windDb = std::min(q.windDb, s.windMax);
  q.releaseSeconds *= std::clamp(s.releaseSeconds * std::pow(100.0f / f0, s.releasePower), s.releaseMin, s.releaseMax) / kReleaseSeconds;
  q.releaseTaper = s.releaseTaper;
  q.wobDb = s.wobDb;
  q.lifeRateHz = s.lifeRateHz;
  q.jitCents = s.jitCents;
  q.wobHarmonics = static_cast<int>(s.wobHarmonics);
}

// The class a family's pipes belong to when the type names none.
std::string classOfFamily(const std::string& family) {
  for (const char* f : {"Gedackt", "Rohrfloete", "Subbass", "Quintadena"})
    if (family.find(f) != std::string::npos) return "flute";
  if (family.find("Salicional") != std::string::npos) return "string";
  if (family.find("Trumpet") != std::string::npos || family.find("Krummhorn") != std::string::npos) return "reed";
  return "principal";
}

template <typename Fn>
void eachProperty(const juce::var& o, Fn&& fn) {
  if (const auto* d = o.getDynamicObject())
    for (const auto& [name, value] : d->getProperties()) fn(name.toString(), value);
}

}  // namespace

const StopTypes& StopTypes::get() {
  static const StopTypes types;
  return types;
}

StopTypes::StopTypes() {
  using namespace SynthData;
  if (const auto root = data(measuredpipes_json, measuredpipes_jsonSize); root.isObject())
    if (const auto* stops = root.getProperty("stops", juce::var()).getArray())
      for (const auto& s : *stops) {
        Family f;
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
        if (!f.pipes.empty()) families_[text(s, "name")] = std::move(f);
      }
  eachProperty(data(stoptypes_json, stoptypes_jsonSize).getProperty("types", juce::var()),
               [&](const juce::String& name, const juce::var& t) {
                 Type type;
                 type.family = text(t, "family");
                 if (families_.count(type.family) == 0) return;
                 type.cls = text(t, "class");
                 if (type.cls.empty()) type.cls = classOfFamily(type.family);
                 type.voicing = readVoicing(t);
                 type.speech = t.getProperty("speech", juce::var());
                 types_[name.toStdString()] = std::move(type);
               });
  const auto speech = data(speech_json, speech_jsonSize);
  eachProperty(speech.getProperty("classes", juce::var()),
               [&](const juce::String& name, const juce::var& c) { speech_[name.toStdString()] = c; });
  eachProperty(speech.getProperty("feet", juce::var()),
               [&](const juce::String& name, const juce::var& c) { feetSpeech_[name.getDoubleValue()] = c; });
  eachProperty(data(styles_json, styles_jsonSize).getProperty("styles", juce::var()),
               [&](const juce::String& name, const juce::var& classes) {
                 auto& style = styles_[name.toStdString()];
                 eachProperty(classes, [&](const juce::String& cls, const juce::var& v) {
                   if (v.isObject()) style[cls.toStdString()] = readVoicing(v);
                 });
               });
}

std::vector<std::string> StopTypes::names() const {
  std::vector<std::string> out;
  for (const auto& [name, t] : types_) out.push_back(name);
  return out;
}

std::vector<std::string> StopTypes::styleNames() const {
  std::vector<std::string> out;
  for (const auto& [name, s] : styles_) out.push_back(name);
  return out;
}

const StopTypes::Type* StopTypes::find(const std::string& type, Type& made) const {
  if (const auto t = types_.find(type); t != types_.end()) return &t->second;
  if (families_.count(type) == 0) return nullptr;
  made.family = type;
  made.cls = classOfFamily(type);
  return &made;
}

std::string StopTypes::classOf(const std::string& type) const {
  Type made;
  const Type* t = find(type, made);
  return t != nullptr ? t->cls : std::string();
}

Speech StopTypes::speechFor(const Type& type, double feet) const {
  Speech s;
  const auto layer = [&](const std::string& name) {
    if (const auto c = speech_.find(name); c != speech_.end()) readSpeech(c->second, s);
  };
  layer("all");
  const auto has = [&](const char* part) { return type.family.find(part) != std::string::npos; };
  const bool stopped = has("Gedackt") || has("Subbass") || has("Quintadena");
  layer(type.cls == "flute" && stopped ? "stopped" : type.cls);
  // The life measured on the family's real pipes, under the footage and the
  // type. Capped: on mutations and high principals the measure caught beating
  // with the reference rank as well.
  if (s.lifeFit > 0.5f)
    if (const auto f = families_.find(type.family); f != families_.end() && f->second.hasLife) {
      s.wobDb = std::min(f->second.wobDb, s.wobMax);
      s.lifeRateHz = f->second.lifeRateHz;
      s.jitCents = std::min(f->second.jitCents, s.jitMax);
    }
  const juce::var* foot = nullptr;
  for (const auto& [f, o] : feetSpeech_)
    if (f <= feet + 0.01) foot = &o;
  if (foot != nullptr) {
    readSpeech(*foot, s);
    if (const auto part = foot->getProperty(type.cls == "reed" ? "reed" : "flue", juce::var()); part.isObject())
      readSpeech(part, s);
  }
  if (type.speech.isObject()) readSpeech(type.speech, s);
  return s;
}

bool StopTypes::pipe(const std::string& name, double feet, int key, const std::string& style, const Voicing& own,
                     PipeParams& out, float& levelDb) const {
  Type made;
  const Type* type = find(name, made);
  if (type == nullptr || !(feet > 0.0)) return false;
  const Family& fam = families_.at(type->family);
  Voicing v = type->voicing;
  const auto add = [&v](const Voicing& d) {
    v.tiltDb += d.tiltDb;
    v.evenDb += d.evenDb;
    v.chiffDb += d.chiffDb;
    v.windDb += d.windDb;
    v.release *= d.release;
    v.ovDb += d.ovDb;
    v.celesteCents += d.celesteCents;
    if (d.harmonics > 0) v.harmonics = v.harmonics > 0 ? std::min(v.harmonics, d.harmonics) : d.harmonics;
  };
  if (const auto s = styles_.find(style); s != styles_.end())
    for (const std::string& cls : {type->cls, std::string("all")})
      if (const auto c = s->second.find(cls); c != s->second.end()) {
        add(c->second);
        v.levelDb += c->second.levelDb;
        v.attack *= c->second.attack;
      }
  add(own);
  // The fitted pipe that sounds nearest this pitch: the family's key that
  // gives the same frequency at the family's own footage.
  const int shift = static_cast<int>(std::lround(12.0 * std::log2(fam.feet / feet)));
  out = fam.pipes[static_cast<size_t>(std::clamp(key + shift - fam.firstKey, 0, static_cast<int>(fam.pipes.size()) - 1))];
  out.f0 = static_cast<float>(440.0 * std::exp2((key - 69) / 12.0 + static_cast<double>(v.celesteCents) / 1200.0) * 8.0 / feet);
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
  const Speech speech = speechFor(*type, feet);
  applySpeech(speech, out);
  // The player's own speech time last: the rules above cap a slower rise.
  out.tau1 *= own.attack;
  out.ovDecay *= own.attack;
  out.glideTau *= own.attack;
  // Real ranks grow softer going up, and an octave or a fifteenth is voiced
  // under its 8'.
  const float up = std::clamp(std::log2(out.f0 / 261.6256f), -2.5f, 4.0f), shorter = std::max(0.0f, static_cast<float>(std::log2(8.0 / feet)));
  levelDb = fam.gainDb + v.levelDb + speech.pitchDb * up + speech.feetDb * shorter;
  return true;
}

double parseFeet(const std::string& written) {
  std::string s = written;
  std::replace(s.begin(), s.end(), '-', ' ');
  const auto slash = s.find('/');
  if (slash == std::string::npos) return std::atof(s.c_str());
  const auto space = s.rfind(' ', slash);
  const double whole = space != std::string::npos ? std::atof(s.substr(0, space).c_str()) : 0.0;
  const double part = std::atof(s.substr(space == std::string::npos ? 0 : space + 1).c_str());
  const double of = std::atof(s.substr(slash + 1).c_str());
  return whole + (of > 0.0 ? part / of : 0.0);
}

int harmonicOf(double feet) { return feet > 0.0 ? std::max(1, static_cast<int>(std::lround(64.0 / feet))) : 8; }

}  // namespace mp::synth
