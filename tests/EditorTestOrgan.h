// An organ with a console, for the tests of the organ editor: three divisions,
// a knob, a label and a tone of its own for each stop, a swell box with its
// shoe, a tremulant, a coupler and two pistons.
#pragma once

#include "../src/mp_audio/DataFolder.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <memory>
#include <utility>
#include <vector>

namespace mp::test {

// A folder of its own, with the player's data in it while it is there.
struct EditorFolder {
  juce::File dir, before = mp::dataFolder();
  explicit EditorFolder(const char* name) : dir(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name)) {
    dir.deleteRecursively();
    dir.createDirectory();
    mp::setDataFolder(dir.getChildFile("data"));
  }
  ~EditorFolder() {
    mp::setDataFolder(before);
    dir.deleteRecursively();
  }
};

// What was played: how loud, and how much of it at a pitch.
struct Heard {
  float peak = 0.0f;
  std::vector<float> left;
  void take(const juce::AudioBuffer<float>& block) {
    peak = std::max(peak, block.getMagnitude(0, block.getNumSamples()));
    left.insert(left.end(), block.getReadPointer(0), block.getReadPointer(0) + block.getNumSamples());
  }
  double at(double hz) const {
    double re = 0.0, im = 0.0, w = 0.0;
    for (size_t i = 0; i < left.size(); ++i) {
      const double window = 0.5 - 0.5 * std::cos(2.0 * 3.141592653589793 * static_cast<double>(i) / static_cast<double>(left.size()));
      const double a = 2.0 * 3.141592653589793 * hz * static_cast<double>(i) / 48000.0;
      re += left[i] * window * std::cos(a);
      im += left[i] * window * std::sin(a);
      w += window;
    }
    return 2.0 * std::sqrt(re * re + im * im) / w;
  }
};

struct ConsoleOrgan {
  const char* name = "Edit test";
  int id = 9201, package = 920;
  // The tone of every stop: this many of the first harmonics of middle C, and
  // one more for each stop.
  int harmonics = 1;
  double level = 0.1;
  // How long its releases take to fall 60 dB; 0: they end in a fifth of a
  // second, with no church behind them.
  double church = 0.0;
  // The Flute's knob paired with its stop by name alone, no wire between them,
  // and drawn once more on page 2 as picture 40: as on Friesach's console.
  bool pairedByName = false;
  // Each pipe states the pitch it had in the organ, from an A of 440 Hz.
  bool tellsPitches = false;
};

// Pedal 801, Great 802, Swell 803, on keyboards 701 to 703. Stops 901 to 904
// on switches 1101 to 1104 and ranks 201 to 204: Subbass 16 in the pedal,
// Principal 8 and Octave 4 in the Great, Flute 8 in the Swell, in box 1, shaken
// by tremulant 600 on switch 1301. Coupler 1201, the Swell to the Great.
// General 2001 on switch 1401, the Great's divisional 2002 on 1402.
// Page 1 has the knobs 31 to 34 and 35 to 38, page 2 is empty but for 39.
inline juce::File writeConsoleOrgan(const juce::File& root, const ConsoleOrgan& o = {}) {
  const auto defs = root.getChildFile("OrganDefinitions");
  const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile(juce::String(o.package).paddedLeft('0', 6));
  defs.createDirectory();
  pkg.createDirectory();
  for (int s = 0; s < 4; ++s)
    for (const bool release : {false, true}) {
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile("stop" + juce::String(s + 1) + (release ? "-end.wav" : ".wav")).createOutputStream());
      juce::StringPairArray meta;
      if (!release) {
        meta.set("NumSampleLoops", "1");
        meta.set("Loop0Start", "1000");
        meta.set("Loop0End", "47000");
      }
      const int frames = !release ? 48000 : o.church > 0.0 ? static_cast<int>(48000.0 * std::min(o.church, 4.0)) : 9600;
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
      juce::AudioBuffer<float> tone(1, frames);
      for (int i = 0; i < frames; ++i) {
        double v = 0.0;
        for (int h = 1; h <= o.harmonics + s; ++h) v += o.level / h * std::sin(2.0 * 3.141592653589793 * 261.6256 * h * i / 48000.0);
        const double end = o.church > 0.0 ? std::pow(10.0, -3.0 * i / (48000.0 * o.church)) : 1.0 - static_cast<double>(i) / frames;
        tone.setSample(0, i, static_cast<float>(v * (release ? end : 1.0)));
      }
      w->writeFromAudioSampleBuffer(tone, 0, frames);
    }
  const auto picture = [&pkg](const juce::String& file, int width, int height, juce::Colour colour) {
    juce::Image img(juce::Image::ARGB, width, height, true);
    {
      juce::Graphics g(img);
      g.setColour(colour);
      g.fillRect(img.getBounds());
    }
    juce::FileOutputStream out(pkg.getChildFile(file));
    juce::PNGImageFormat().writeImageToStream(img, out);
  };
  picture("knob-off.png", 60, 50, juce::Colours::ivory);
  picture("knob-on.png", 60, 50, juce::Colours::orange);
  picture("wood.png", 800, 600, juce::Colours::saddlebrown);
  for (int f = 0; f < 3; ++f) picture("shoe" + juce::String(f + 1) + ".png", 80, 120, juce::Colour::greyLevel(0.25f * static_cast<float>(f + 1)));

  juce::String x = "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">";
  const auto list = [&x](const juce::String& type, const juce::String& rows) {
    x << "<ObjectList ObjectType=\"" << type << "\">" << rows << "</ObjectList>";
  };
  const auto row = [](const juce::String& type, std::initializer_list<std::pair<const char*, juce::var>> fields) {
    juce::String r = "<" + type + ">";
    for (const auto& [name, value] : fields) r << "<" << name << ">" << value.toString() << "</" << name << ">";
    return r + "</" + type + ">";
  };
  list("_General", row("_General", {{"Identification_Name", o.name}, {"Identification_UniqueOrganID", o.id},
                                    {"Display_ConsoleScreenWidthPixels", 800}, {"Display_ConsoleScreenHeightPixels", 600}}));
  list("RequiredInstallationPackage", row("RequiredInstallationPackage", {{"InstallationPackageID", o.package}, {"Name", "P"}}));
  juce::String samples, ranks, pipes, layers, attacks, releases, boxed, shaken, stops, stopRanks, switches;
  const char* names[] = {"Subbass 16", "Principal 8", "Octave 4", "Flute 8"};
  const int divisionOf[] = {801, 802, 802, 803}, harmonicOf[] = {4, 8, 16, 8};
  for (int r = 0; r < 4; ++r) {
    for (const bool release : {false, true})
      samples << row("Sample", {{"SampleID", (release ? 111 : 101) + r}, {"InstallationPackageID", o.package},
                                {"SampleFilename", "stop" + juce::String(r + 1) + (release ? "-end.wav" : ".wav")},
                                {"Pitch_SpecificationMethodCode", 4}, {"Pitch_ExactSamplePitch", 261.6256}});
    const int keys = r == 0 ? 32 : 61;
    ranks << row("Rank", {{"RankID", 201 + r}, {"Name", names[r]}});
    for (int key = 36; key < 36 + keys; ++key) {
      const int id = (r + 1) * 1000 + key;
      pipes << row("Pipe_SoundEngine01", {{"PipeID", id}, {"RankID", 201 + r}, {"NormalMIDINoteNumber", key},
                                          {"Pitch_Tempered_RankBasePitch64ftHarmonicNum", harmonicOf[r]},
                                          {"Pitch_OriginalOrgan_PitchHz", o.tellsPitches ? 440.0 * std::exp2((key - 69) / 12.0) * harmonicOf[r] / 8.0 : 0.0}});
      layers << row("Pipe_SoundEngine01_Layer", {{"LayerID", id}, {"PipeID", id}});
      attacks << row("Pipe_SoundEngine01_AttackSample", {{"UniqueID", id}, {"LayerID", id}, {"SampleID", 101 + r}});
      releases << row("Pipe_SoundEngine01_ReleaseSample", {{"UniqueID", id}, {"LayerID", id}, {"SampleID", 111 + r}});
      if (r != 3) continue;
      shaken << row("TremulantWaveformPipe", {{"PipeID", id}, {"TremulantWaveformID", 601}, {"AmplitudeModDepthAdjustDecibels", 3},
                                              {"PitchModDepthAdjustPercent", 100}});
      boxed << row("EnclosurePipe", {{"EnclosureID", 1}, {"PipeID", id}, {"FiltParamWhenClsd_OverallAttnDb", 20},
                                     {"FiltParamWhenClsd_MinHFAttnDb", 20}, {"FiltParamWhenClsd_ExtraAttnAtMaxFreqDb", 10},
                                     {"FiltParamWhenClsd_MaxFreqHz", 20000}});
    }
    stops << row("Stop", {{"StopID", 901 + r}, {"Name", names[r]}, {"DivisionID", divisionOf[r]}, {"ControllingSwitchID", r == 3 && o.pairedByName ? 1501 : 1101 + r}});
    stopRanks << row("StopRank", {{"StopID", 901 + r}, {"RankID", 201 + r}, {"MIDINoteNumOfFirstMappedDivisionInputNode", 36},
                                  {"NumberOfMappedDivisionInputNodes", keys}});
  }
  list("Sample", samples);
  list("Rank", ranks);
  list("Pipe_SoundEngine01", pipes);
  list("Pipe_SoundEngine01_Layer", layers);
  list("Pipe_SoundEngine01_AttackSample", attacks);
  list("Pipe_SoundEngine01_ReleaseSample", releases);
  list("Stop", stops);
  list("StopRank", stopRanks);

  const char* manuals[] = {"Pedal", "Great", "Swell"};
  juce::String keyboards, divisions, actions;
  for (int m = 0; m < 3; ++m) {
    const int keys = m == 0 ? 32 : 61;
    keyboards << row("Keyboard", {{"KeyboardID", 701 + m}, {"Name", manuals[m]}, {"DefaultInputOutputKeyboardAsgnCode", m + 1},
                                  {"KeyGen_NumberOfKeys", keys}, {"KeyGen_MIDINoteNumberOfFirstKey", 36}});
    divisions << row("Division", {{"DivisionID", 801 + m}, {"Name", manuals[m]}});
    actions << row("KeyAction", {{"SourceKeyboardID", 701 + m}, {"DestIsKeyboardNotDivision", "N"}, {"DestDivisionID", 801 + m},
                                 {"ActionTypeCode", 1}, {"ActionEffectCode", 1}, {"MIDINoteNumOfFirstSourceKey", 36}, {"NumberOfKeys", keys}});
  }
  actions << row("KeyAction", {{"SourceKeyboardID", 702}, {"DestIsKeyboardNotDivision", "Y"}, {"DestKeyboardID", 703}, {"ConditionSwitchID", 1201},
                               {"ActionTypeCode", 1}, {"ActionEffectCode", 1}, {"MIDINoteNumOfFirstSourceKey", 36}, {"NumberOfKeys", 61}});
  list("Keyboard", keyboards);
  list("Division", divisions);
  list("KeyAction", actions);
  list("Tremulant", row("Tremulant", {{"TremulantID", 600}, {"Name", "Tremulant"}, {"ControllingSwitchID", 1301}, {"FrequencyWhenEngagedHz", 6},
                                      {"FrequencyWhenDisengagedHz", 6}, {"StartRatePercent", 100}, {"StopRatePercent", 100}}));
  list("TremulantWaveform", row("TremulantWaveform", {{"TremulantWaveformID", 601}, {"Name", "Tremulant"}, {"TremulantID", 600}}));
  list("TremulantWaveformPipe", shaken);
  list("Enclosure", row("Enclosure", {{"EnclosureID", 1}, {"Name", "Swell"}, {"ShutterPositionContinuousControlID", 5}}));
  list("EnclosurePipe", boxed);

  // ---- the console ----
  juce::String sets, frames, instances, texts;
  const auto set = [&](int id, const char* name, std::initializer_list<const char*> files) {
    sets << row("ImageSet", {{"ImageSetID", id}, {"Name", name}, {"InstallationPackageID", o.package}});
    int index = 0;
    for (const auto* f : files) frames << row("ImageSetElement", {{"ImageSetID", id}, {"ImageIndexWithinSet", ++index}, {"BitmapFilename", f}});
  };
  set(11, "Knob", {"knob-off.png", "knob-on.png"});
  set(12, "Wood", {"wood.png"});
  set(13, "Shoe", {"shoe1.png", "shoe2.png", "shoe3.png"});
  const auto put = [&](int id, int page, int picture, int layer, int left, int top) {
    instances << row("ImageSetInstance", {{"ImageSetInstanceID", id}, {"DisplayPageID", page}, {"ImageSetID", picture}, {"DefaultImageIndexWithinSet", 1},
                                          {"ScreenLayerNumber", layer}, {"LeftXPosPixels", left}, {"TopYPosPixels", top}});
  };
  put(21, 1, 12, 0, 0, 0);
  put(22, 2, 12, 0, 0, 0);
  // Beside its knob, as most sets write it; the last with a place of its own.
  const auto write = [&](int id, const juce::String& text, int knob, int left, int top) {
    texts << row("TextInstance", {{"TextInstanceID", id}, {"DisplayPageID", 1}, {"Text", text}, {"TextStyleID", 1}, {"XPosPixels", left},
                                  {"YPosPixels", top}, {"BoundingBoxWidthPixelsIfWordWrap", 90}, {"BoundingBoxHeightPixelsIfWordWrap", 30},
                                  {"AttachedToAnImageSetInstance", knob != 0 ? "Y" : "N"}, {"AttachedToImageSetInstanceID", knob},
                                  {"PosRelativeToTopLeftOfImageSetInstance", knob != 0 ? "Y" : "N"}});
  };
  const auto knob = [&](int sw, const juce::String& name, int instance, bool latching) {
    switches << row("Switch", {{"SwitchID", sw}, {"Name", name}, {"Latching", latching ? "Y" : "N"}, {"Clickable", "Y"},
                               {"Disp_ImageSetInstanceID", instance}, {"Disp_ImageSetIndexEngaged", 2}, {"Disp_ImageSetIndexDisengaged", 1}});
  };
  for (int s = 0; s < 4; ++s) {
    put(31 + s, 1, 11, 2, 50 + 110 * s, 100);
    knob(1101 + s, s == 3 && o.pairedByName ? "04. Flute 8" : names[s], 31 + s, true);
    if (s < 3)
      write(51 + s, names[s], 31 + s, -15, 55);
    else
      write(51 + s, names[s], 0, 50 + 110 * s - 15, 155);
  }
  put(35, 1, 11, 2, 50, 300);
  knob(1201, "Swell to Great", 35, true);
  put(36, 1, 11, 2, 160, 300);
  knob(1301, "Tremulant", 36, true);
  put(37, 1, 11, 2, 270, 300);
  knob(1401, "1", 37, false);
  put(38, 1, 11, 2, 380, 300);
  knob(1402, "Great 1", 38, false);
  put(39, 1, 13, 2, 600, 400);
  if (o.pairedByName) {
    put(40, 2, 11, 2, 50, 100);
    knob(2104, "__04. Flute 8", 40, true);
    switches << row("Switch", {{"SwitchID", 1501}, {"Name", "DelayedStop: 4"}, {"Latching", "Y"}, {"Clickable", "N"}});
    juce::String links;
    for (const auto& [from, to] : {std::pair{1104, 2104}, std::pair{2104, 1104}})
      links << row("SwitchLinkage", {{"SourceSwitchID", from}, {"DestSwitchID", to}, {"SourceSwitchLinkIfEngaged", "Y"}, {"EngageLinkActionCode", 1},
                                     {"DisengageLinkActionCode", 2}});
    list("SwitchLinkage", links);
  }
  list("Switch", switches);
  list("DisplayPage", row("DisplayPage", {{"PageID", 1}, {"Name", "Console"}}) + row("DisplayPage", {{"PageID", 2}, {"Name", "Jamb"}}));
  list("ImageSet", sets);
  list("ImageSetElement", frames);
  list("ImageSetInstance", instances);
  list("TextStyle", row("TextStyle", {{"StyleID", 1}, {"Name", "Stops"}, {"Face_WindowsName", "Arial"}, {"Font_SizePixels", 14}, {"Colour_Red", 0},
                                      {"Colour_Green", 0}, {"Colour_Blue", 0}}));
  list("TextInstance", texts);
  list("ContinuousControl", row("ContinuousControl", {{"ControlID", 5}, {"Name", "Swell"}, {"DefaultValue", 127}, {"ImageSetInstanceID", 39}, {"Clickable", "Y"}}));
  juce::String stages;
  for (int f = 0; f < 3; ++f)
    stages << row("ContinuousControlImageSetStage", {{"ImageSetID", 13}, {"HighestContinuousControlValue", f == 2 ? 127 : 42 * (f + 1)}, {"ImageSetIndex", f + 1}});
  list("ContinuousControlImageSetStage", stages);
  juce::String elements;
  for (int s = 0; s < 4; ++s) elements << row("CombinationElement", {{"CombinationID", 2001}, {"ControlledSwitchID", 1101 + s}, {"CapturedSwitchID", 1101 + s}, {"InitialStoredStateIsEngaged", s < 2 ? "Y" : "N"}});
  for (int s = 1; s < 3; ++s) elements << row("CombinationElement", {{"CombinationID", 2002}, {"ControlledSwitchID", 1101 + s}, {"CapturedSwitchID", 1101 + s}, {"InitialStoredStateIsEngaged", s == 2 ? "Y" : "N"}});
  list("Combination", row("Combination", {{"CombinationID", 2001}, {"Name", "General 1"}, {"ActivatingSwitchID", 1401}, {"CombinationTypeCode", 2}}) +
                          row("Combination", {{"CombinationID", 2002}, {"Name", "Great 1"}, {"ActivatingSwitchID", 1402}, {"CombinationTypeCode", 3}}));
  list("CombinationElement", elements);
  x << "</Hauptwerk>";
  const auto odf = defs.getChildFile(juce::String(o.name) + ".Organ_Hauptwerk_xml");
  odf.replaceWithText(x, false, false, "\n");
  return odf;
}

// A GrandOrgue organ as it was recorded, whose definition says nothing of its
// pitch: a Principal 8 and a Bourdon 8 from A2 to A5, and a celeste 20 cents
// above them. Each pipe is a tone with its note in its file. Its A is at `a`
// Hz, and `cents` has each note beside equal temperament, C first.
inline juce::File writeRecordedOrgan(const juce::File& root, double a, const std::array<double, 12>& cents) {
  root.createDirectory();
  juce::String stops;
  for (const bool celeste : {false, true}) {
    juce::String pipes;
    for (int key = 45; key <= 81; ++key) {
      const double note = key + 12.0 * std::log2(a / 440.0) + (cents[static_cast<size_t>(key % 12)] + (celeste ? 20.0 : 0.0)) / 100.0;
      const double hz = 440.0 * std::exp2((note - 69.0) / 12.0);
      const juce::String file = (celeste ? "c" : "p") + juce::String(key) + ".wav";
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::FileOutputStream> os(root.getChildFile(file).createOutputStream());
      juce::StringPairArray meta;
      const int whole = static_cast<int>(std::floor(note));
      meta.set("MidiUnityNote", juce::String(whole));
      meta.set("MidiPitchFraction", juce::String(static_cast<int>(static_cast<juce::uint32>((note - whole) * 4294967295.0))));
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", "1000");
      meta.set("Loop0End", "35000");
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 24, meta, 0));
      juce::AudioBuffer<float> tone(1, 36000);
      for (int i = 0; i < tone.getNumSamples(); ++i) tone.setSample(0, i, static_cast<float>(0.2 * std::sin(2.0 * 3.141592653589793 * hz * i / 48000.0)));
      w->writeFromAudioSampleBuffer(tone, 0, tone.getNumSamples());
      pipes << "Pipe" << juce::String(key - 44).paddedLeft('0', 3) << "=" << file << "\n";
    }
    const auto stop = [&](int number, const char* name) {
      stops << "[Stop00" << number << "]\nName=" << name
            << "\nDisplayed=N\nNumberOfLogicalPipes=37\nNumberOfAccessiblePipes=37\nFirstAccessiblePipeLogicalKeyNumber=1\n"
               "FirstAccessiblePipeLogicalPipeNumber=1\nWindchestGroup=1\n"
            << pipes;
    };
    stop(celeste ? 2 : 1, celeste ? "Voix celeste 8" : "Principal 8");
    if (!celeste) stop(3, "Bourdon 8");  // most stops of an organ are in tune
  }
  const auto odf = root.getChildFile("recorded.organ");
  odf.replaceWithText("[Organ]\nChurchName=Recorded\nHasPedals=N\nNumberOfManuals=1\nNumberOfWindchestGroups=1\nNumberOfPanels=0\n"
                      "AmplitudeLevel=100\n[WindchestGroup001]\nName=Main\n[Manual001]\nName=Great\nNumberOfLogicalKeys=37\n"
                      "FirstAccessibleKeyMIDINoteNumber=45\nFirstAccessibleKeyLogicalKeyNumber=1\nNumberOfAccessibleKeys=37\n"
                      "NumberOfStops=3\nStop001=1\nStop002=2\nStop003=3\n" + stops,
                      false, false, "\n");
  return odf;
}

}  // namespace mp::test
