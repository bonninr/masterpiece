// A block bigger than the one the audio device announced (#554). A Jack or
// PipeWire server can raise its buffer size while the player runs, and the
// device then hands over blocks larger than prepareToPlay was told of. The
// swell box acts on every frame of such a block: with the shoe closed, an
// organ prepared for 256 frames and played in blocks of 1024 sounds as soft
// as one played in blocks of 256, and to the last bit the same.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace {

using mp::test::Category;

// One manual, one rank in a swell box, a 523.25 Hz tone. A `shaped` box dulls
// the treble when closed, as most sets state theirs: its shelf filter then
// carries the signal from one block into the next.
juce::File writeSwellOrgan(const juce::File& root, bool shaped = false) {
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
    std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
    juce::AudioBuffer<float> tone(1, 48000);
    for (int i = 0; i < 48000; ++i)
      tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 523.25 * i / 48000.0)));
    w->writeFromAudioSampleBuffer(tone, 0, 48000);
  }
  const auto odf = defs.getChildFile("swell.Organ_Hauptwerk_xml");
  odf.replaceWithText(
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
      "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Swell block</Identification_Name>"
      "<Identification_UniqueOrganID>554</Identification_UniqueOrganID></_General></ObjectList>"
      "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
      "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
      "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
      "<SampleFilename>tone.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
      "<Pitch_ExactSamplePitch>523.25</Pitch_ExactSamplePitch></Sample></ObjectList>"
      "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>A</Name></Rank></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01\">"
      "<Pipe_SoundEngine01><PipeID>301</PipeID><RankID>201</RankID><NormalMIDINoteNumber>72</NormalMIDINoteNumber></Pipe_SoundEngine01>"
      "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">"
      "<Pipe_SoundEngine01_Layer><LayerID>401</LayerID><PipeID>301</PipeID></Pipe_SoundEngine01_Layer>"
      "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">"
      "<Pipe_SoundEngine01_AttackSample><UniqueID>501</UniqueID><LayerID>401</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>"
      "</ObjectList><ObjectList ObjectType=\"Keyboard\">"
      "<Keyboard><KeyboardID>701</KeyboardID><Name>I</Name><DefaultInputOutputKeyboardAsgnCode>1</DefaultInputOutputKeyboardAsgnCode>"
      "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>"
      "</ObjectList><ObjectList ObjectType=\"Division\"><Division><DivisionID>801</DivisionID><Name>Sw</Name></Division></ObjectList>"
      "<ObjectList ObjectType=\"KeyAction\">"
      "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>801</DestDivisionID>"
      "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>"
      "</ObjectList><ObjectList ObjectType=\"Stop\">"
      "<Stop><StopID>901</StopID><Name>A</Name><DivisionID>801</DivisionID><ControllingSwitchID>1101</ControllingSwitchID></Stop>"
      "</ObjectList><ObjectList ObjectType=\"StopRank\">"
      "<StopRank><StopID>901</StopID><RankID>201</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
      "<NumberOfMappedDivisionInputNodes>61</NumberOfMappedDivisionInputNodes></StopRank>"
      "</ObjectList><ObjectList ObjectType=\"Switch\">"
      "<Switch><SwitchID>1101</SwitchID><Name>A</Name><Latching>Y</Latching></Switch>"
      "</ObjectList><ObjectList ObjectType=\"Enclosure\">"
      "<Enclosure><EnclosureID>1</EnclosureID><Name>Swell</Name>"
      "<ShutterPositionContinuousControlID>9</ShutterPositionContinuousControlID></Enclosure>"
      "</ObjectList><ObjectList ObjectType=\"ContinuousControl\">"
      "<ContinuousControl><ControlID>9</ControlID><Name>Swell shoe</Name><DefaultValue>127</DefaultValue></ContinuousControl>"
      "</ObjectList><ObjectList ObjectType=\"EnclosurePipe\">"
      "<EnclosurePipe><EnclosureID>1</EnclosureID><PipeID>301</PipeID>"
      "<FiltParamWhenClsd_OverallAttnDb>12</FiltParamWhenClsd_OverallAttnDb>" +
      juce::String(shaped ? "<FiltParamWhenClsd_MaxFreqHz>440</FiltParamWhenClsd_MaxFreqHz>"
                            "<FiltParamWhenClsd_MinFreqHz>3000</FiltParamWhenClsd_MinFreqHz>"
                            "<FiltParamWhenClsd_ExtraAttnAtMinDb>9</FiltParamWhenClsd_ExtraAttnAtMinDb>"
                            "<FiltParamWhenOpen_MaxFreqHz>3500</FiltParamWhenOpen_MaxFreqHz>"
                            "<FiltParamWhenOpen_MinFreqHz>9000</FiltParamWhenOpen_MinFreqHz>"
                          : "<FiltParamWhenClsd_MaxFreqHz>20000</FiltParamWhenClsd_MaxFreqHz>"
                            "<FiltParamWhenClsd_ExtraAttnAtMinDb>0</FiltParamWhenClsd_ExtraAttnAtMinDb>"
                            "<FiltParamWhenOpen_MaxFreqHz>20000</FiltParamWhenOpen_MaxFreqHz>") +
      "</EnclosurePipe></ObjectList></Hauptwerk>");
  return odf;
}

// The organ prepared for 256 frames, the stop drawn, the shoe at `shoe`, a
// key held, and `total` frames played in blocks of `frames`. Every sample of
// the left channel, in order.
std::vector<float> playInBlocks(const juce::File& odf, int shoe, int frames, int total) {
  mp::MasterpieceProcessor proc;
  proc.prepareToPlay(48000.0, 256);
  if (!proc.loadOrgan(odf, 0, false).ok) return {};
  proc.setStopEngaged(901, true);
  proc.setContinuousControl(9, shoe);
  std::vector<float> heard;
  juce::AudioBuffer<float> buf(2, frames);
  for (int done = 0; done < total; done += frames) {
    juce::MidiBuffer m;
    if (done == 0) m.addEvent(juce::MidiMessage::noteOn(1, 72, 0.8f), 0);
    buf.clear();
    proc.processBlock(buf, m);
    for (int s = 0; s < frames; ++s) heard.push_back(buf.getSample(0, s));
  }
  return heard;
}

// The level of the second half: past the attack and the shades' first move.
double levelOfSecondHalf(const std::vector<float>& x) {
  double sum = 0.0;
  for (size_t i = x.size() / 2; i < x.size(); ++i) sum += static_cast<double>(x[i]) * x[i];
  return std::sqrt(sum / static_cast<double>(x.size() - x.size() / 2));
}

class BigBlockSwellTest final : public mp::test::Test {
public:
  BigBlockSwellTest() : Test("functional.swell.block-bigger-than-prepared", Category::Functional) {}
  void run() override {
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-big-block");
    const juce::File odf = writeSwellOrgan(root);
    const int total = 48 * 1024;  // about a second

    const auto open = playInBlocks(odf, 127, 256, total);
    const auto closedSmall = playInBlocks(odf, 0, 256, total);
    const auto closedBig = playInBlocks(odf, 0, 1024, total);
    MP_CHECK(!open.empty() && !closedSmall.empty() && !closedBig.empty(), "the organ loads");
    if (open.empty() || closedSmall.empty() || closedBig.empty()) return;

    const double lOpen = levelOfSecondHalf(open);
    const double lSmall = levelOfSecondHalf(closedSmall);
    const double lBig = levelOfSecondHalf(closedBig);
    MP_CHECK(lOpen > 0.01, "the open box sounds");
    const double dropSmall = 20.0 * std::log10(lOpen / std::max(lSmall, 1e-9));
    const double dropBig = 20.0 * std::log10(lOpen / std::max(lBig, 1e-9));
    MP_CHECK(dropSmall > 6.0, "in blocks of the prepared size, the closed box is softer");
    MP_CHECK(std::fabs(dropBig - dropSmall) < 0.5,
             "in blocks four times the prepared size, the closed box is as soft (" +
                 std::to_string(dropBig) + " dB against " + std::to_string(dropSmall) + " dB)");
    MP_CHECK(closedBig == closedSmall, "and to the last bit the same as blocks of the prepared size");
    root.deleteRecursively();
  }
};
static BigBlockSwellTest g_bigBlockSwell;

// The swell organ with a released tail: a 2-second recorded release whose
// level holds, so a change of level in it is the engine's.
juce::File writeSwellOrganWithTail(const juce::File& root) {
  const juce::File odf = writeSwellOrgan(root);
  const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
  {
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile("tail.wav").createOutputStream());
    std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, {}, 0));
    juce::AudioBuffer<float> tail(1, 96000);
    for (int i = 0; i < 96000; ++i)
      tail.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 523.25 * i / 48000.0)));
    w->writeFromAudioSampleBuffer(tail, 0, 96000);
  }
  juce::String text = odf.loadFileAsString();
  text = text.replace("</Sample></ObjectList>",
                      "</Sample><Sample><SampleID>102</SampleID><InstallationPackageID>1</InstallationPackageID>"
                      "<SampleFilename>tail.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
                      "<Pitch_ExactSamplePitch>523.25</Pitch_ExactSamplePitch></Sample></ObjectList>");
  text = text.replace("</Pipe_SoundEngine01_AttackSample></ObjectList>",
                      "</Pipe_SoundEngine01_AttackSample></ObjectList>"
                      "<ObjectList ObjectType=\"Pipe_SoundEngine01_ReleaseSample\">"
                      "<Pipe_SoundEngine01_ReleaseSample><UniqueID>601</UniqueID><LayerID>401</LayerID>"
                      "<SampleID>102</SampleID></Pipe_SoundEngine01_ReleaseSample></ObjectList>");
  odf.replaceWithText(text);
  return odf;
}

// The tail's level 0.3 to 0.6 s after the key is let go, the shoe closed
// while the key was down and moved to `after` at the release.
double tailLevel(const juce::File& odf, int after) {
  mp::MasterpieceProcessor proc;
  proc.prepareToPlay(48000.0, 256);
  if (!proc.loadOrgan(odf, 0, false).ok) return -1.0;
  proc.setStopEngaged(901, true);
  proc.setContinuousControl(9, 0);
  juce::AudioBuffer<float> buf(2, 256);
  double sum = 0.0;
  int n = 0;
  for (int block = 0; block < 300; ++block) {
    juce::MidiBuffer m;
    if (block == 0) m.addEvent(juce::MidiMessage::noteOn(1, 72, 0.8f), 0);
    if (block == 100) m.addEvent(juce::MidiMessage::noteOff(1, 72), 0);
    if (block == 101) proc.setContinuousControl(9, after);
    buf.clear();
    proc.processBlock(buf, m);
    if (block >= 156 && block < 212)
      for (int s = 0; s < 256; ++s, ++n) sum += static_cast<double>(buf.getSample(0, s)) * buf.getSample(0, s);
  }
  return n > 0 ? std::sqrt(sum / n) : -1.0;
}

// A report on the 0.10.0 release: with the swell closed, a chord let go and
// the swell opened at once, the tail grew louder. The tail is the room's, out
// of the box already; the shades opening after the key is up leave it alone.
class SwellTailTest final : public mp::test::Test {
public:
  SwellTailTest() : Test("functional.swell.tail-keeps-release-level", Category::Functional) {}
  void run() override {
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-swell-tail");
    const juce::File odf = writeSwellOrganWithTail(root);
    const double closed = tailLevel(odf, 0);
    const double opened = tailLevel(odf, 127);
    MP_CHECK(closed > 0.001, "the tail sounds: " + std::to_string(closed));
    const double db = 20.0 * std::log10(std::max(opened, 1e-9) / std::max(closed, 1e-9));
    MP_CHECK(std::fabs(db) < 1.0,
             "opening the shades after the release leaves the tail's level: " + std::to_string(db) + " dB");
    root.deleteRecursively();
  }
};
static SwellTailTest g_swellTail;

// The shaped organ through a processor with `outputs` channels and `buses`
// mixer buses, bus i on device pair i, the rank on bus `rankBus`, the shoe
// at `shoe` and a key held: every channel, block after block.
std::vector<std::vector<float>> playOnBuses(const juce::File& odf, int outputs, int buses, int rankBus, int shoe) {
  mp::MasterpieceProcessor proc;
  juce::AudioProcessor::BusesLayout layout;
  layout.outputBuses.add(outputs == 2 ? juce::AudioChannelSet::stereo()
                                      : juce::AudioChannelSet::discreteChannels(outputs));
  if (!proc.setBusesLayout(layout)) return {};
  proc.prepareToPlay(48000.0, 256);
  if (!proc.loadOrgan(odf, 0, false).ok) return {};
  auto& mixer = proc.mixer();
  mixer.buses.clear();
  for (int i = 0; i < buses; ++i) {
    mp::MixerBus b;
    b.id = mp::BusId{i + 1};
    if (2 * i + 1 < outputs) b.deviceChannels = {2 * i, 2 * i + 1};
    mixer.buses.push_back(b);
  }
  mp::RankRouting r;
  r.rankId = 201;
  r.perspectives[0].dest = mp::BusId{rankBus};
  mixer.rankRoutings[201] = r;
  proc.refreshMixerBuses();
  proc.setStopEngaged(901, true);
  proc.setContinuousControl(9, shoe);

  juce::AudioBuffer<float> buf(outputs, 256);
  std::vector<std::vector<float>> heard(static_cast<size_t>(outputs));
  for (int block = 0; block < 64; ++block) {
    juce::MidiBuffer m;
    if (block == 0) m.addEvent(juce::MidiMessage::noteOn(1, 72, 0.8f), 0);
    buf.clear();
    proc.processBlock(buf, m);
    for (int ch = 0; ch < outputs; ++ch)
      heard[static_cast<size_t>(ch)].insert(heard[static_cast<size_t>(ch)].end(), buf.getReadPointer(ch),
                                            buf.getReadPointer(ch) + 256);
  }
  return heard;
}

float peakOf(const std::vector<float>& x) {
  float p = 0.0f;
  for (float v : x) p = std::max(p, std::fabs(v));
  return p;
}

// #1007: with the shoe closed, a set played through several mixer buses -- a
// multichannel interface with the organ spread over its pairs, or a mixer
// summed into stereo -- sounds as it does through one. Each bus has its own
// swell-box filter memory, so the filter of one bus never hears another's
// signal.
class SwellPerBusTest final : public mp::test::Test {
public:
  SwellPerBusTest() : Test("functional.swell.filter-per-mixer-bus", Category::Functional) {}
  void run() override {
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-swell-per-bus");
    const juce::File odf = writeSwellOrgan(root, /*shaped=*/true);

    for (const int shoe : {0, 127}) {
      const std::string where = shoe == 0 ? "closed" : "open";
      const auto one = playOnBuses(odf, 2, 1, 1, shoe);
      const auto summed = playOnBuses(odf, 2, 3, 2, shoe);
      const auto spread = playOnBuses(odf, 6, 3, 2, shoe);
      MP_CHECK(!one.empty() && !summed.empty() && !spread.empty(), "the organ loads, the box " + where);
      if (one.empty() || summed.empty() || spread.empty()) return;
      MP_CHECK(peakOf(one[0]) > 0.01f, "the box " + where + " sounds, its peak is " + std::to_string(peakOf(one[0])));

      MP_CHECK(summed[0] == one[0] && summed[1] == one[1],
               "the box " + where + ", three buses summed into stereo sound bit for bit as one bus");
      MP_CHECK(spread[2] == one[0] && spread[3] == one[1],
               "the box " + where + ", the rank's own pair of six channels carries bit for bit what one bus does");
      for (const int ch : {0, 1, 4, 5})
        MP_CHECK(peakOf(spread[static_cast<size_t>(ch)]) == 0.0f,
                 "the box " + where + ", channel " + std::to_string(ch + 1) +
                     " of a pair with no rank is silent, its peak is " +
                     std::to_string(peakOf(spread[static_cast<size_t>(ch)])));
    }
    root.deleteRecursively();
  }
};
static SwellPerBusTest g_swellPerBus;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
