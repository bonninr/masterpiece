// Voices at the samples' rate (#1591): a set recorded at 48 kHz on a device
// at 96 kHz renders its voices at 48 kHz and raises each bus once. The sound
// is the one the voices give at the device's rate, later by the raise's delay.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {

using mp::test::Category;

juce::File writeRateOrgan(const juce::File& root) {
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
    std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 24, meta, 0));
    juce::AudioBuffer<float> tone(1, 48000);
    // A fundamental and partials up to 9.4 kHz, whole cycles inside the loop.
    for (int i = 0; i < 48000; ++i)
      tone.setSample(0, i, static_cast<float>(0.2 * std::sin(2.0 * 3.14159265358979 * 523.0 * i / 48000.0) +
                                              0.08 * std::sin(2.0 * 3.14159265358979 * 2615.0 * i / 48000.0) +
                                              0.04 * std::sin(2.0 * 3.14159265358979 * 9414.0 * i / 48000.0)));
    w->writeFromAudioSampleBuffer(tone, 0, 48000);
  }
  const auto odf = defs.getChildFile("rate.Organ_Hauptwerk_xml");
  odf.replaceWithText(
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
      "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Native rate</Identification_Name>"
      "<Identification_UniqueOrganID>1591</Identification_UniqueOrganID></_General></ObjectList>"
      "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
      "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
      "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
      "<SampleFilename>tone.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
      "<Pitch_ExactSamplePitch>523.25</Pitch_ExactSamplePitch></Sample></ObjectList>"
      "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>A</Name></Rank></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01\">"
      "<Pipe_SoundEngine01><PipeID>301</PipeID><RankID>201</RankID><NormalMIDINoteNumber>72</NormalMIDINoteNumber></Pipe_SoundEngine01>"
      "<Pipe_SoundEngine01><PipeID>302</PipeID><RankID>201</RankID><NormalMIDINoteNumber>74</NormalMIDINoteNumber></Pipe_SoundEngine01>"
      "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">"
      "<Pipe_SoundEngine01_Layer><LayerID>401</LayerID><PipeID>301</PipeID></Pipe_SoundEngine01_Layer>"
      "<Pipe_SoundEngine01_Layer><LayerID>402</LayerID><PipeID>302</PipeID></Pipe_SoundEngine01_Layer>"
      "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">"
      "<Pipe_SoundEngine01_AttackSample><UniqueID>501</UniqueID><LayerID>401</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>"
      "<Pipe_SoundEngine01_AttackSample><UniqueID>502</UniqueID><LayerID>402</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>"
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
      "</ObjectList></Hauptwerk>");
  return odf;
}

struct Heard {
  std::vector<float> left;
  bool active = false;
  int latency = 0;
};

// The organ on a 96 kHz device, the stop drawn, a key held from the first
// block, `total` frames played in blocks of `frames`. With several outputs the
// rank plays on the second, and what that one gives is heard.
Heard play(const juce::File& odf, bool native, int frames, int total, int outputs = 1) {
  Heard h;
  mp::MasterpieceProcessor proc;
  proc.setNativeRate(native);
  if (outputs > 1) {
    juce::AudioProcessor::BusesLayout layout;
    layout.outputBuses.add(juce::AudioChannelSet::discreteChannels(2 * outputs));
    if (!proc.setBusesLayout(layout)) return h;
    proc.setPairCount(outputs);
  }
  proc.prepareToPlay(96000.0, 256);
  if (!proc.loadOrgan(odf, 0, false).ok) return h;
  if (outputs > 1) {
    proc.setPairCount(outputs);
    proc.setRankRoutes({{201, mp::BusId{2}}});
  }
  h.active = proc.nativeRateActive();
  h.latency = proc.nativeRateLatency();
  proc.setStopEngaged(901, true);
  juce::AudioBuffer<float> buf(2 * outputs, frames);
  for (int done = 0; done < total; done += frames) {
    juce::MidiBuffer m;
    if (done == 0) m.addEvent(juce::MidiMessage::noteOn(1, 72, 0.8f), 0);
    buf.clear();
    proc.processBlock(buf, m);
    for (int s = 0; s < frames; ++s) h.left.push_back(buf.getSample(outputs > 1 ? 2 : 0, s));
  }
  return h;
}

// `a` later by `delay` frames against `ref`, from frame `from` on: the gap in
// dB below `ref`, and the two levels' ratio in dB.
void gapOf(const std::vector<float>& a, const std::vector<float>& ref, int delay, size_t from, double& gap,
           double& level) {
  double diff = 0.0, sig = 0.0, own = 0.0;
  for (size_t i = from; i + static_cast<size_t>(delay) < a.size() && i < ref.size(); ++i) {
    const double x = a[i + static_cast<size_t>(delay)], r = ref[i];
    diff += (x - r) * (x - r);
    sig += r * r;
    own += x * x;
  }
  gap = 10.0 * std::log10(std::max(diff, 1.0e-30) / std::max(sig, 1.0e-30));
  level = 10.0 * std::log10(std::max(own, 1.0e-30) / std::max(sig, 1.0e-30));
}

class NativeRateTest final : public mp::test::Test {
public:
  NativeRateTest() : Test("functional.voice.native-rate", Category::Functional) {}

  void run() override {
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_native_rate_test");
    const auto odf = writeRateOrgan(root);
    // Even blocks, and odd ones, which leave a frame over for the next block.
    for (const int frames : {256, 255, 64}) {
      const int total = frames * (96000 / frames);
      const Heard device = play(odf, false, frames, total);
      const Heard native = play(odf, true, frames, total);
      const std::string name = std::to_string(frames) + " frames";
      MP_CHECK(!device.left.empty() && device.left.size() == native.left.size(), name + ": both runs sound");
      if (device.left.empty() || device.left.size() != native.left.size()) continue;
      MP_CHECK(!device.active && device.latency == 0, name + ": off, the voices render at the device's rate");
      MP_CHECK(native.active && native.latency == mp::HalfBandUpsampler::kDelay,
               name + ": on, the voices render at the samples' rate and report the raise's delay");
      double gap = 0.0, level = 0.0;
      gapOf(native.left, device.left, native.latency, 9600, gap, level);
      std::printf("        %s: at the samples' rate differs %.1f dB below the sound, level %+.2f dB\n", name.c_str(), gap,
                  level);
      MP_CHECK(std::fabs(level) < 0.1, name + ": the level holds: " + std::to_string(level) + " dB");
      MP_CHECK(gap < -40.0, name + ": the sound is the device-rate one: " + std::to_string(gap) + " dB");
      // Each output raises its own voices, on the thread that finishes it.
      const Heard several = play(odf, true, frames, total, 3);
      MP_CHECK(several.active && several.left.size() == native.left.size(), name + ": three outputs sound");
      if (several.left.size() != native.left.size()) continue;
      gapOf(several.left, native.left, 0, 0, gap, level);
      MP_CHECK(std::fabs(level) < 0.01 && gap < -100.0,
               name + ": the second of three outputs gives the sound of one alone: " + std::to_string(gap) + " dB");
    }
    root.deleteRecursively();
  }
};
static NativeRateTest g_nativeRate;

// Outputs that play into the first one: the threads share what each output
// does on its own, and the first still hears every output that feeds it.
class SharedSendsTest final : public mp::test::Test {
public:
  SharedSendsTest() : Test("functional.output.shared-sends", Category::Functional) {}

  struct Result {
    std::vector<float> first, second;
    int64_t shared = 0;
  };

  static Result sound(const juce::File& odf, bool native, int threads) {
    Result r;
    mp::MasterpieceProcessor proc;
    proc.setNativeRate(native);
    juce::AudioProcessor::BusesLayout layout;
    layout.outputBuses.add(juce::AudioChannelSet::discreteChannels(6));
    if (!proc.setBusesLayout(layout)) return r;
    proc.prepareToPlay(96000.0, 256);
    if (!proc.loadOrgan(odf, 0, false).ok) return r;
    proc.setPairCount(3);
    proc.setRankRoutes({{201, mp::BusId{2}}});
    proc.setOutputSends(2, {1});
    proc.setOutputSends(3, {1});
    // One voice is enough for a thread, so two voices are shared.
    const_cast<mp::VoiceEngine&>(proc.voiceEngine()).setShareFrom(0.0);
    const_cast<mp::VoiceEngine&>(proc.voiceEngine()).setRenderThreads(threads, 1);
    const int64_t before = proc.voiceEngine().sharedTaskRuns();
    proc.setStopEngaged(901, true);
    juce::AudioBuffer<float> buf(6, 256);
    for (int block = 0; block < 200; ++block) {
      juce::MidiBuffer m;
      if (block == 0) {
        m.addEvent(juce::MidiMessage::noteOn(1, 72, 0.8f), 0);
        m.addEvent(juce::MidiMessage::noteOn(1, 74, 0.8f), 0);
      }
      buf.clear();
      proc.processBlock(buf, m);
      for (int s = 0; s < 256; ++s) {
        r.first.push_back(buf.getSample(0, s));
        r.second.push_back(buf.getSample(2, s));
      }
    }
    r.shared = proc.voiceEngine().sharedTaskRuns() - before;
    return r;
  }

  void run() override {
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_shared_sends_test");
    const auto odf = writeRateOrgan(root);
    for (const bool native : {false, true}) {
      const std::string name = native ? "samples' rate" : "device's rate";
      const Result alone = sound(odf, native, 1), several = sound(odf, native, 4);
      MP_CHECK(!alone.first.empty() && alone.first.size() == several.first.size(), name + ": both runs sound");
      if (alone.first.empty() || alone.first.size() != several.first.size()) continue;
      MP_CHECK(alone.shared == 0 && several.shared > 0, name + ": four threads share the outputs");
      float peak = 0.0f;
      for (const float v : alone.first) peak = std::max(peak, std::fabs(v));
      MP_CHECK(peak > 0.01f, name + ": the first output hears the second");
      double gap = 0.0, level = 0.0;
      gapOf(several.first, alone.first, 0, 0, gap, level);
      MP_CHECK(gap < -100.0, name + ": the first output is the same: " + std::to_string(gap) + " dB");
      gapOf(several.second, alone.second, 0, 0, gap, level);
      MP_CHECK(gap < -100.0, name + ": and the second: " + std::to_string(gap) + " dB");
    }
    root.deleteRecursively();
  }
};
static SharedSendsTest g_sharedSends;

// A box and an output with nothing sounding are left out of the block. A note
// after a silence, with the shoe moved meanwhile, sounds as if they never were.
class QuietOutputsTest final : public mp::test::Test {
public:
  QuietOutputsTest() : Test("functional.output.quiet-outputs", Category::Functional) {}

  struct Result {
    std::vector<float> heard;
    int quietWhileSilent = 0, quietWhilePlaying = 0;
  };

  static juce::File writeBoxedOrgan(const juce::File& root) {
    const auto odf = writeRateOrgan(root);
    juce::String boxes;
    for (const int pipe : {301, 302})
      boxes << "<EnclosurePipe><EnclosureID>1</EnclosureID><PipeID>" << pipe << "</PipeID>"
               "<FiltParamWhenClsd_OverallAttnDb>12</FiltParamWhenClsd_OverallAttnDb>"
               "<FiltParamWhenClsd_MaxFreqHz>440</FiltParamWhenClsd_MaxFreqHz>"
               "<FiltParamWhenClsd_MinFreqHz>3000</FiltParamWhenClsd_MinFreqHz>"
               "<FiltParamWhenClsd_ExtraAttnAtMinDb>9</FiltParamWhenClsd_ExtraAttnAtMinDb>"
               "<FiltParamWhenOpen_MaxFreqHz>3500</FiltParamWhenOpen_MaxFreqHz>"
               "<FiltParamWhenOpen_MinFreqHz>9000</FiltParamWhenOpen_MinFreqHz></EnclosurePipe>";
    odf.replaceWithText(odf.loadFileAsString().replace(
        "</ObjectList></Hauptwerk>",
        "</ObjectList><ObjectList ObjectType=\"Enclosure\"><Enclosure><EnclosureID>1</EnclosureID><Name>Swell</Name>"
        "<ShutterPositionContinuousControlID>9</ShutterPositionContinuousControlID></Enclosure></ObjectList>"
        "<ObjectList ObjectType=\"ContinuousControl\"><ContinuousControl><ControlID>9</ControlID><Name>Shoe</Name>"
        "<DefaultValue>127</DefaultValue></ContinuousControl></ObjectList><ObjectList ObjectType=\"EnclosurePipe\">" +
            boxes + "</ObjectList></Hauptwerk>"));
    return odf;
  }

  // A note, five seconds of silence with the shoe closed in the middle, then
  // a note with the shoe opening under it. Every output channel, in order.
  static Result sound(const juce::File& odf, double rate, bool skip, int pairs, bool sends) {
    Result r;
    mp::MasterpieceProcessor proc;
    proc.setSkipQuiet(skip);
    juce::AudioProcessor::BusesLayout layout;
    layout.outputBuses.add(juce::AudioChannelSet::discreteChannels(2 * pairs));
    if (!proc.setBusesLayout(layout)) return r;
    proc.prepareToPlay(rate, 256);
    if (!proc.loadOrgan(odf, 0, false).ok) return r;
    proc.setPairCount(pairs);
    proc.setRankRoutes({{201, mp::BusId{2}}});
    if (sends) proc.setOutputSends(2, {1});
    proc.setStopEngaged(901, true);
    juce::AudioBuffer<float> buf(2 * pairs, 256);
    const int second = static_cast<int>(rate / 256.0);
    for (int block = 0; block < 8 * second; ++block) {
      juce::MidiBuffer m;
      if (block == 0 || block == 6 * second) m.addEvent(juce::MidiMessage::noteOn(1, 72, 0.8f), 0);
      if (block == second) m.addEvent(juce::MidiMessage::noteOff(1, 72), 0);
      if (block == 4 * second) proc.setContinuousControl(9, 0);
      if (block >= 7 * second) proc.setContinuousControl(9, std::min(127, block - 7 * second));
      buf.clear();
      proc.processBlock(buf, m);
      for (int c = 0; c < 2 * pairs; ++c) r.heard.insert(r.heard.end(), buf.getReadPointer(c), buf.getReadPointer(c) + 256);
      if (block == 5 * second) r.quietWhileSilent = proc.quietOutputs();
      // One shorter block in the silence: what the outputs hold is read anew.
      if (block == 5 * second + 10) {
        juce::AudioBuffer<float> part(buf.getArrayOfWritePointers(), 2 * pairs, 128);
        juce::MidiBuffer none;
        part.clear();
        proc.processBlock(part, none);
      }
      // Two seconds and more after that block: the others are silent again.
      if (block == 8 * second - 1) r.quietWhilePlaying = proc.quietOutputs();
    }
    return r;
  }

  void run() override {
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_quiet_outputs_test");
    const auto odf = writeBoxedOrgan(root);
    for (const double rate : {48000.0, 96000.0})
      for (const bool sends : {false, true}) {
        const std::string name = std::to_string(static_cast<int>(rate)) + (sends ? " Hz with sends" : " Hz");
        const Result all = sound(odf, rate, false, 4, sends), left = sound(odf, rate, true, 4, sends);
        MP_CHECK(!all.heard.empty() && all.heard.size() == left.heard.size(), name + ": both runs sound");
        if (all.heard.empty() || all.heard.size() != left.heard.size()) continue;
        float peak = 0.0f, gap = 0.0f;
        for (size_t i = 0; i < all.heard.size(); ++i) {
          peak = std::max(peak, std::fabs(all.heard[i]));
          gap = std::max(gap, std::fabs(all.heard[i] - left.heard[i]));
        }
        MP_CHECK(peak > 0.01f, name + ": the notes sound");
        MP_CHECK(gap < 1.0e-5f, name + ": no sample differs, at most " + std::to_string(gap));
        MP_CHECK(all.quietWhileSilent == 0, name + ": off, every output is worked");
        MP_CHECK(left.quietWhileSilent == 4, name + ": silent, the four outputs are left out, got " + std::to_string(left.quietWhileSilent));
        MP_CHECK(left.quietWhilePlaying == 3, name + ": a note brings its own output back, got " + std::to_string(left.quietWhilePlaying));
      }
    root.deleteRecursively();
  }
};
static QuietOutputsTest g_quietOutputs;

}  // namespace

#endif
