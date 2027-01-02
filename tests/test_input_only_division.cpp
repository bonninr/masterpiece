// A division played through its inputs alone (#1228). Barritt's Sherborne
// reaches each division from its keyboard by a plain key action, with no
// key switches; the division's input switch, through the stop's node, opens
// the pipe's pallet, and the stops name only their action noises. Nothing
// closed the inputs, and only the noises sounded.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <cmath>
#include <string>

namespace {

using mp::test::Category;

std::string sw(int id, const char* name, bool latching) {
  return "<Switch><SwitchID>" + std::to_string(id) + "</SwitchID><Name>" + name + "</Name><Latching>" +
         (latching ? "Y" : "N") + "</Latching><DefaultToEngaged>N</DefaultToEngaged></Switch>";
}

// Keyboard 2 plays division 3 by a key action. Input 33060 (middle C) opens
// pallet 7060 while the stop's knob 1302 is drawn.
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
  const auto odf = defs.getChildFile("inputs.Organ_Hauptwerk_xml");
  odf.replaceWithText(juce::String(
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
      "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Input-only division</Identification_Name>"
      "<Identification_UniqueOrganID>1228</Identification_UniqueOrganID></_General></ObjectList>"
      "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
      "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
      "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
      "<SampleFilename>tone.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
      "<Pitch_ExactSamplePitch>261.63</Pitch_ExactSamplePitch></Sample></ObjectList>"
      "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>Open Diapason</Name></Rank>"
      "<Rank><RankID>202</RankID><Name>Stopped Diapason</Name></Rank></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01\"><Pipe_SoundEngine01><PipeID>301</PipeID><RankID>201</RankID>"
      "<ControllingPalletSwitchID>7060</ControllingPalletSwitchID>"
      "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></Pipe_SoundEngine01>"
      "<Pipe_SoundEngine01><PipeID>302</PipeID><RankID>202</RankID>"
      "<ControllingPalletSwitchID>7160</ControllingPalletSwitchID>"
      "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></Pipe_SoundEngine01></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\"><Pipe_SoundEngine01_Layer><LayerID>401</LayerID>"
      "<PipeID>301</PipeID></Pipe_SoundEngine01_Layer><Pipe_SoundEngine01_Layer><LayerID>402</LayerID>"
      "<PipeID>302</PipeID></Pipe_SoundEngine01_Layer></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\"><Pipe_SoundEngine01_AttackSample><UniqueID>501</UniqueID>"
      "<LayerID>401</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>"
      "<Pipe_SoundEngine01_AttackSample><UniqueID>502</UniqueID>"
      "<LayerID>402</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample></ObjectList>"
      "<ObjectList ObjectType=\"Keyboard\">"
      "<Keyboard><KeyboardID>2</KeyboardID><Name>Great</Name><DefaultInputOutputKeyboardAsgnCode>2</DefaultInputOutputKeyboardAsgnCode>"
      "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey>"
      "<Hint_PrimaryAssociatedDivisionID>3</Hint_PrimaryAssociatedDivisionID></Keyboard>"
      "<Keyboard><KeyboardID>3</KeyboardID><Name>Swell</Name><DefaultInputOutputKeyboardAsgnCode>3</DefaultInputOutputKeyboardAsgnCode>"
      "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey>"
      "<Hint_PrimaryAssociatedDivisionID>4</Hint_PrimaryAssociatedDivisionID></Keyboard></ObjectList>"
      "<ObjectList ObjectType=\"Division\"><Division><DivisionID>3</DivisionID><Name>Great</Name></Division>"
      "<Division><DivisionID>4</DivisionID><Name>Swell</Name></Division></ObjectList>"
      "<ObjectList ObjectType=\"KeyAction\"><KeyAction><SourceKeyboardID>2</SourceKeyboardID>"
      "<DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>3</DestDivisionID>"
      "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode>"
      "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>"
      "<KeyAction><SourceKeyboardID>3</SourceKeyboardID>"
      "<DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>4</DestDivisionID>"
      "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode>"
      "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>"
      "<KeyAction><SourceKeyboardID>2</SourceKeyboardID><DestIsKeyboardNotDivision>Y</DestIsKeyboardNotDivision>"
      "<DestKeyboardID>3</DestKeyboardID><ConditionSwitchID>1500</ConditionSwitchID>"
      "<ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged>"
      "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode>"
      "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction></ObjectList>"
      "<ObjectList ObjectType=\"DivisionInput\"><DivisionInput><DivisionID>3</DivisionID><SwitchID>33060</SwitchID>"
      "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></DivisionInput>"
      "<DivisionInput><DivisionID>4</DivisionID><SwitchID>34060</SwitchID>"
      "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></DivisionInput></ObjectList>"
      "<ObjectList ObjectType=\"Stop\"><Stop><StopID>901</StopID><Name>Gt. Open Diapason 8</Name><DivisionID>3</DivisionID>"
      "<ControllingSwitchID>1302</ControllingSwitchID></Stop>"
      "<Stop><StopID>902</StopID><Name>Sw. Stopped Diapason 8</Name><DivisionID>4</DivisionID>"
      "<ControllingSwitchID>1402</ControllingSwitchID></Stop></ObjectList>"
      "<ObjectList ObjectType=\"Switch\">" +
      sw(1302, "Gt. Open Diapason 8", true) + sw(33060, "Gt input 60", false) + sw(7060, "Pallet 60", false) +
      sw(1402, "Sw. Stopped Diapason 8", true) + sw(34060, "Sw input 60", false) + sw(7160, "Sw pallet 60", false) +
      sw(1500, "Swell to Great", true) +
      "</ObjectList><ObjectList ObjectType=\"SwitchLinkage\"><SwitchLinkage><SourceSwitchID>33060</SourceSwitchID>"
      "<DestSwitchID>7060</DestSwitchID><ConditionSwitchID>1302</ConditionSwitchID>"
      "<ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged><SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged>"
      "<EngageLinkActionCode>1</EngageLinkActionCode><DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>"
      "<SwitchLinkage><SourceSwitchID>34060</SourceSwitchID>"
      "<DestSwitchID>7160</DestSwitchID><ConditionSwitchID>1402</ConditionSwitchID>"
      "<ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged><SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged>"
      "<EngageLinkActionCode>1</EngageLinkActionCode><DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>"
      "</ObjectList></Hauptwerk>"));
  return odf;
}

class InputOnlyDivisionTest final : public mp::test::Test {
public:
  InputOnlyDivisionTest() : Test("functional.control.input-only-division", Category::Functional) {}
  void run() override {
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-input-only-division");
    const juce::File odf = writeOrgan(root);
    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(odf);
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      proc.clearChannelAssignments();
      proc.setKeyboardForChannel(1, 2);
      juce::AudioBuffer<float> buf(2, 256);
      auto block = [&](juce::MidiBuffer m) {
        buf.clear();
        proc.processBlock(buf, m);
      };
      auto key = [&](bool down) {
        juce::MidiBuffer m;
        m.addEvent(down ? juce::MidiMessage::noteOn(1, 60, 0.8f) : juce::MidiMessage::noteOff(1, 60), 0);
        block(m);
        for (int i = 0; i < 4; ++i) block({});
      };
      auto quiet = [&] {
        for (int i = 0; i < 400; ++i) block({});
      };
      auto voices = [&] { return proc.voiceStats().activeVoices; };
      auto played = [&](const std::string& what, int expected) {
        block({});
        key(true);
        const int v = voices();
        MP_CHECK(v == expected, what + ": " + std::to_string(v) + " voice(s), " + std::to_string(expected) + " expected");
        key(false);
        quiet();
        MP_CHECK(voices() == 0, what + ": silent again once the key is up");
      };

      played("nothing drawn, the key is silent", 0);
      proc.setSwitchEngaged(1302, true);
      played("the stop drawn, the key closes the division's input and the pipe sounds", 1);
      proc.setSwitchEngaged(1302, false);
      played("the stop pushed in, silent again", 0);

      // The Swell's stop drawn, played from the Great through the organ's
      // Swell to Great: the coupler closes the Swell's input (#1228).
      proc.setSwitchEngaged(1402, true);
      played("Swell drawn, no coupler: the Great's key is silent", 0);
      proc.setSwitchEngaged(1500, true);
      played("Swell to Great: the Great's key sounds the Swell's pipe", 1);
      proc.setSwitchEngaged(1302, true);
      played("and with the Great's own stop, both", 2);
      proc.setSwitchEngaged(1500, false);
      proc.setSwitchEngaged(1302, false);
      settings.deleteFile();
    }
    // The program couplers reach the Swell the same way.
    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(odf);
      proc.prepareToPlay(48000.0, 256);
      proc.setProgramCouplers(true);
      proc.keepLoadingChoiceForSession();
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads with the extra couplers");
      proc.clearChannelAssignments();
      proc.setKeyboardForChannel(1, 2);
      juce::AudioBuffer<float> buf(2, 256);
      auto block = [&](juce::MidiBuffer m) {
        buf.clear();
        proc.processBlock(buf, m);
      };
      mp::Id swellToGreat = 0;
      for (const auto& c : proc.programCouplerList())
        if (c.destDivision == 3 && c.srcDivision == 4 && c.shift == 0 && c.extreme == 0) swellToGreat = c.switchId;
      MP_CHECK(swellToGreat != 0, "an extra Swell to Great 8' is there");
      proc.setSwitchEngaged(1402, true);
      proc.setSwitchEngaged(swellToGreat, true);
      juce::MidiBuffer down;
      down.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
      block(down);
      for (int i = 0; i < 4; ++i) block({});
      MP_CHECK(proc.voiceStats().activeVoices == 1,
               "the extra Swell to Great sounds the Swell's pipe: " + std::to_string(proc.voiceStats().activeVoices));
      juce::MidiBuffer up;
      up.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
      block(up);
      proc.setProgramCouplers(false);
      settings.deleteFile();
    }
    root.deleteRecursively();
  }
};
InputOnlyDivisionTest g_inputOnlyDivision;

// The same organ with a stereo sample of its own for each stop, and the Great
// as the pedal.
juce::File writeTwoSamples(const juce::File& root) {
  const auto odf = writeOrgan(root);
  const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
  for (const char* name : {"tone.wav", "tone2.wav"}) {
    const auto file = pkg.getChildFile(name);
    file.deleteFile();
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::FileOutputStream> os(file.createOutputStream());
    std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 2, 16, {}, 0));
    juce::AudioBuffer<float> tone(2, 48000);
    for (int i = 0; i < 48000; ++i)
      for (int c = 0; c < 2; ++c)
        tone.setSample(c, i, static_cast<float>((0.3 - 0.1 * c) * std::sin(2.0 * 3.14159265 * 261.63 * i / 48000.0)));
    w->writeFromAudioSampleBuffer(tone, 0, 48000);
  }
  const auto sample = [](int id, const char* file) {
    return "<Sample><SampleID>" + juce::String(id) + "</SampleID><InstallationPackageID>1</InstallationPackageID>"
           "<SampleFilename>" + file + "</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
           "<Pitch_ExactSamplePitch>261.63</Pitch_ExactSamplePitch></Sample>";
  };
  auto text = odf.loadFileAsString();
  text = text.replace(sample(101, "tone.wav"), sample(101, "tone.wav") + sample(102, "tone2.wav"));
  text = text.replace("<LayerID>402</LayerID><SampleID>101</SampleID>", "<LayerID>402</LayerID><SampleID>102</SampleID>");
  text = text.replace("<Name>Great</Name><DefaultInputOutputKeyboardAsgnCode>2<", "<Name>Great</Name><DefaultInputOutputKeyboardAsgnCode>1<");
  odf.replaceWithText(text, false, false, "\n");
  return odf;
}

// A stop played through its pallets is left out with its pipes (#1228), and
// the pedal's ranks behind pallets are the pedal's for Mono pedal.
class PalletStopLeftOutTest final : public mp::test::Test {
public:
  PalletStopLeftOutTest() : Test("functional.control.pallet-stop-left-out", Category::Functional) {}
  void run() override {
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-pallet-stop-left-out");
    const juce::File odf = writeTwoSamples(root);
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      juce::AudioBuffer<float> buf(2, 256);
      // The voices of a key on the Great, on channel 1, or the Swell, on 2.
      const auto voices = [&](int channel) {
        proc.clearChannelAssignments();
        proc.setKeyboardForChannel(1, 2);
        proc.setKeyboardForChannel(2, 3);
        const auto block = [&](const juce::MidiMessage* m) {
          juce::MidiBuffer midi;
          if (m != nullptr) midi.addEvent(*m, 0);
          buf.clear();
          proc.processBlock(buf, midi);
        };
        const auto down = juce::MidiMessage::noteOn(channel, 60, 0.8f), up = juce::MidiMessage::noteOff(channel, 60);
        block(nullptr);
        block(&down);
        for (int i = 0; i < 4; ++i) block(nullptr);
        const int sounding = proc.voiceStats().activeVoices;
        block(&up);
        for (int i = 0; i < 400; ++i) block(nullptr);
        return sounding;
      };
      const auto open = [&] {
        proc.saveEverythingPending();  // as the program does before a load
        MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
        proc.setSwitchEngaged(1302, true);
        proc.setSwitchEngaged(1402, true);
        return proc.sampleLibrary().residentBytes();
      };
      const auto whole = open();
      MP_CHECK(voices(1) == 1 && voices(2) == 1, "both stops play");

      proc.setMonoPedal(true);
      const auto mono = open();
      MP_CHECK(mono < whole * 4 / 5 && mono > whole / 2,
               "with Mono pedal the pedal's pipe alone is in mono: " + std::to_string(mono) + " of " + std::to_string(whole));
      proc.setMonoPedal(false);

      proc.setExcludedStops({901});
      const auto without = open();
      MP_CHECK(!proc.stopLoaded(901) && proc.stopLoaded(902), "the stop left out is not loaded");
      MP_CHECK(without < whole * 3 / 5, "its pipe takes no memory: " + std::to_string(without) + " of " + std::to_string(whole));
      const int great = voices(1), swell = voices(2);
      MP_CHECK(great == 0 && swell == 1, "and is silent, the other plays: " + std::to_string(great) + ", " + std::to_string(swell));
      proc.setExcludedStops({});
      open();
      MP_CHECK(proc.stopLoaded(901) && voices(1) == 1, "chosen again, it plays");
    }
    root.deleteRecursively();
  }
};
PalletStopLeftOutTest g_palletStopLeftOut;

}  // namespace

#endif
