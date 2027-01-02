// The level meter's last lamp: lit when an output goes over full scale, for
// two seconds, and only then.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/Ui.h"

#include <cmath>
#include <cstdlib>
#include <string>

namespace {

using mp::test::Category;

// Two pipes at -3 dBFS each: one stays under full scale, both go over.
juce::File writeLoudOrgan(const juce::File& root) {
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
    for (int i = 0; i < 48000; ++i)
      tone.setSample(0, i, static_cast<float>(0.7 * std::sin(2.0 * 3.14159265358979 * 523.0 * i / 48000.0)));
    w->writeFromAudioSampleBuffer(tone, 0, 48000);
  }
  const auto odf = defs.getChildFile("loud.Organ_Hauptwerk_xml");
  odf.replaceWithText(
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
      "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Loud</Identification_Name>"
      "<Identification_UniqueOrganID>1592</Identification_UniqueOrganID></_General></ObjectList>"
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

class OverLampTest final : public mp::test::Test {
public:
  OverLampTest() : Test("functional.ui.over-lamp", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_over_lamp_test");
    const auto odf = writeLoudOrgan(root);
    root.getChildFile("data").createDirectory();
    const auto previous = mp::dataFolder();
    mp::setDataFolder(root.getChildFile("data"));
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      proc.setStopEngaged(901, true);
      juce::AudioBuffer<float> buf(2, 256);
      const auto play = [&](int note, bool down, int blocks) {
        juce::MidiBuffer m;
        if (note > 0)
          m.addEvent(down ? juce::MidiMessage::noteOn(1, note, 0.8f) : juce::MidiMessage::noteOff(1, note), 0);
        for (int b = 0; b < blocks; ++b) {
          buf.clear();
          proc.processBlock(buf, m);
          m.clear();
        }
      };
      mp::ui::LevelMeter meter(proc);
      meter.setSize(160, 24);
      play(72, true, 100);
      meter.look();
      MP_CHECK(proc.outputPeak(0) > 0.5f, "one pipe sounds: " + std::to_string(proc.outputPeak(0)));
      MP_CHECK(proc.outputOvers(0) == 0 && !meter.over(0) && !meter.over(1), "and stays under full scale");
      play(74, true, 100);
      const auto overs = proc.outputOvers(0);
      MP_CHECK(overs > 0 && proc.outputOvers(1) > 0, "two go over it");
      play(74, false, 100);
      play(72, false, 100);
      MP_CHECK(proc.outputPeak(0) < 1.0f, "the level is down again");
      meter.look();
      MP_CHECK(meter.over(0) && meter.over(1), "a look taken later still lights the lamp");
      if (const char* dir = std::getenv("MP_SHOTS")) {
        const juce::File f = juce::File(juce::String::fromUTF8(dir)).getChildFile("over-lamp.png");
        f.deleteFile();
        juce::FileOutputStream os(f);
        juce::PNGImageFormat().writeImageToStream(meter.createComponentSnapshot(meter.getLocalBounds(), true, 4.0f), os);
      }
      for (int i = 0; i < 19; ++i) meter.look();
      MP_CHECK(meter.over(0), "for two seconds");
      meter.look();
      MP_CHECK(!meter.over(0) && !meter.over(1), "and goes out");
      // The limiter holds the output under its ceiling, and the lamp stays dark.
      proc.setLimiterEnabled(true);
      const auto before = proc.outputOvers(0);
      play(72, true, 1);
      play(74, true, 200);
      MP_CHECK(proc.outputPeak(0) > 0.5f && proc.outputOvers(0) == before, "with the limiter on nothing goes over");
    }
    mp::setDataFolder(previous);
    root.deleteRecursively();
  }
};
static OverLampTest g_overLamp;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
