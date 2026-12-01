// A keyboard whose row names no division, wired to its division only through
// its keys' switches. Version 3 of the format writes keyboards this way: the
// Cembalo Mietke's two manuals carry no Hint_PrimaryAssociatedDivisionID, and
// each key switch closes the input of its own manual's division. Taken for
// keyboards of no division, the upper manual played the lower manual's stops
// as well as its own, and the coupler from the lower manual onto the upper
// added nothing.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <cmath>
#include <string>

namespace {

using mp::test::Category;

std::string pipe(int id, int rank) {
  return "<Pipe_SoundEngine01><PipeID>" + std::to_string(id) + "</PipeID><RankID>" + std::to_string(rank) +
         "</RankID><NormalMIDINoteNumber>60</NormalMIDINoteNumber></Pipe_SoundEngine01>";
}

std::string layer(int id) {
  return "<Pipe_SoundEngine01_Layer><LayerID>" + std::to_string(id + 100) + "</LayerID><PipeID>" +
         std::to_string(id) + "</PipeID></Pipe_SoundEngine01_Layer>";
}

std::string attack(int id) {
  return "<Pipe_SoundEngine01_AttackSample><UniqueID>" + std::to_string(id + 200) + "</UniqueID><LayerID>" +
         std::to_string(id + 100) + "</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>";
}

std::string sw(int id, const char* name, bool latching) {
  return "<Switch><SwitchID>" + std::to_string(id) + "</SwitchID><Name>" + name + "</Name><Latching>" +
         (latching ? "Y" : "N") + "</Latching></Switch>";
}

std::string stop(int id, const char* name, int division, int knob) {
  return "<Stop><StopID>" + std::to_string(id) + "</StopID><Name>" + name + "</Name><DivisionID>" +
         std::to_string(division) + "</DivisionID><ControllingSwitchID>" + std::to_string(knob) +
         "</ControllingSwitchID></Stop>";
}

std::string stopRank(int id, int rank) {
  return "<StopRank><StopID>" + std::to_string(id) + "</StopID><RankID>" + std::to_string(rank) +
         "</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>29</MIDINoteNumOfFirstMappedDivisionInputNode>"
         "<NumberOfMappedDivisionInputNodes>61</NumberOfMappedDivisionInputNodes></StopRank>";
}

std::string link(int from, int to) {
  return "<SwitchLinkage><SourceSwitchID>" + std::to_string(from) + "</SourceSwitchID><DestSwitchID>" +
         std::to_string(to) + "</DestSwitchID><SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged>"
         "<EngageLinkActionCode>1</EngageLinkActionCode><DisengageLinkActionCode>2</DisengageLinkActionCode>"
         "</SwitchLinkage>";
}

std::string keyboard(int id, const char* name) {
  return "<Keyboard><KeyboardID>" + std::to_string(id) + "</KeyboardID><Name>" + name +
         "</Name><DefaultInputOutputKeyboardAsgnCode>" + std::to_string(id) +
         "</DefaultInputOutputKeyboardAsgnCode></Keyboard>";
}

// Keyboard 2, the lower manual: key C4 is switch 3060, closing input 32060 of
// division 2 (the lower 8'). Keyboard 3, the upper manual: switch 4060 closes
// input 33060 of division 3 (the upper 8'). The coupler (1304) carries the
// lower manual's keys onto the upper keyboard.
juce::File writeOrgan(const juce::File& root) {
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
      tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 261.63 * i / 48000.0)));
    w->writeFromAudioSampleBuffer(tone, 0, 48000);
  }
  const auto odf = defs.getChildFile("cembalo.Organ_Hauptwerk_xml");
  odf.replaceWithText(juce::String(
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
      "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Keyboard division from keys</Identification_Name>"
      "<Identification_UniqueOrganID>377</Identification_UniqueOrganID></_General></ObjectList>"
      "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
      "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
      "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
      "<SampleFilename>tone.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
      "<Pitch_ExactSamplePitch>261.63</Pitch_ExactSamplePitch></Sample></ObjectList>"
      "<ObjectList ObjectType=\"Rank\"><Rank><RankID>200</RankID><Name>8 lower</Name></Rank>"
      "<Rank><RankID>430</RankID><Name>8 upper</Name></Rank></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01\">" +
      pipe(301, 200) + pipe(302, 430) +
      "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">" + layer(301) + layer(302) +
      "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">" + attack(301) + attack(302) +
      "</ObjectList><ObjectList ObjectType=\"Keyboard\">" + keyboard(2, "1.lowest") + keyboard(3, "2.lowest") +
      "</ObjectList><ObjectList ObjectType=\"Division\"><Division><DivisionID>2</DivisionID><Name>2</Name></Division>"
      "<Division><DivisionID>3</DivisionID><Name>3</Name></Division></ObjectList>"
      "<ObjectList ObjectType=\"KeyboardKey\">"
      "<KeyboardKey><KeyboardID>2</KeyboardID><SwitchID>3060</SwitchID><NormalMIDINoteNumber>60</NormalMIDINoteNumber></KeyboardKey>"
      "<KeyboardKey><KeyboardID>3</KeyboardID><SwitchID>4060</SwitchID><NormalMIDINoteNumber>60</NormalMIDINoteNumber></KeyboardKey>"
      "</ObjectList><ObjectList ObjectType=\"DivisionInput\">"
      "<DivisionInput><DivisionID>2</DivisionID><SwitchID>32060</SwitchID><NormalMIDINoteNumber>60</NormalMIDINoteNumber></DivisionInput>"
      "<DivisionInput><DivisionID>3</DivisionID><SwitchID>33060</SwitchID><NormalMIDINoteNumber>60</NormalMIDINoteNumber></DivisionInput>"
      "</ObjectList><ObjectList ObjectType=\"KeyAction\"><KeyAction><SourceKeyboardID>2</SourceKeyboardID>"
      "<DestIsKeyboardNotDivision>Y</DestIsKeyboardNotDivision><DestKeyboardID>3</DestKeyboardID>"
      "<Conditional>Y</Conditional><ConditionSwitchID>1304</ConditionSwitchID>"
      "<ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged><ActionTypeCode>1</ActionTypeCode>"
      "<MIDINoteNumOfFirstSourceKey>29</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys>"
      "<MIDINoteNumberIncrement>0</MIDINoteNumberIncrement></KeyAction></ObjectList>"
      "<ObjectList ObjectType=\"Stop\">" +
      stop(20, "8 - lower manual", 2, 1920) + stop(43, "8 - upper manual", 3, 1943) +
      "</ObjectList><ObjectList ObjectType=\"StopRank\">" + stopRank(20, 200) + stopRank(43, 430) +
      "</ObjectList><ObjectList ObjectType=\"Switch\">" +
      sw(1920, "8 - lower manual", true) + sw(1943, "8 - upper manual", true) + sw(1304, "Coupler", true) +
      sw(3060, "lower key 60", false) + sw(4060, "upper key 60", false) + sw(32060, "lower input 60", false) +
      sw(33060, "upper input 60", false) +
      "</ObjectList><ObjectList ObjectType=\"SwitchLinkage\">" + link(3060, 32060) + link(4060, 33060) +
      "</ObjectList></Hauptwerk>"));
  return odf;
}

class KeyboardDivisionFromKeysTest final : public mp::test::Test {
public:
  KeyboardDivisionFromKeysTest()
      : Test("functional.control.keyboard-division-from-keys", Category::Functional) {}
  void run() override {
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-keyboard-division-from-keys");
    const juce::File odf = writeOrgan(root);
    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(odf);
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      juce::AudioBuffer<float> buf(2, 256);
      auto block = [&](juce::MidiBuffer m) {
        buf.clear();
        proc.processBlock(buf, m);
      };
      auto quiet = [&] {
        for (int i = 0; i < 400; ++i) block({});
      };
      auto played = [&](int keyboard, const std::string& what, int expected) {
        proc.clearChannelAssignments();
        proc.setKeyboardForChannel(1, keyboard);
        block({});
        juce::MidiBuffer down;
        down.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
        block(down);
        for (int i = 0; i < 4; ++i) block({});
        const int v = proc.voiceStats().activeVoices;
        MP_CHECK(v == expected, what + ": " + std::to_string(v) + " voice(s), " + std::to_string(expected) + " expected");
        juce::MidiBuffer up;
        up.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
        block(up);
        quiet();
      };

      proc.setStopEngaged(20, true);
      played(2, "the lower 8' sounds from the lower manual", 1);
      played(3, "the upper manual leaves the lower manual's stop alone", 0);
      proc.setStopEngaged(20, false);
      proc.setStopEngaged(43, true);
      played(3, "the upper 8' sounds from the upper manual", 1);
      played(2, "the lower manual, coupler off, leaves the upper 8' alone", 0);
      proc.setSwitchEngaged(1304, true);
      played(2, "the coupler brings the upper 8' onto the lower manual", 1);
      proc.setStopEngaged(20, true);
      played(2, "both 8's from the lower manual, coupler on", 2);
      proc.setSwitchEngaged(1304, false);
      played(2, "the coupler off again, the lower 8' alone", 1);
      settings.deleteFile();
    }
    root.deleteRecursively();
  }
};
KeyboardDivisionFromKeysTest g_keyboardDivisionFromKeys;

}  // namespace

#endif
