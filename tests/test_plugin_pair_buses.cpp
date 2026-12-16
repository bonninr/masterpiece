// One stereo bus per output pair in the plugin (#1464): bus 1 the main pair,
// the others off by default. A pair whose bus is on plays there and only
// there; a pair whose bus is off plays on the main bus. The standalone app
// keeps its one bus of any width.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"

#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace {

using mp::test::Category;
using Layout = juce::AudioProcessor::BusesLayout;

constexpr double kPi = 3.14159265358979323846;
constexpr double kRate = 48000.0;
constexpr int kBlock = 256;
constexpr mp::Id kRank = 201;

// One rank of twelve looped pipes, keys 36 to 47, on stop 901.
struct Organ {
  juce::File odf;
  juce::File root;

  explicit Organ(const juce::String& name) {
    root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
    root.deleteRecursively();
    const auto defs = root.getChildFile("OrganDefinitions");
    const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    defs.createDirectory();
    pkg.createDirectory();
    {
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile("tone.wav").createOutputStream());
      juce::StringPairArray meta;
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", "1000");
      meta.set("Loop0End", "47000");
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), kRate, 1, 16, meta, 0));
      juce::AudioBuffer<float> tone(1, 48000);
      for (int i = 0; i < 48000; ++i)
        tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * kPi * 130.81 * i / kRate)));
      w->writeFromAudioSampleBuffer(tone, 0, 48000);
    }
    juce::String pipes, layers, attacks;
    for (int k = 0; k < 12; ++k) {
      const juce::String key(36 + k), pipe(3000 + k), layer(4000 + k), attack(5000 + k);
      pipes << "<Pipe_SoundEngine01><PipeID>" << pipe << "</PipeID><RankID>201</RankID><NormalMIDINoteNumber>" << key
            << "</NormalMIDINoteNumber></Pipe_SoundEngine01>";
      layers << "<Pipe_SoundEngine01_Layer><LayerID>" << layer << "</LayerID><PipeID>" << pipe
             << "</PipeID></Pipe_SoundEngine01_Layer>";
      attacks << "<Pipe_SoundEngine01_AttackSample><UniqueID>" << attack << "</UniqueID><LayerID>" << layer
              << "</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>";
    }
    odf = defs.getChildFile("buses.Organ_Hauptwerk_xml");
    odf.replaceWithText(
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Buses</Identification_Name>"
        "<Identification_UniqueOrganID>4464</Identification_UniqueOrganID></_General></ObjectList>"
        "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
        "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
        "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
        "<SampleFilename>tone.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
        "<Pitch_ExactSamplePitch>130.81</Pitch_ExactSamplePitch></Sample></ObjectList>"
        "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>R</Name></Rank></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\">" +
        pipes + "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">" + layers +
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">" + attacks +
        "</ObjectList><ObjectList ObjectType=\"Keyboard\">"
        "<Keyboard><KeyboardID>701</KeyboardID><Name>I</Name><DefaultInputOutputKeyboardAsgnCode>1</DefaultInputOutputKeyboardAsgnCode>"
        "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>"
        "</ObjectList><ObjectList ObjectType=\"Division\"><Division><DivisionID>801</DivisionID><Name>G</Name></Division></ObjectList>"
        "<ObjectList ObjectType=\"KeyAction\">"
        "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>801</DestDivisionID>"
        "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>"
        "</ObjectList><ObjectList ObjectType=\"Stop\"><Stop><StopID>901</StopID><Name>S</Name><DivisionID>801</DivisionID>"
        "<ControllingSwitchID>1101</ControllingSwitchID></Stop></ObjectList>"
        "<ObjectList ObjectType=\"StopRank\"><StopRank><StopID>901</StopID><RankID>201</RankID>"
        "<MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
        "<NumberOfMappedDivisionInputNodes>12</NumberOfMappedDivisionInputNodes></StopRank></ObjectList>"
        "<ObjectList ObjectType=\"Switch\"><Switch><SwitchID>1101</SwitchID><Name>W</Name><Latching>Y</Latching></Switch>"
        "</ObjectList></Hauptwerk>");
  }
};

// A file put back as it was when the test is over.
struct Keep {
  juce::File file;
  bool existed = false;
  juce::String content;
  explicit Keep(juce::File f) : file(std::move(f)) {
    existed = file.existsAsFile();
    if (existed) content = file.loadFileAsString();
  }
  ~Keep() {
    if (existed)
      file.replaceWithText(content);
    else
      file.deleteFile();
  }
};

// The processor as a wrapper of type `as` makes it.
std::unique_ptr<mp::MasterpieceProcessor> make(juce::AudioProcessor::WrapperType as) {
  juce::AudioProcessor::setTypeOfNextNewPlugin(as);
  auto proc = std::make_unique<mp::MasterpieceProcessor>();
  juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Undefined);
  return proc;
}

// The plugin's layout with the first `on` buses stereo and the rest off;
// `skip` stays off whatever `on` says.
Layout pluginLayout(const mp::MasterpieceProcessor& proc, int on, int skip = -1) {
  Layout layout = proc.getBusesLayout();
  for (int k = 0; k < layout.outputBuses.size(); ++k)
    layout.outputBuses.getReference(k) =
        k < on && k != skip ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::disabled();
  return layout;
}

using Channels = std::vector<std::vector<float>>;

// As a host drives it: the layout set, then prepareToPlay, then blocks with
// a buffer of every enabled bus's channels. Three pairs, the rank on `pair`.
Channels render(mp::MasterpieceProcessor& proc, const Layout& layout, const juce::File& odf, int pair) {
  MP_CHECK(proc.setBusesLayout(layout), "the processor takes the layout");
  proc.prepareToPlay(kRate, kBlock);
  MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
  proc.setPairCount(3);
  proc.setRankRoutes({{kRank, mp::BusId{pair}}});
  proc.setStopEngaged(901, true);
  const int channels = proc.getTotalNumOutputChannels();
  juce::AudioBuffer<float> buffer(channels, kBlock);
  juce::MidiBuffer on;
  on.addEvent(juce::MidiMessage::noteOn(1, 40, 0.8f), 0);
  juce::MidiBuffer none;
  Channels out(static_cast<size_t>(channels));
  for (int block = 0; block < 20; ++block) {
    buffer.clear();
    proc.processBlock(buffer, block == 0 ? on : none);
    for (int ch = 0; ch < channels; ++ch)
      out[static_cast<size_t>(ch)].insert(out[static_cast<size_t>(ch)].end(), buffer.getReadPointer(ch),
                                          buffer.getReadPointer(ch) + kBlock);
  }
  proc.releaseResources();
  return out;
}

float peakOf(const std::vector<float>& c) {
  float peak = 0.0f;
  for (float v : c) peak = std::max(peak, std::fabs(v));
  return peak;
}

// The buses (counted from 1, two channels each) that carry sound.
std::string soundingBuses(const Channels& out) {
  std::string s;
  for (size_t ch = 0; ch + 1 < out.size(); ch += 2)
    if (peakOf(out[ch]) > 0.01f || peakOf(out[ch + 1]) > 0.01f)
      s += (s.empty() ? "" : ",") + std::to_string(ch / 2 + 1);
  return s.empty() ? "none" : s;
}

class PluginBusLayoutTest final : public mp::test::Test {
public:
  PluginBusLayoutTest() : Test("functional.output.plugin-pair-buses.layouts", Category::Functional) {}
  void run() override {
    auto plugin = make(juce::AudioProcessor::wrapperType_VST3);
    const int buses = plugin->getBusCount(false);
    MP_CHECK(buses == mp::MasterpieceProcessor::kPluginPairBuses, "a bus per pair: " + std::to_string(buses));
    MP_CHECK(plugin->getBusCount(true) == 0, "and no input");
    MP_CHECK(plugin->getBus(false, 0)->getLastEnabledLayout() == juce::AudioChannelSet::stereo() &&
                 plugin->getBus(false, 0)->isEnabled(),
             "the main bus: stereo and on");
    bool restOff = true;
    for (int k = 1; k < buses; ++k)
      restOff = restOff && !plugin->getBus(false, k)->isEnabled() &&
                plugin->getBus(false, k)->getDefaultLayout() == juce::AudioChannelSet::stereo();
    MP_CHECK(restOff, "the other buses: stereo, off by default");
    MP_CHECK(plugin->getTotalNumOutputChannels() == 2, "a host that wants one pair sees two channels");
    MP_CHECK(plugin->getBus(false, 1)->getName() == "Pair 2" && plugin->getBus(false, 15)->getName() == "Pair 16",
             "the buses named after their pairs: " + plugin->getBus(false, 1)->getName().toStdString());

    const auto accepted = [&](const Layout& l) { return plugin->checkBusesLayoutSupported(l); };
    MP_CHECK(accepted(pluginLayout(*plugin, 1)), "accepted: the main bus alone");
    MP_CHECK(accepted(pluginLayout(*plugin, buses)), "accepted: every bus on");
    MP_CHECK(accepted(pluginLayout(*plugin, 4, 2)), "accepted: buses 1, 2 and 4, bus 3 off");
    Layout l = pluginLayout(*plugin, 3);
    l.outputBuses.getReference(0) = juce::AudioChannelSet::mono();
    MP_CHECK(!accepted(l), "refused: a mono main bus");
    l.outputBuses.getReference(0) = juce::AudioChannelSet::disabled();
    MP_CHECK(!accepted(l), "refused: the main bus off");
    l.outputBuses.getReference(0) = juce::AudioChannelSet::discreteChannels(8);
    MP_CHECK(!accepted(l), "refused: a main bus wider than a pair");
    l = pluginLayout(*plugin, 3);
    l.outputBuses.getReference(2) = juce::AudioChannelSet::mono();
    MP_CHECK(!accepted(l), "refused: a mono pair bus");
    l.outputBuses.getReference(2) = juce::AudioChannelSet::create5point1();
    MP_CHECK(!accepted(l), "refused: a surround pair bus");
    l = pluginLayout(*plugin, 1);
    l.inputBuses.add(juce::AudioChannelSet::stereo());
    MP_CHECK(!plugin->checkBusesLayoutSupported(l), "refused: an input");

    // The standalone app: one bus, as wide as the device.
    auto app = make(juce::AudioProcessor::wrapperType_Standalone);
    MP_CHECK(app->getBusCount(false) == 1, "the app keeps one bus: " + std::to_string(app->getBusCount(false)));
    Layout wide;
    wide.outputBuses.add(juce::AudioChannelSet::discreteChannels(8));
    MP_CHECK(app->checkBusesLayoutSupported(wide), "and takes eight channels on it");
    auto undefinedType = make(juce::AudioProcessor::wrapperType_Undefined);
    MP_CHECK(undefinedType->getBusCount(false) == 1, "a processor made outside a wrapper: one bus");
  }
};
static PluginBusLayoutTest g_pluginBusLayout;

class PluginBusRoutingTest final : public mp::test::Test {
public:
  PluginBusRoutingTest() : Test("functional.output.plugin-pair-buses.routing", Category::Functional) {}
  void run() override {
    const Organ organ("mp-plugin-pair-buses");
    auto probe = make(juce::AudioProcessor::wrapperType_VST3);
    Keep global(probe->globalSettingsFile());
    Keep organSettings(probe->settingsFileFor(organ.odf));
    global.file.getParentDirectory().createDirectory();

    // Three buses on, the rank on pair 2: bus 2 only.
    {
      auto proc = make(juce::AudioProcessor::wrapperType_VST3);
      const auto out = render(*proc, pluginLayout(*proc, 3), organ.odf, 2);
      MP_CHECK(out.size() == 6, "three stereo buses: " + std::to_string(out.size()) + " channels");
      MP_CHECK(soundingBuses(out) == "2", "pair 2 on bus 2 only: " + soundingBuses(out));
    }
    // Pair 3 on bus 3, with bus 2 off: bus 3's channels follow the main bus.
    {
      auto proc = make(juce::AudioProcessor::wrapperType_VST3);
      const auto out = render(*proc, pluginLayout(*proc, 3, 1), organ.odf, 3);
      MP_CHECK(out.size() == 4, "two buses on: " + std::to_string(out.size()) + " channels");
      MP_CHECK(soundingBuses(out) == "2", "pair 3 on bus 3, the buffer's second pair: " + soundingBuses(out));
    }
    // Pair 2 with its bus off: folded into the main bus.
    {
      auto proc = make(juce::AudioProcessor::wrapperType_VST3);
      const auto out = render(*proc, pluginLayout(*proc, 3, 1), organ.odf, 2);
      MP_CHECK(soundingBuses(out) == "1", "pair 2, bus off: on the main bus: " + soundingBuses(out));
    }
    {
      auto proc = make(juce::AudioProcessor::wrapperType_VST3);
      const auto out = render(*proc, pluginLayout(*proc, 1), organ.odf, 3);
      MP_CHECK(soundingBuses(out) == "1", "pair 3, main bus only: on the main bus: " + soundingBuses(out));
    }
    // The main bus alone: bit for bit what a stereo output plays, the way
    // the plugin played before it had more buses.
    for (int pair = 1; pair <= 3; ++pair) {
      auto plugin = make(juce::AudioProcessor::wrapperType_VST3);
      const auto got = render(*plugin, pluginLayout(*plugin, 1), organ.odf, pair);
      auto app = make(juce::AudioProcessor::wrapperType_Undefined);
      Layout stereo;
      stereo.outputBuses.add(juce::AudioChannelSet::stereo());
      const auto want = render(*app, stereo, organ.odf, pair);
      MP_CHECK(got.size() == 2 && want.size() == 2, "two channels each");
      MP_CHECK(peakOf(want[0]) > 0.01f, "the reference plays");
      MP_CHECK(got == want, "pair " + std::to_string(pair) + ": the main bus bit for bit as before");
    }
  }
};
static PluginBusRoutingTest g_pluginBusRouting;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
