#include "ProfileSession.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <memory>
#include <random>

#include "DataFolder.h"
#include "MasterpieceProcessor.h"

namespace mp::training {
namespace {

constexpr double kPi = juce::MathConstants<double>::pi;
constexpr int kFirstKey = 36;
constexpr int kManualKeys = 61;
constexpr int kPedalKeys = 32;
constexpr Id kGreatKb = 701, kSwellKb = 702, kPedalKb = 703;
constexpr Id kGreat = 801, kSwell = 802, kPedal = 803;
constexpr Id kTremSwitch = 1103;
constexpr Id kSwToGt = 1201, kSwToGt4 = 1202, kGtToPed = 1203, kSwToPed = 1204;
constexpr Id kSwellShoe = 9, kCrescendoPedal = 2001, kCrescendo = 2000;

enum class Timbre { Principal, Stopped, Flute, String, Reed, Mixture };

// One rank and the stop that draws it.
struct RankSpec {
  const char* name;
  int division;  // 0 Great, 1 Swell, 2 Pedal
  double foot;   // 16, 8, 4, 2: the pitch it sounds at
  Timbre timbre;
  int bits;
  bool stereo;
  bool inSmall;
};

// As a recorded set holds them: most ranks in 24-bit stereo, the reeds in
// 16-bit, the Swell recorded at 44.1 kHz, every key sampled.
constexpr std::array<RankSpec, 12> kRanks{{
    {"Principal 8", 0, 8, Timbre::Principal, 24, true, true},
    {"Bourdon 8", 0, 8, Timbre::Stopped, 24, true, false},
    {"Octave 4", 0, 4, Timbre::Principal, 24, true, true},
    {"Fifteenth 2", 0, 2, Timbre::Mixture, 24, false, false},
    {"Trumpet 8", 0, 8, Timbre::Reed, 24, true, true},
    {"Gedackt 8", 1, 8, Timbre::Stopped, 24, true, true},
    {"Salicional 8", 1, 8, Timbre::String, 24, true, false},
    {"Flute 4", 1, 4, Timbre::Flute, 24, false, false},
    {"Oboe 8", 1, 8, Timbre::Reed, 16, true, true},
    {"Subbass 16", 2, 16, Timbre::Stopped, 24, false, true},
    {"Octave 8", 2, 8, Timbre::Principal, 24, false, false},
    {"Trombone 16", 2, 16, Timbre::Reed, 16, true, false},
}};

double keyHz(int key) { return 440.0 * std::pow(2.0, (key - 69) / 12.0); }
int keysOf(const RankSpec& r) { return r.division == 2 ? kPedalKeys : kManualKeys; }
double fileRateOf(const RankSpec& r) { return r.division == 1 ? 44100.0 : 48000.0; }
Id stopIdOf(size_t r) { return 900 + static_cast<Id>(r); }
Id stopSwitchOf(size_t r) { return 1000 + static_cast<Id>(r); }
Id pipeIdOf(size_t r, int k) { return 100000 + static_cast<Id>(r) * 100 + k; }
Id sampleIdOf(size_t r, int k, int part) { return 200000 + static_cast<Id>(r) * 1000 + k * 4 + part; }

bool used(const RankSpec& r, Scale scale) { return !scale.small || r.inSmall; }

// A cycle of the timbre, from its harmonics.
std::vector<float> wavetable(Timbre t) {
  constexpr int n = 2048;
  std::vector<float> table(n);
  std::vector<double> amp;
  switch (t) {
    case Timbre::Principal: amp = {1, .55, .32, .2, .13, .08, .05, .035, .02, .012}; break;
    case Timbre::Stopped: amp = {1, .03, .3, .015, .1, .01, .04}; break;
    case Timbre::Flute: amp = {1, .18, .06, .02}; break;
    case Timbre::String:
      for (int h = 1; h <= 16; ++h) amp.push_back(std::pow(h, -0.8));
      break;
    case Timbre::Reed:
      for (int h = 1; h <= 20; ++h) amp.push_back(std::pow(h, -0.55) * (h % 2 == 0 ? 0.8 : 1.0));
      break;
    case Timbre::Mixture: amp = {1, .7, .5, .45, .3, .25, .2, .15}; break;
  }
  double peak = 0.0;
  for (int i = 0; i < n; ++i) {
    double v = 0.0;
    for (size_t h = 0; h < amp.size(); ++h) v += amp[h] * std::sin(2.0 * kPi * double(h + 1) * i / n + 0.7 * double(h));
    table[size_t(i)] = float(v);
    peak = std::max(peak, std::abs(v));
  }
  for (auto& v : table) v = float(v / peak);
  return table;
}

// What a microphone hears from one pipe: the speech (a chiff on the open
// ranks), the steady tone with its slow wobble and wind noise, and, for a
// release, the tone dying away into the room.
juce::AudioBuffer<float> pipeSound(const std::vector<float>& table, const RankSpec& r, double hz, double rate,
                                   int frames, bool release, uint32_t seed) {
  const int channels = r.stereo ? 2 : 1;
  juce::AudioBuffer<float> out(channels, frames);
  std::mt19937 rng(seed);
  std::normal_distribution<float> noise(0.0f, 1.0f);
  const double level = r.division == 2 ? 0.22 : 0.16;
  const bool chiff = r.timbre == Timbre::Principal || r.timbre == Timbre::Flute || r.timbre == Timbre::Mixture;
  for (int c = 0; c < channels; ++c) {
    double phase = c * 0.21;
    float room = 0.0f;
    const double step = hz / rate;
    for (int i = 0; i < frames; ++i) {
      const double t = i / rate;
      const double wobble = 1.0 + 0.004 * std::sin(2.0 * kPi * (3.1 + c) * t);
      phase += step * wobble;
      phase -= std::floor(phase);
      const double x = phase * double(table.size());
      const size_t i0 = size_t(x) % table.size();
      const double frac = x - std::floor(x);
      const double tone = table[i0] + frac * (table[(i0 + 1) % table.size()] - table[i0]);
      double env, breath;
      if (release) {
        env = std::exp(-t * 9.0);
        breath = 0.004 * std::exp(-t * 3.0);
      } else {
        env = std::min(1.0, t / 0.03);
        breath = 0.003 + (chiff ? 0.05 * std::exp(-t * 60.0) : 0.0);
      }
      room = 0.995f * room + 0.005f * noise(rng);
      const double tail = release ? 0.05 * std::exp(-t * 4.0) * room * 20.0 : 0.0;
      out.setSample(c, i, float(level * (env * tone + breath * noise(rng)) + tail));
    }
  }
  return out;
}

void writeWav(const juce::File& f, const juce::AudioBuffer<float>& audio, double rate, int bits, int loopStart) {
  juce::WavAudioFormat fmt;
  std::unique_ptr<juce::FileOutputStream> os(f.createOutputStream());
  juce::StringPairArray meta;
  if (loopStart >= 0) {
    meta.set("NumSampleLoops", "1");
    meta.set("Loop0Start", juce::String(loopStart));
    meta.set("Loop0End", juce::String(audio.getNumSamples() - 1));
  }
  std::unique_ptr<juce::AudioFormatWriter> w(
      fmt.createWriterFor(os.get(), rate, unsigned(audio.getNumChannels()), bits, meta, 0));
  if (w == nullptr) return;
  os.release();
  w->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples());
}

juce::String row(const char* table, std::initializer_list<std::pair<const char*, juce::String>> fields) {
  juce::String s;
  s << "<" << table << ">";
  for (const auto& [k, v] : fields) s << "<" << k << ">" << v << "</" << k << ">";
  s << "</" << table << ">";
  return s;
}
juce::String num(double v) { return juce::String(v, 4); }
juce::String num(int v) { return juce::String(v); }

}  // namespace

juce::File writeOrgan(const juce::File& root, Scale scale) {
  root.deleteRecursively();
  const auto defs = root.getChildFile("OrganDefinitions");
  const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
  defs.createDirectory();
  pkg.createDirectory();
  const double attackSeconds = scale.small ? 0.5 : 0.7;

  juce::String samples, ranks, pipes, layers, attacks, releases, stops, stopRanks, switches, tremPipes, enclPipes;
  for (size_t r = 0; r < kRanks.size(); ++r) {
    const RankSpec& spec = kRanks[r];
    if (!used(spec, scale)) continue;
    const auto table = wavetable(spec.timbre);
    const double rate = fileRateOf(spec);
    const Id division = spec.division == 0 ? kGreat : spec.division == 1 ? kSwell : kPedal;
    for (int k = 0; k < keysOf(spec); ++k) {
      const int key = kFirstKey + k;
      // The pipe as recorded, a little off its nominal pitch, as real pipes
      // are; the engine plays it back near a ratio of 1.
      const double detune = 1.0 + 0.0015 * std::sin(k * 1.7 + double(r));
      const double sounding = keyHz(key) * (8.0 / spec.foot);
      const juce::String base = juce::String(spec.name).removeCharacters(" ") + "-" + juce::String(key);
      const struct {
        const char* suffix;
        double seconds;
        bool release;
      } parts[] = {{"", attackSeconds, false}, {"-rs", 0.3, true}, {"-rl", 0.8, true}};
      for (int p = 0; p < 3; ++p) {
        const int frames = int(parts[p].seconds * rate);
        const auto audio = pipeSound(table, spec, sounding * detune, rate, frames, parts[p].release,
                                     uint32_t(r * 1000 + size_t(k) * 4 + size_t(p)));
        const juce::String name = base + parts[p].suffix + ".wav";
        writeWav(pkg.getChildFile(name), audio, rate, spec.bits, parts[p].release ? -1 : int(0.3 * rate));
        samples << row("Sample", {{"SampleID", num(sampleIdOf(r, k, p))},
                                  {"InstallationPackageID", "1"},
                                  {"SampleFilename", name},
                                  {"Pitch_SpecificationMethodCode", "1"},
                                  {"Pitch_ExactSamplePitch", num(keyHz(key) * detune)}});
      }
      const Id pipe = pipeIdOf(r, k);
      pipes << row("Pipe_SoundEngine01",
                   {{"PipeID", num(pipe)}, {"RankID", num(200 + Id(r))}, {"NormalMIDINoteNumber", num(key)}});
      layers << row("Pipe_SoundEngine01_Layer", {{"LayerID", num(pipe)}, {"PipeID", num(pipe)}});
      attacks << row("Pipe_SoundEngine01_AttackSample",
                     {{"UniqueID", num(pipe)}, {"LayerID", num(pipe)}, {"SampleID", num(sampleIdOf(r, k, 0))}});
      releases << row("Pipe_SoundEngine01_ReleaseSample", {{"UniqueID", num(pipe * 10 + 1)},
                                                          {"LayerID", num(pipe)},
                                                          {"SampleID", num(sampleIdOf(r, k, 1))},
                                                          {"ReleaseSelCriteria_LatestKeyReleaseTimeMs", "300"}});
      releases << row("Pipe_SoundEngine01_ReleaseSample",
                      {{"UniqueID", num(pipe * 10 + 2)}, {"LayerID", num(pipe)}, {"SampleID", num(sampleIdOf(r, k, 2))}});
      if (spec.division == 1) {
        if (spec.timbre == Timbre::String || spec.timbre == Timbre::Stopped)
          tremPipes << row("TremulantWaveformPipe", {{"PipeID", num(pipe)},
                                                     {"TremulantWaveformID", "1"},
                                                     {"AmplitudeModDepthAdjustDecibels", "2"},
                                                     {"PitchModDepthAdjustPercent", "30"}});
        enclPipes << row("EnclosurePipe", {{"EnclosureID", "1"},
                                           {"PipeID", num(pipe)},
                                           {"FiltParamWhenClsd_OverallAttnDb", "15"},
                                           {"FiltParamWhenClsd_MaxFreqHz", "2500"},
                                           {"FiltParamWhenClsd_MinFreqHz", "200"},
                                           {"FiltParamWhenClsd_ExtraAttnAtMinDb", "6"},
                                           {"FiltParamWhenOpen_MaxFreqHz", "20000"}});
      }
    }
    ranks << row("Rank", {{"RankID", num(200 + Id(r))}, {"Name", spec.name}});
    stops << row("Stop", {{"StopID", num(stopIdOf(r))},
                          {"Name", spec.name},
                          {"DivisionID", num(division)},
                          {"ControllingSwitchID", num(stopSwitchOf(r))}});
    stopRanks << row("StopRank", {{"StopID", num(stopIdOf(r))},
                                  {"RankID", num(200 + Id(r))},
                                  {"MIDINoteNumOfFirstMappedDivisionInputNode", num(kFirstKey)},
                                  {"NumberOfMappedDivisionInputNodes", num(keysOf(spec))}});
    switches << row("Switch", {{"SwitchID", num(stopSwitchOf(r))}, {"Name", spec.name}, {"Latching", "Y"}});
  }
  for (const auto& [id, name] : {std::pair<Id, const char*>{kTremSwitch, "Tremulant"},
                                 {kSwToGt, "Swell to Great"},
                                 {kSwToGt4, "Swell to Great 4"},
                                 {kGtToPed, "Great to Pedal"},
                                 {kSwToPed, "Swell to Pedal"}})
    switches << row("Switch", {{"SwitchID", num(id)}, {"Name", name}, {"Latching", "Y"}});

  juce::String keyboards, divisions, keyActions;
  for (const auto& [kb, div, name, keys] : {std::tuple<Id, Id, const char*, int>{kGreatKb, kGreat, "Great", kManualKeys},
                                            {kSwellKb, kSwell, "Swell", kManualKeys},
                                            {kPedalKb, kPedal, "Pedal", kPedalKeys}}) {
    keyboards << row("Keyboard", {{"KeyboardID", num(kb)},
                                  {"Name", name},
                                  {"KeyGen_NumberOfKeys", num(keys)},
                                  {"KeyGen_MIDINoteNumberOfFirstKey", num(kFirstKey)}});
    divisions << row("Division", {{"DivisionID", num(div)}, {"Name", name}});
    keyActions << row("KeyAction", {{"SourceKeyboardID", num(kb)},
                                    {"DestIsKeyboardNotDivision", "N"},
                                    {"DestDivisionID", num(div)},
                                    {"ActionTypeCode", "1"},
                                    {"ActionEffectCode", "1"},
                                    {"MIDINoteNumOfFirstSourceKey", num(kFirstKey)},
                                    {"NumberOfKeys", num(keys)}});
  }
  for (const auto& [from, to, cond, shift, keys] :
       {std::tuple<Id, Id, Id, int, int>{kGreatKb, kSwellKb, kSwToGt, 0, kManualKeys},
        {kGreatKb, kSwellKb, kSwToGt4, 12, kManualKeys - 12},
        {kPedalKb, kGreatKb, kGtToPed, 0, kPedalKeys},
        {kPedalKb, kSwellKb, kSwToPed, 0, kPedalKeys}})
    keyActions << row("KeyAction", {{"SourceKeyboardID", num(from)},
                                    {"DestIsKeyboardNotDivision", "Y"},
                                    {"DestKeyboardID", num(to)},
                                    {"ConditionSwitchID", num(cond)},
                                    {"ActionTypeCode", "1"},
                                    {"ActionEffectCode", "1"},
                                    {"MIDINoteNumOfFirstSourceKey", num(kFirstKey)},
                                    {"NumberOfKeys", num(keys)},
                                    {"MIDINoteNumberIncrement", num(shift)}});

  // The swell shoe, and a crescendo pedal driving the crescendo's stages,
  // which draw the stops in turn, softest first.
  juce::String controls, linkages, stages;
  controls << row("ContinuousControl", {{"ControlID", num(kSwellShoe)}, {"Name", "Swell shoe"}, {"DefaultValue", "127"}});
  controls << row("ContinuousControl",
                  {{"ControlID", num(kCrescendoPedal)}, {"Name", "Crescendo pedal"}, {"DefaultValue", "0"}});
  controls << row("ContinuousControl", {{"ControlID", num(kCrescendo)}, {"Name", "Crescendo"}, {"DefaultValue", "0"}});
  linkages << row("ContinuousControlLinkage", {{"ContinuousControlLinkageID", "1"},
                                               {"SourceControlID", num(kCrescendoPedal)},
                                               {"DestControlID", num(kCrescendo)}});
  int stage = 0, usedRanks = 0;
  for (const auto& r : kRanks) usedRanks += used(r, scale) ? 1 : 0;
  for (size_t r = 0; r < kRanks.size(); ++r) {
    if (!used(kRanks[r], scale)) continue;
    const int value = 8 + (119 * stage++) / std::max(1, usedRanks);
    stages << row("ContinuousControlStageSwitch", {{"ContinuousControlID", num(kCrescendo)},
                                                   {"ContinuousControlValue", num(value)},
                                                   {"ControlledSwitchID", num(stopSwitchOf(r))},
                                                   {"EngageWhenValueIncreasing", "Y"}});
    stages << row("ContinuousControlStageSwitch", {{"ContinuousControlID", num(kCrescendo)},
                                                   {"ContinuousControlValue", num(value - 1)},
                                                   {"ControlledSwitchID", num(stopSwitchOf(r))},
                                                   {"DisengageWhenValueDecreasing", "Y"}});
  }

  // A room for the reverb: a second and a half of decaying, darkening noise.
  {
    constexpr double rate = 48000.0;
    const int frames = int(1.5 * rate);
    juce::AudioBuffer<float> ir(2, frames);
    std::mt19937 rng(7);
    std::normal_distribution<float> n(0.0f, 1.0f);
    for (int c = 0; c < 2; ++c) {
      float lp = 0.0f;
      for (int i = 0; i < frames; ++i) {
        const double t = i / rate;
        const float a = float(0.15 + 0.8 * std::exp(-t * 2.0));
        lp += a * (n(rng) - lp);
        ir.setSample(c, i, float((i == 0 ? 1.0 : 0.0) + 0.3 * std::exp(-t * 3.5) * lp));
      }
    }
    writeWav(root.getChildFile("room.wav"), ir, rate, 24, -1);
  }

  auto list = [](const char* type, const juce::String& rows) {
    return juce::String("<ObjectList ObjectType=\"") + type + "\">" + rows + "</ObjectList>";
  };
  const auto odf = defs.getChildFile("training.Organ_Hauptwerk_xml");
  odf.replaceWithText(
      juce::String("<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">") +
      list("_General", row("_General", {{"Identification_Name", "Training"}, {"Identification_UniqueOrganID", "9091"}})) +
      list("RequiredInstallationPackage",
           row("RequiredInstallationPackage", {{"InstallationPackageID", "1"}, {"Name", "P"}})) +
      list("Sample", samples) + list("Rank", ranks) + list("Pipe_SoundEngine01", pipes) +
      list("Pipe_SoundEngine01_Layer", layers) + list("Pipe_SoundEngine01_AttackSample", attacks) +
      list("Pipe_SoundEngine01_ReleaseSample", releases) + list("Keyboard", keyboards) +
      list("Division", divisions) + list("KeyAction", keyActions) + list("Stop", stops) +
      list("StopRank", stopRanks) + list("Switch", switches) +
      list("Tremulant", row("Tremulant", {{"TremulantID", "1"},
                                          {"Name", "Tremulant"},
                                          {"ControllingSwitchID", num(kTremSwitch)},
                                          {"FrequencyWhenEngagedHz", "5.6"},
                                          {"FrequencyWhenDisengagedHz", "5.6"},
                                          {"StartRatePercent", "60"},
                                          {"StopRatePercent", "60"}})) +
      list("TremulantWaveform", row("TremulantWaveform", {{"TremulantWaveformID", "1"}, {"TremulantID", "1"}})) +
      list("TremulantWaveformPipe", tremPipes) + list("ContinuousControl", controls) +
      list("ContinuousControlLinkage", linkages) + list("ContinuousControlStageSwitch", stages) +
      list("Enclosure", row("Enclosure", {{"EnclosureID", "1"},
                                          {"Name", "Swell"},
                                          {"ShutterPositionContinuousControlID", num(kSwellShoe)}})) +
      list("EnclosurePipe", enclPipes) + "</Hauptwerk>");
  return odf;
}

namespace {

// The music: notes on the three manuals' channels and console moves, each at
// its time in seconds.
struct Script {
  struct Note {
    double on, off;
    int channel, key;
  };
  struct Move {
    double at;
    std::function<void(MasterpieceProcessor&)> act;
  };
  std::vector<Note> notes;
  std::vector<Move> moves;
  double end = 0.0;
  Scale scale;

  void note(double on, double off, int channel, int key) { notes.push_back({on, off, channel, key}); }
  void move(double at, std::function<void(MasterpieceProcessor&)> act) { moves.push_back({at, std::move(act)}); }
  // A stop by name; nothing when the small organ has no such stop.
  void stop(double at, const char* name, bool on) {
    for (size_t r = 0; r < kRanks.size(); ++r)
      if (juce::String(kRanks[r].name) == name && used(kRanks[r], scale))
        move(at, [r, on](MasterpieceProcessor& p) { p.setStopEngaged(stopIdOf(r), on); });
  }
  void allStops(double at, bool on) {
    for (size_t r = 0; r < kRanks.size(); ++r)
      if (used(kRanks[r], scale)) move(at, [r, on](MasterpieceProcessor& p) { p.setStopEngaged(stopIdOf(r), on); });
  }
  void sw(double at, Id id, bool on) {
    move(at, [id, on](MasterpieceProcessor& p) { p.setSwitchEngaged(id, on); });
  }
  void control(double from, double to, Id id, int v0, int v1, double every = 0.05) {
    for (double t = from; t <= to + 1e-9; t += every) {
      const int v = int(std::lround(v0 + (v1 - v0) * (to > from ? (t - from) / (to - from) : 1.0)));
      move(t, [id, v](MasterpieceProcessor& p) { p.setContinuousControl(id, v); });
    }
  }
};

// The chord tones of a degree of C major nearest to the voices' places.
std::array<int, 4> chordOf(int degree, int bassFloor) {
  static constexpr int roots[] = {0, 2, 4, 5, 7, 9, 11};
  const int root = roots[degree % 7];
  const bool minor = degree == 1 || degree == 2 || degree == 5;
  const int tones[] = {root, root + (minor ? 3 : 4), root + 7};
  std::array<int, 4> v{};
  v[0] = bassFloor + root;
  const int targets[] = {55, 64, 71};
  for (int i = 0; i < 3; ++i) {
    int best = 0, bestDist = 99;
    for (int t : tones)
      for (int oct = 3; oct <= 6; ++oct) {
        const int k = oct * 12 + t % 12;
        if (std::abs(k - targets[i]) < bestDist) bestDist = std::abs(k - targets[i]), best = k;
      }
    v[size_t(i) + 1] = best;
  }
  return v;
}

// A hymn, legato, four parts: the Great's principals, the Pedal's bass.
double hymn(Script& s, double t0) {
  s.allStops(t0, false);
  for (const char* n : {"Principal 8", "Octave 4", "Subbass 16", "Octave 8"}) s.stop(t0, n, true);
  s.sw(t0, kGtToPed, true);
  static constexpr int degrees[] = {0, 3, 4, 0, 5, 1, 4, 0, 0, 5, 3, 4, 2, 5, 1, 4, 0};
  const double beat = 1.2;
  const int count = s.scale.small ? 8 : int(std::size(degrees));
  for (int i = 0; i < count; ++i) {
    const auto v = chordOf(degrees[i], kFirstKey);
    const double on = t0 + i * beat, off = on + beat - 0.01;
    s.note(on, off + (i == count - 1 ? 1.0 : 0.0), 3, v[0]);
    for (int p = 1; p < 4; ++p) s.note(on, off + (i == count - 1 ? 1.0 : 0.0), 1, v[size_t(p)]);
  }
  s.sw(t0 + count * beat + 1.0, kGtToPed, false);
  return t0 + count * beat + 2.5;
}

// A trio: a detached solo on the Swell's reed with the tremulant, a soft
// accompaniment on the Great, a walking pedal; the swell box closing and
// opening.
double trio(Script& s, double t0) {
  s.allStops(t0, false);
  for (const char* n : {"Oboe 8", "Gedackt 8", "Bourdon 8", "Subbass 16"}) s.stop(t0, n, true);
  s.sw(t0, kTremSwitch, true);
  static constexpr int melody[] = {0, 2, 4, 5, 7, 5, 4, 2, 4, 7, 9, 7, 5, 4, 2, 0};
  const double eighth = 0.25;
  const int bars = s.scale.small ? 3 : 6;
  for (int i = 0; i < bars * 8; ++i) {
    const double on = t0 + i * eighth;
    s.note(on, on + eighth * 0.7, 2, 72 + melody[i % 16]);
    if (i % 2 == 0) s.note(on, on + 2 * eighth * 0.9, 1, 55 + melody[(i / 2 + 3) % 16] / 2);
    if (i % 4 == 0) s.note(on, on + 4 * eighth * 0.95, 3, kFirstKey + (i / 4 * 5) % 12);
  }
  const double end = t0 + bars * 8 * eighth;
  s.control(t0, t0 + (end - t0) / 2, kSwellShoe, 127, 30);
  s.control(t0 + (end - t0) / 2, end, kSwellShoe, 30, 127);
  s.sw(end + 0.5, kTremSwitch, false);
  return end + 1.5;
}

// A toccata: sixteenths across the Great with the Swell coupled, a held
// pedal, and the crescendo pedal swept to full and back.
double toccata(Script& s, double t0) {
  s.allStops(t0, false);
  s.stop(t0, "Principal 8", true);
  s.sw(t0, kSwToGt, true);
  s.sw(t0, kGtToPed, true);
  static constexpr int figure[] = {0, 4, 7, 12, 16, 12, 7, 4};
  static constexpr int roots[] = {60, 60, 65, 67, 57, 62, 67, 60};
  const double sixteenth = 0.1;
  const int bars = s.scale.small ? 4 : 8;
  for (int b = 0; b < bars; ++b) {
    const int root = roots[b % 8];
    for (int i = 0; i < 16; ++i) {
      const double on = t0 + (b * 16 + i) * sixteenth;
      s.note(on, on + sixteenth * 0.8, 1, root + figure[i % 8]);
    }
    s.note(t0 + b * 1.6, t0 + (b + 1) * 1.6 - 0.02, 3, kFirstKey + (root - 60 + 12) % 12);
  }
  const double end = t0 + bars * 1.6;
  s.control(t0, end - 1.0, kCrescendoPedal, 0, 127, 0.1);
  s.control(end - 0.5, end, kCrescendoPedal, 127, 0, 0.1);
  s.sw(end, kSwToGt, false);
  s.sw(end, kGtToPed, false);
  return end + 1.0;
}

// Full organ: every stop and coupler, big chords, stored as general 1.
double fullOrgan(Script& s, double t0) {
  s.allStops(t0, true);
  for (Id c : {kSwToGt, kSwToGt4, kGtToPed, kSwToPed}) s.sw(t0, c, true);
  static constexpr int degrees[] = {0, 4, 5, 3, 1, 4, 0};
  const int count = s.scale.small ? 4 : int(std::size(degrees));
  for (int i = 0; i < count; ++i) {
    const auto v = chordOf(degrees[i], kFirstKey);
    const double on = t0 + i * 1.8, off = on + 1.75;
    s.note(on, off, 3, v[0]);
    for (int p = 1; p < 4; ++p) {
      s.note(on, off, 1, v[size_t(p)]);
      s.note(on, off, 1, v[size_t(p)] - 12);
    }
    s.note(on, off, 1, v[1] + 12);
  }
  s.move(t0 + 1.0, [](MasterpieceProcessor& p) {
    p.setCaptureMode(true);
    p.pressGeneral(1);
    p.setCaptureMode(false);
  });
  return t0 + count * 1.8 + 1.5;
}

// Soft playing after General Cancel: strings and tremulant on the Swell, the
// box moving, a stop changed under a held chord, then general 1 recalled
// for a final chord.
double soft(Script& s, double t0) {
  s.move(t0, [](MasterpieceProcessor& p) { p.pressGeneralCancel(); });
  for (Id c : {kSwToGt, kSwToGt4, kGtToPed, kSwToPed}) s.sw(t0, c, false);
  for (const char* n : {"Salicional 8", "Gedackt 8", "Subbass 16"}) s.stop(t0 + 0.01, n, true);
  s.sw(t0 + 0.01, kTremSwitch, true);
  static constexpr int degrees[] = {5, 1, 4, 0, 3};
  const int count = s.scale.small ? 3 : int(std::size(degrees));
  for (int i = 0; i < count; ++i) {
    const auto v = chordOf(degrees[i], kFirstKey);
    const double on = t0 + 0.2 + i * 3.0, off = on + 2.95;
    s.note(on, off, 3, v[0]);
    for (int p = 1; p < 4; ++p) s.note(on, off, 2, v[size_t(p)]);
  }
  s.stop(t0 + 7.5, "Flute 4", true);
  s.stop(t0 + 7.5, "Gedackt 8", false);
  const double end = t0 + 0.2 + count * 3.0;
  s.control(t0, end, kSwellShoe, 60, 127, 0.1);
  s.sw(end, kTremSwitch, false);
  s.move(end, [](MasterpieceProcessor& p) { p.pressGeneral(1); });
  const auto v = chordOf(0, kFirstKey);
  s.note(end + 0.1, end + 2.0, 3, v[0]);
  for (int p = 1; p < 4; ++p) s.note(end + 0.1, end + 2.0, 1, v[size_t(p)]);
  return end + 4.0;
}

using Section = double (*)(Script&, double);
constexpr Section kSections[] = {hymn, trio, toccata, fullOrgan, soft};

struct PassSpec {
  const char* name;
  double rate;
  int block;
  SampleStorage storage;
  bool coded;
  bool streamReleases;
  SampleLibrary::CacheMode cache;
  bool effects;  // reverb, EQ and wind, as a player sets them
  std::vector<int> sections;
};

// Each stop on its own, one key: does it sound?
int stopsThatSound(MasterpieceProcessor& proc, Scale scale, int block, double& peakOut) {
  juce::AudioBuffer<float> buf(2, block);
  int sounding = 0;
  for (size_t r = 0; r < kRanks.size(); ++r) {
    if (!used(kRanks[r], scale)) continue;
    proc.setStopEngaged(stopIdOf(r), true);
    const int channel = kRanks[r].division + 1;
    double peak = 0.0;
    for (int b = 0; b < 12; ++b) {
      juce::MidiBuffer m;
      if (b == 0) m.addEvent(juce::MidiMessage::noteOn(channel, 48, 0.8f), 0);
      if (b == 8) m.addEvent(juce::MidiMessage::noteOff(channel, 48), 0);
      buf.clear();
      proc.processBlock(buf, m);
      peak = std::max(peak, double(buf.getMagnitude(0, block)));
    }
    proc.setStopEngaged(stopIdOf(r), false);
    if (peak > 0.0) ++sounding;
    peakOut = std::max(peakOut, peak);
  }
  return sounding;
}

PassResult runPass(const juce::File& odf, const juce::File& room, Scale scale, const PassSpec& spec) {
  PassResult result;
  result.name = spec.name;
  for (const auto& r : kRanks) result.stops += used(r, scale) ? 1 : 0;
  // On the heap, as the program keeps it: the processor is large.
  auto owned = std::make_unique<MasterpieceProcessor>();
  auto& proc = *owned;
  proc.overrideCacheMode(spec.cache);
  proc.setSampleStorage(spec.storage);
  proc.setCodeSamples(spec.coded);
  if (spec.coded) proc.setCodeLevel(SplitRiceLevel::Medium);
  proc.setStreamReleases(spec.streamReleases);
  proc.setRateAndBufferSizeDetails(spec.rate, spec.block);
  proc.prepareToPlay(spec.rate, spec.block);
  const double loadStart = juce::Time::getMillisecondCounterHiRes();
  const auto loaded = proc.loadOrgan(odf, 0, false);
  result.loadSeconds = (juce::Time::getMillisecondCounterHiRes() - loadStart) / 1000.0;
  result.loaded = loaded.ok;
  if (!loaded.ok) {
    result.error = loaded.error;
    return result;
  }
  proc.clearChannelAssignments();
  proc.setKeyboardForChannel(1, kGreatKb);
  proc.setKeyboardForChannel(2, kSwellKb);
  proc.setKeyboardForChannel(3, kPedalKb);
  if (spec.effects) {
    if (proc.convolver().loadImpulseResponse(room)) {
      proc.convolver().setEnabled(true);
      proc.convolver().setMix(0.3f);
    }
    VoicingEqSettings eq;
    eq.on = true;
    eq.bandsDb[1] = 2.0;
    eq.bandsDb[4] = -1.5;
    eq.bandsDb[8] = -3.0;
    eq.gainDb = -1.0;
    proc.setVoicingEq(eq);
    proc.setWindDepth(0.4);
    proc.setWindSwayCents(2.0f);
  }
  result.stopsSounding = stopsThatSound(proc, scale, spec.block, result.peak);

  Script script;
  script.scale = scale;
  double t = 0.2;
  for (int s : spec.sections) t = kSections[s](script, t);
  script.end = t;
  struct Ev {
    double at;
    juce::MidiMessage m;
  };
  std::vector<Ev> events;
  for (const auto& n : script.notes) {
    events.push_back({n.on, juce::MidiMessage::noteOn(n.channel, n.key, 0.8f)});
    events.push_back({n.off, juce::MidiMessage::noteOff(n.channel, n.key)});
  }
  std::stable_sort(events.begin(), events.end(), [](const Ev& a, const Ev& b) { return a.at < b.at; });
  std::stable_sort(script.moves.begin(), script.moves.end(),
                   [](const Script::Move& a, const Script::Move& b) { return a.at < b.at; });

  juce::AudioBuffer<float> buf(2, spec.block);
  const auto blocks = static_cast<int64_t>(std::ceil(script.end * spec.rate / spec.block));
  size_t nextEvent = 0, nextMove = 0;
  double renderMs = 0.0;
  for (int64_t b = 0; b < blocks; ++b) {
    const double from = double(b * spec.block) / spec.rate;
    const double to = double((b + 1) * spec.block) / spec.rate;
    while (nextMove < script.moves.size() && script.moves[nextMove].at < to) script.moves[nextMove++].act(proc);
    juce::MidiBuffer midi;
    while (nextEvent < events.size() && events[nextEvent].at < to) {
      const int offset = std::clamp(int((events[nextEvent].at - from) * spec.rate), 0, spec.block - 1);
      midi.addEvent(events[nextEvent].m, offset);
      ++nextEvent;
    }
    buf.clear();
    const double start = juce::Time::getMillisecondCounterHiRes();
    proc.processBlock(buf, midi);
    renderMs += juce::Time::getMillisecondCounterHiRes() - start;
    result.peak = std::max(result.peak, double(buf.getMagnitude(0, spec.block)));
    result.mostVoices = std::max(result.mostVoices, proc.voiceStats().activeVoices);
  }
  result.audioSeconds = double(blocks * spec.block) / spec.rate;
  result.renderSeconds = renderMs / 1000.0;
  proc.releaseResources();
  proc.settingsFileFor(odf).deleteFile();
  return result;
}

}  // namespace

std::vector<PassResult> runSession(const juce::File& root, Scale scale,
                                   const std::function<void(const PassResult&)>& onPass) {
  const auto odf = writeOrgan(root, scale);
  const auto room = root.getChildFile("room.wav");
  // Settings and the sample cache go to a folder of the session's own: the
  // player's settings.mpglobal is what tells a first run.
  const juce::File dataBefore = dataFolder();
  setDataFolder(root.getChildFile("data"));
  using CM = SampleLibrary::CacheMode;
  std::vector<PassSpec> passes;
  if (scale.small) {
    passes = {{"default", 48000.0, 256, SampleStorage::Int24, false, false, CM::Single, false, {0, 2, 3}},
              {"laptop", 44100.0, 512, SampleStorage::Int24, true, true, CM::Off, true, {1, 4}}};
  } else {
    passes = {{"default", 48000.0, 256, SampleStorage::Int24, false, false, CM::Single, false, {0, 1, 2, 3, 4}},
              {"cached reload", 48000.0, 256, SampleStorage::Int24, false, false, CM::Single, false, {2, 3}},
              {"laptop", 44100.0, 512, SampleStorage::Int24, true, true, CM::Off, true, {0, 1, 4}},
              {"int16", 48000.0, 256, SampleStorage::Int16, false, false, CM::Off, false, {2}},
              {"float32", 48000.0, 256, SampleStorage::Float32, false, false, CM::Off, false, {0}},
              {"low latency", 48000.0, 64, SampleStorage::Int24, false, false, CM::Single, false, {1, 3}}};
  }
  std::vector<PassResult> results;
  for (const auto& p : passes) {
    results.push_back(runPass(odf, room, scale, p));
    if (onPass) onPass(results.back());
  }
  setDataFolder(dataBefore);
  return results;
}

}  // namespace mp::training
