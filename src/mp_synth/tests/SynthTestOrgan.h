// A small organ for the tests of the synthetic stops, and a settings folder of
// their own.
#pragma once

#include "../Recipes.h"

#include "../../mp_audio/DataFolder.h"
#include "../../mp_core/DivisionGround.h"
#include "../../mp_core/OrganEdits.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace mp::synth::test {

struct Folder {
  juce::File dir, before = mp::dataFolder();
  explicit Folder(const char* name) : dir(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name)) {
    dir.deleteRecursively();
    dir.createDirectory();
    mp::setDataFolder(dir.getChildFile("data"));
  }
  ~Folder() {
    mp::setDataFolder(before);
    dir.deleteRecursively();
  }
};

// Two keyboards and a pedal. Hauptwerk: a Principal 8 of 61 keys that all play
// one recording. Swell: a Flute in a box. Pedal: a Subbass. Two couplers, the
// Swell to the Hauptwerk and the Hauptwerk to the pedal.
//
// With a `share` the recordings hold a church: so much of the held note's
// power, falling 60 dB in `seconds` once the key lets go. The Flute then stands
// 4.5 dB under the Principal and the Subbass 1 dB, as they do in an organ, and
// every rank has the number of an 8' one, as in some sets.
//
// With a `likeness` up to 1 the recordings are in stereo, and their sides have
// that much in common.
inline juce::File writeOrgan(const juce::File& root, double share = 0.0, double seconds = 0.0, double likeness = 2.0) {
  const auto defs = root.getChildFile("OrganDefinitions");
  const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
  defs.createDirectory();
  pkg.createDirectory();
  const int channels = likeness <= 1.0 ? 2 : 1;
  const auto wave = [likeness](int channel, double t) {
    const double a = 2.0 * 3.14159265 * 261.6256 * t;
    return channel == 0 ? std::sin(a) : likeness * std::sin(a) + std::sqrt(1.0 - likeness * likeness) * std::cos(a);
  };
  {
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile("tone.wav").createOutputStream());
    juce::StringPairArray meta;
    meta.set("NumSampleLoops", "1");
    meta.set("Loop0Start", "1000");
    meta.set("Loop0End", "47000");
    std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, static_cast<unsigned>(channels), 16, meta, 0));
    juce::AudioBuffer<float> tone(channels, 48000);
    for (int c = 0; c < channels; ++c)
      for (int i = 0; i < 48000; ++i) tone.setSample(c, i, static_cast<float>(0.3 * wave(c, i / 48000.0)));
    w->writeFromAudioSampleBuffer(tone, 0, 48000);
  }
  if (share > 0.0) {
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile("release.wav").createOutputStream());
    const int n = static_cast<int>(48000 * std::min(4.0, 1.2 * seconds));
    std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, static_cast<unsigned>(channels), 16, juce::StringPairArray(), 0));
    juce::AudioBuffer<float> fall(channels, n);
    for (int i = 0; i < n; ++i) {
      const double t = i / 48000.0;
      // The pipe itself stops in a few hundredths of a second.
      const double level = std::sqrt(share) * std::pow(10.0, -3.0 * t / seconds) + std::sqrt(1.0 - share) * std::exp(-t / 0.01);
      for (int c = 0; c < channels; ++c) fall.setSample(c, i, static_cast<float>(0.3 * level * wave(c, t)));
    }
    w->writeFromAudioSampleBuffer(fall, 0, n);
  }
  juce::String x = "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">";
  const auto list = [&x](const juce::String& type, const juce::String& rows) {
    x << "<ObjectList ObjectType=\"" << type << "\">" << rows << "</ObjectList>";
  };
  const auto row = [](const juce::String& type, std::initializer_list<std::pair<const char*, juce::var>> fields) {
    juce::String r = "<" + type + ">";
    for (const auto& [name, value] : fields) r << "<" << name << ">" << value.toString() << "</" << name << ">";
    return r + "</" + type + ">";
  };
  list("_General", row("_General", {{"Identification_Name", "Synth test"}, {"Identification_UniqueOrganID", 9107}}));
  list("RequiredInstallationPackage", row("RequiredInstallationPackage", {{"InstallationPackageID", 1}, {"Name", "P"}}));
  juce::String samples;
  for (const auto& [id, file] : {std::pair{101, "tone.wav"}, std::pair{102, "release.wav"}})
    if (id == 101 || share > 0.0)
      samples << row("Sample", {{"SampleID", id}, {"InstallationPackageID", 1}, {"SampleFilename", file},
                                {"Pitch_SpecificationMethodCode", 1}, {"Pitch_ExactSamplePitch", 261.6256}});
  list("Sample", samples);
  juce::String ranks, pipes, layers, attacks, releases, boxed, shaken;
  const char* names[] = {"Principal 8", "Flute 8", "Subbass 16"};
  for (int r = 0; r < 3; ++r) {
    ranks << row("Rank", {{"RankID", 201 + r}, {"Name", names[r]}});
    for (int key = 36; key <= (r == 2 ? 67 : 96); ++key) {
      const int id = (r + 1) * 1000 + key;
      pipes << row("Pipe_SoundEngine01", {{"PipeID", id}, {"RankID", 201 + r}, {"NormalMIDINoteNumber", key},
                                          {"Pitch_Tempered_RankBasePitch64ftHarmonicNum", r == 2 && share == 0.0 ? 4 : 8}});
      layers << row("Pipe_SoundEngine01_Layer", {{"LayerID", id}, {"PipeID", id},
                                                 {"AmpLvl_LevelAdjustDecibels", share > 0.0 ? r == 1 ? -4.5 : r == 2 ? -1.0 : 0.0 : 0.0}});
      attacks << row("Pipe_SoundEngine01_AttackSample", {{"UniqueID", id}, {"LayerID", id}, {"SampleID", 101}});
      if (share > 0.0)
        releases << row("Pipe_SoundEngine01_ReleaseSample", {{"UniqueID", id}, {"LayerID", id}, {"SampleID", 102}});
      if (r == 1)
        shaken << row("TremulantWaveformPipe", {{"PipeID", id}, {"TremulantWaveformID", 601}, {"AmplitudeModDepthAdjustDecibels", 3},
                                                {"PitchModDepthAdjustPercent", 100}});
      if (r == 1)
        boxed << row("EnclosurePipe", {{"EnclosureID", 1}, {"PipeID", id}, {"FiltParamWhenClsd_OverallAttnDb", 20},
                                       {"FiltParamWhenClsd_MinHFAttnDb", 20}, {"FiltParamWhenClsd_ExtraAttnAtMaxFreqDb", 10},
                                       {"FiltParamWhenClsd_MaxFreqHz", 20000}});
    }
  }
  list("Rank", ranks);
  list("Pipe_SoundEngine01", pipes);
  list("Pipe_SoundEngine01_Layer", layers);
  list("Pipe_SoundEngine01_AttackSample", attacks);
  if (share > 0.0) list("Pipe_SoundEngine01_ReleaseSample", releases);
  const char* manuals[] = {"Hauptwerk", "Swell", "Pedal"};
  juce::String keyboards, divisions, actions, stops, stopRanks, switches;
  const auto keys = [](int m) { return m == 2 ? 32 : 61; };
  for (int m = 0; m < 3; ++m) {
    keyboards << row("Keyboard", {{"KeyboardID", 701 + m}, {"Name", manuals[m]},
                                  {"DefaultInputOutputKeyboardAsgnCode", m == 2 ? 1 : m + 2},
                                  {"KeyGen_NumberOfKeys", keys(m)}, {"KeyGen_MIDINoteNumberOfFirstKey", 36}});
    divisions << row("Division", {{"DivisionID", 801 + m}, {"Name", manuals[m]}});
    actions << row("KeyAction", {{"SourceKeyboardID", 701 + m}, {"DestIsKeyboardNotDivision", "N"}, {"DestDivisionID", 801 + m},
                                 {"ActionTypeCode", 1}, {"ActionEffectCode", 1}, {"MIDINoteNumOfFirstSourceKey", 36},
                                 {"NumberOfKeys", keys(m)}});
    stops << row("Stop", {{"StopID", 901 + m}, {"Name", names[m]}, {"DivisionID", 801 + m}, {"ControllingSwitchID", 1101 + m}});
    stopRanks << row("StopRank", {{"StopID", 901 + m}, {"RankID", 201 + m}, {"MIDINoteNumOfFirstMappedDivisionInputNode", 36},
                                  {"NumberOfMappedDivisionInputNodes", keys(m)}});
    switches << row("Switch", {{"SwitchID", 1101 + m}, {"Name", names[m]}, {"Latching", "Y"}});
  }
  const auto coupler = [&](int sw, const char* name, int from, int to, int count) {
    switches << row("Switch", {{"SwitchID", sw}, {"Name", name}, {"Latching", "Y"}});
    actions << row("KeyAction", {{"SourceKeyboardID", from}, {"DestIsKeyboardNotDivision", "Y"}, {"DestKeyboardID", to},
                                 {"ConditionSwitchID", sw}, {"ActionTypeCode", 1}, {"ActionEffectCode", 1},
                                 {"MIDINoteNumOfFirstSourceKey", 36}, {"NumberOfKeys", count}});
  };
  coupler(1201, "Sw/HW", 701, 702, 61);
  coupler(1202, "HW/Ped", 703, 701, 32);
  switches << row("Switch", {{"SwitchID", 1301}, {"Name", "Tremulant"}, {"Latching", "Y"}});
  list("Tremulant", row("Tremulant", {{"TremulantID", 600}, {"Name", "Tremulant"}, {"ControllingSwitchID", 1301},
                                      {"FrequencyWhenEngagedHz", 6}, {"FrequencyWhenDisengagedHz", 6}, {"StartRatePercent", 100},
                                      {"StopRatePercent", 100}}));
  list("TremulantWaveform", row("TremulantWaveform", {{"TremulantWaveformID", 601}, {"Name", "Tremulant"}, {"TremulantID", 600}}));
  list("TremulantWaveformPipe", shaken);
  list("Keyboard", keyboards);
  list("Division", divisions);
  list("KeyAction", actions);
  list("Stop", stops);
  list("StopRank", stopRanks);
  list("Switch", switches);
  list("Enclosure", row("Enclosure", {{"EnclosureID", 1}, {"Name", "Swell"}, {"ShutterPositionContinuousControlID", 5}}));
  list("ContinuousControl", row("ContinuousControl", {{"ControlID", 5}, {"Name", "Swell"}, {"DefaultValue", 127}}));
  list("EnclosurePipe", boxed);
  x << "</Hauptwerk>";
  const auto odf = defs.getChildFile("synth-test.Organ_Hauptwerk_xml");
  odf.replaceWithText(x);
  return odf;
}

// Two manuals of an octave from middle C, wired as the sets of Alessandria and
// Nancy are: no stop names a rank. A key closes a switch, that one closes the
// input of its division for the note, and the input and the stop's own switch
// open the pipe's pallet together. The second manual's pipes stand in a box,
// and a coupler brings it to the first. Definition only: it has no samples.
//
// Keyboards 1 and 2 play divisions 1 and 2; stops 901 and 902 on switches 21
// and 22; the coupler on switch 30; pallets from 3000 and 4000.
inline juce::File writeWiredOrgan(const juce::File& root) {
  const auto defs = root.getChildFile("OrganDefinitions");
  defs.createDirectory();
  juce::String keyboards, divisions, keys, inputs, switches, links, ranks, pipes, boxed;
  const auto tag = [](const char* name, int value) {
    return juce::String("<") + name + ">" + juce::String(value) + "</" + name + ">";
  };
  const auto sw = [&](int id, const juce::String& name, bool latching) {
    switches << "<Switch>" << tag("SwitchID", id) << "<Name>" << name << "</Name><Latching>" << (latching ? "Y" : "N")
             << "</Latching><DefaultToEngaged>N</DefaultToEngaged></Switch>";
  };
  const auto link = [&](int from, int to, int condition) {
    links << "<SwitchLinkage>" << tag("SourceSwitchID", from) << tag("DestSwitchID", to);
    if (condition != 0) links << tag("ConditionSwitchID", condition) << "<ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged>";
    links << "<SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged><EngageLinkActionCode>1</EngageLinkActionCode>"
             "<DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>";
  };
  for (int d = 1; d <= 2; ++d) {
    const juce::String name = d == 1 ? "Great" : "Swell";
    keyboards << "<Keyboard>" << tag("KeyboardID", d) << "<Name>" << name << "</Name>" << tag("DefaultInputOutputKeyboardAsgnCode", d + 1)
              << tag("KeyGen_NumberOfKeys", 12) << tag("KeyGen_MIDINoteNumberOfFirstKey", 60) << tag("Hint_PrimaryAssociatedDivisionID", d)
              << "</Keyboard>";
    divisions << "<Division>" << tag("DivisionID", d) << "<Name>" << name << "</Name></Division>";
    ranks << "<Rank>" << tag("RankID", 200 + d) << "<Name>" << name << " Principal 8</Name></Rank>";
    sw(20 + d, name + " Principal 8", true);
    for (int k = 0; k < 12; ++k) {
      const int key = 1000 * d + k, input = 1000 * d + 500 + k, pallet = 2000 + 1000 * d + k, pipe = 300 + 100 * d + k;
      sw(key, "Key", false);
      sw(input, "Input", false);
      sw(pallet, "Pallet", false);
      keys << "<KeyboardKey>" << tag("KeyboardID", d) << tag("SwitchID", key) << tag("NormalMIDINoteNumber", 60 + k) << "</KeyboardKey>";
      inputs << "<DivisionInput>" << tag("DivisionID", d) << tag("SwitchID", input) << tag("NormalMIDINoteNumber", 60 + k) << "</DivisionInput>";
      link(key, input, 0);
      link(input, pallet, 20 + d);
      pipes << "<Pipe_SoundEngine01>" << tag("PipeID", pipe) << tag("RankID", 200 + d) << tag("ControllingPalletSwitchID", pallet)
            << tag("NormalMIDINoteNumber", 60 + k) << "</Pipe_SoundEngine01>";
      if (d == 2) boxed << "<EnclosurePipe>" << tag("EnclosureID", 7) << tag("PipeID", pipe) << "</EnclosurePipe>";
    }
  }
  sw(30, "Swell to Great", true);
  const auto list = [](const char* type, const juce::String& rows) {
    return juce::String("<ObjectList ObjectType=\"") + type + "\">" + rows + "</ObjectList>";
  };
  const auto odf = defs.getChildFile("wired.Organ_Hauptwerk_xml");
  odf.replaceWithText(
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">" +
          list("_General", "<_General><Identification_Name>Wired</Identification_Name>"
                           "<Identification_UniqueOrganID>7412</Identification_UniqueOrganID></_General>") +
          list("Keyboard", keyboards) + list("Division", divisions) + list("KeyboardKey", keys) + list("DivisionInput", inputs) +
          list("KeyAction", "<KeyAction><SourceKeyboardID>1</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision>"
                            "<DestDivisionID>2</DestDivisionID><ConditionSwitchID>30</ConditionSwitchID>"
                            "<ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged><ActionTypeCode>1</ActionTypeCode>"
                            "<ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>60</MIDINoteNumOfFirstSourceKey>"
                            "<NumberOfKeys>12</NumberOfKeys></KeyAction>") +
          list("Stop", "<Stop><StopID>901</StopID><Name>Great Principal 8</Name><DivisionID>1</DivisionID>"
                       "<ControllingSwitchID>21</ControllingSwitchID></Stop><Stop><StopID>902</StopID><Name>Swell Principal 8</Name>"
                       "<DivisionID>2</DivisionID><ControllingSwitchID>22</ControllingSwitchID></Stop>") +
          list("Rank", ranks) + list("Pipe_SoundEngine01", pipes) + list("Switch", switches) + list("SwitchLinkage", links) +
          list("Enclosure", "<Enclosure><EnclosureID>7</EnclosureID><Name>Swell box</Name></Enclosure>") + list("EnclosurePipe", boxed) +
          "</Hauptwerk>",
      false, false, "\n");
  return odf;
}

// Synthetic stops over an organ, in a file of their own as the organ editor
// writes it: each on a knob of one page.
class AddedStops {
public:
  explicit AddedStops(const juce::File& odf) : base_(odf) {
    edits.name = "With synthetic stops";
    edits.organId = 77001;
    edits.baseFile = odf.getFullPathName().toStdString();
    page_ = edits.take();
    edits.pages[page_].name = "Synthetic";
    picture_ = edits.take();
    edits.images[picture_].files = {"knob-off.png", "knob-on.png"};
  }

  // The stop's number.
  int add(Id division, const std::string& name, const std::vector<RecipeRank>& ranks, double gainDb = 0.0, int from = 0) {
    const int stop = edits.take();
    auto& s = edits.stops[stop];
    s.name = name;
    s.division = division;
    for (const auto& r : ranks) {
      const int n = edits.take();
      edits.ranks[n].name = name;
      edits.ranks[n].recipe = recipeOf(r);
      if (gainDb != 0.0) edits.ranks[n].gain = gainDb;
      OrganEdits::StopRank e;
      e.rank = EditRef::own(n);
      if (from > 0) e.firstKey = from;
      s.ranks.push_back(e);
    }
    const int knob = edits.take();
    auto& k = edits.elements[knob];
    k.page = EditRef::own(page_);
    k.image = EditRef::own(picture_);
    k.at[0].x = 40 + 120 * knob;
    k.at[0].y = 40;
    k.stop = EditRef::own(stop);
    return stop;
  }
  int add(Id division, const std::string& name, const std::string& type = "Principal", const std::string& feet = "8") {
    return add(division, name, {{{type, feet, "", {}}, "", 0.0f}});
  }
  // A panel the program comes with.
  std::vector<int> add(Id division, const PresetPanel& panel, const std::string& style, float reverb = 0.0f) {
    std::vector<int> out;
    for (const auto& s : panel.stops) {
      std::vector<RecipeRank> ranks;
      for (const auto& r : s.ranks) ranks.push_back({r, style, reverb});
      out.push_back(add(division, s.name, ranks, 0.0, s.from));
    }
    return out;
  }

  juce::File write() const { return writeIn(base_.getParentDirectory()); }
  juce::File writeIn(const juce::File& folder) const {
    OrganText text;
    edits.write(text);
    const auto file = folder.getChildFile("with-synthetic-stops.organ");
    file.replaceWithText(juce::String::fromUTF8(text.text().c_str()), false, false, "\n");
    return file;
  }

  static Id stopId(int stop) { return editId(EditKind::Stop, stop); }
  static Id switchId(int stop) { return editId(EditKind::StopSwitch, stop); }
  Id rankId(int stop, size_t rank = 0) const { return editId(EditKind::Rank, edits.stops.at(stop).ranks.at(rank).rank.n); }

  OrganEdits edits;

private:
  juce::File base_;
  int page_ = 0, picture_ = 0;
};

// The divisions of an organ that have keys of their own, without those of its
// noises where there are others.
struct KeyedDivision {
  Id id = 0;
  std::string name;
  int lowest = 36, highest = 96;
};
inline std::vector<KeyedDivision> keyedDivisions(const OrganModel& model) {
  OrganWiring wiring(model);
  std::vector<KeyedDivision> out, noises;
  for (const auto& [id, d] : model.divisions)
    if (const DivisionGround g = wiring.groundOf(id); g.plays()) (g.noises ? noises : out).push_back({id, d.name, g.lowest, g.highest});
  if (out.empty()) out = std::move(noises);
  std::sort(out.begin(), out.end(), [](const KeyedDivision& a, const KeyedDivision& b) { return a.id < b.id; });
  return out;
}

}  // namespace mp::synth::test
