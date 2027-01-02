// A small organ and the hands that play it, for the tests of keys, buttons,
// takes and outputs.
#pragma once

#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"

#include <cmath>
#include <functional>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace mp::test {

// `manuals` manuals of 61 keys from note 36, on channels 1 and up. Manual n,
// from 0, is keyboard 701 + n with the division 801 + n and the stop 901 + n
// on switch 1101 + n. Its rank 201 + n has a pipe for the keys 36 to 59, each
// a looped tone. The switches 1190 to 1194 work nothing: buttons are learned
// for them. `right`: the tone is recorded on the right side alone. `switches`
// and `lists`: rows for its own pistons, as a definition writes them.
class SmallOrgan {
public:
  explicit SmallOrgan(const juce::String& folder, int manuals = 1, int uniqueId = 7100, bool right = false,
                      const juce::String& moreSwitches = {}, const juce::String& lists = {}) {
    root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(folder);
    root.deleteRecursively();
    const auto defs = root.getChildFile("OrganDefinitions");
    const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    defs.createDirectory();
    pkg.createDirectory();
    writeTone(pkg.getChildFile("tone.wav"), right);

    juce::String ranks, pipes, layers, attacks, keyboards, divisions, actions, stops, stopRanks, switches;
    for (int m = 0; m < manuals; ++m) {
      const juce::String rank(201 + m), keyboard(701 + m), division(801 + m), stop(901 + m), sw(1101 + m);
      ranks << "<Rank><RankID>" << rank << "</RankID><Name>R" << rank << "</Name></Rank>";
      keyboards << "<Keyboard><KeyboardID>" << keyboard << "</KeyboardID><Name>M" << m + 1
                << "</Name><DefaultInputOutputKeyboardAsgnCode>" << m + 1
                << "</DefaultInputOutputKeyboardAsgnCode><KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys>"
                << "<KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>";
      divisions << "<Division><DivisionID>" << division << "</DivisionID><Name>D" << m + 1 << "</Name></Division>";
      actions << "<KeyAction><SourceKeyboardID>" << keyboard
              << "</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>"
              << division << "</DestDivisionID><ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode>"
              << "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>";
      stops << "<Stop><StopID>" << stop << "</StopID><Name>S" << stop << "</Name><DivisionID>" << division
            << "</DivisionID><ControllingSwitchID>" << sw << "</ControllingSwitchID></Stop>";
      stopRanks << "<StopRank><StopID>" << stop << "</StopID><RankID>" << rank
                << "</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
                << "<NumberOfMappedDivisionInputNodes>24</NumberOfMappedDivisionInputNodes></StopRank>";
      switches << "<Switch><SwitchID>" << sw << "</SwitchID><Name>W" << sw
               << "</Name><Latching>Y</Latching></Switch>";
      for (int k = 0; k < 24; ++k) {
        const juce::String pipe(3000 + 100 * m + k), layer(4000 + 100 * m + k), attack(5000 + 100 * m + k);
        pipes << "<Pipe_SoundEngine01><PipeID>" << pipe << "</PipeID><RankID>" << rank
              << "</RankID><NormalMIDINoteNumber>" << 36 + k << "</NormalMIDINoteNumber></Pipe_SoundEngine01>";
        layers << "<Pipe_SoundEngine01_Layer><LayerID>" << layer << "</LayerID><PipeID>" << pipe
               << "</PipeID></Pipe_SoundEngine01_Layer>";
        attacks << "<Pipe_SoundEngine01_AttackSample><UniqueID>" << attack << "</UniqueID><LayerID>" << layer
                << "</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>";
      }
    }
    for (int s = 1190; s < 1195; ++s)
      switches << "<Switch><SwitchID>" << s << "</SwitchID><Name>W" << s << "</Name><Latching>Y</Latching></Switch>";
    switches << moreSwitches;

    const auto list = [](const char* type, const juce::String& rows) {
      return "<ObjectList ObjectType=\"" + juce::String(type) + "\">" + rows + "</ObjectList>";
    };
    odf = defs.getChildFile("small.Organ_Hauptwerk_xml");
    odf.replaceWithText(
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">" +
        list("_General", "<_General><Identification_Name>" + folder +
                             "</Identification_Name><Identification_UniqueOrganID>" + juce::String(uniqueId) +
                             "</Identification_UniqueOrganID></_General>") +
        list("RequiredInstallationPackage",
             "<RequiredInstallationPackage><InstallationPackageID>1</InstallationPackageID><Name>P</Name>"
             "</RequiredInstallationPackage>") +
        list("Sample",
             "<Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
             "<SampleFilename>tone.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
             "<Pitch_ExactSamplePitch>130.81</Pitch_ExactSamplePitch></Sample>") +
        list("Rank", ranks) + list("Pipe_SoundEngine01", pipes) + list("Pipe_SoundEngine01_Layer", layers) +
        list("Pipe_SoundEngine01_AttackSample", attacks) + list("Keyboard", keyboards) + list("Division", divisions) +
        list("KeyAction", actions) + list("Stop", stops) + list("StopRank", stopRanks) + list("Switch", switches) +
        lists + "</Hauptwerk>");
  }
  ~SmallOrgan() { root.deleteRecursively(); }
  SmallOrgan(const SmallOrgan&) = delete;
  SmallOrgan& operator=(const SmallOrgan&) = delete;

  juce::File root, odf;

private:
  static void writeTone(const juce::File& file, bool right) {
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::FileOutputStream> os(file.createOutputStream());
    juce::StringPairArray meta;
    meta.set("NumSampleLoops", "1");
    meta.set("Loop0Start", "1000");
    meta.set("Loop0End", "47000");
    const int channels = right ? 2 : 1;
    std::unique_ptr<juce::AudioFormatWriter> w(
        fmt.createWriterFor(os.release(), 48000.0, static_cast<unsigned>(channels), 16, meta, 0));
    juce::AudioBuffer<float> tone(channels, 48000);
    tone.clear();
    for (int i = 0; i < 48000; ++i)
      tone.setSample(channels - 1, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 130.81 * i / 48000.0)));
    w->writeFromAudioSampleBuffer(tone, 0, 48000);
  }
};

inline juce::MidiMessage noteOn(int channel, int note, int velocity = 100) {
  return juce::MidiMessage::noteOn(channel, note, static_cast<juce::uint8>(velocity));
}
inline juce::MidiMessage noteOff(int channel, int note) { return juce::MidiMessage::noteOff(channel, note); }
inline juce::MidiMessage control(int channel, int number, int value) {
  return juce::MidiMessage::controllerEvent(channel, number, value);
}

// The program with an organ in it, every stop drawn, played in blocks of 256
// frames at 48 kHz, 5.3 ms each.
class Hands {
public:
  explicit Hands(const juce::File& odf, OrganNetwork::Kind network = OrganNetwork::Kind::Event, int outputs = 2,
                 const std::function<void(MasterpieceProcessor&)>& before = {})
      : out_(outputs, kBlock) {
    juce::AudioProcessor::BusesLayout layout;
    layout.outputBuses.add(outputs == 1   ? juce::AudioChannelSet::mono()
                           : outputs == 2 ? juce::AudioChannelSet::stereo()
                                          : juce::AudioChannelSet::discreteChannels(outputs));
    proc.setBusesLayout(layout);
    proc.setNetworkOverride(network);
    if (before) before(proc);
    proc.prepareToPlay(48000.0, kBlock);
    load(odf);
  }
  ~Hands() { proc.releaseResources(); }

  void load(const juce::File& odf) {
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
    for (const auto& s : proc.stopList()) proc.setStopEngaged(s.stopId, true);
  }

  // One block with these messages: the host's, or from a console.
  void host(std::initializer_list<juce::MidiMessage> messages) {
    juce::MidiBuffer m;
    for (const auto& msg : messages) m.addEvent(msg, 0);
    block(m);
  }
  void from(int device, std::initializer_list<juce::MidiMessage> messages) {
    for (const auto& msg : messages) proc.pushMidi(device, msg);
    run(1);
  }
  void run(int blocks) {
    for (int i = 0; i < blocks; ++i) {
      juce::MidiBuffer none;
      block(none);
    }
  }
  int voices() const { return proc.voiceStats().activeVoices; }
  // Two seconds on, long past every release.
  bool silent() {
    run(400);
    return voices() == 0;
  }
  // The loudest sample of a channel in the block just played.
  float peak(int channel) const { return out_.getMagnitude(channel, 0, kBlock); }

  static constexpr int kBlock = 256;
  MasterpieceProcessor proc;

private:
  void block(juce::MidiBuffer& m) {
    out_.clear();
    proc.processBlock(out_, m);
  }
  juce::AudioBuffer<float> out_;
};

// What a test says of each of the two networks an organ can play through.
inline void onBothNetworks(const std::function<void(OrganNetwork::Kind, const std::string&)>& test) {
  test(OrganNetwork::Kind::Event, " (event network)");
  test(OrganNetwork::Kind::Legacy, " (classic network)");
}

}  // namespace mp::test

#endif
