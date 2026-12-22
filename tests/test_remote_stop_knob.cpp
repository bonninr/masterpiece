// A stop whose knob is a switch of its own, separate from the one its wiring
// reads -- Friesach's "DelayedStop: N" switches, matched to their drawstops
// only by name (see test_conditional_stop.cpp). A remote client (the control
// API, SysEx, OSC) read and wrote the wired switch directly: drawing the stop
// remotely left the knob's picture on the console unmoved, and moving the
// knob on the console left the remote's copy of the stop undrawn (#1786).
#if defined(MP_TEST_HAS_API) && defined(MP_TEST_HAS_AUDIO)

#include "MpTest.h"
#include "../src/mp_api/ControlModel.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

namespace {

using mp::test::Category;
using namespace mp::api;

// One manual, one stop ("Bourdon", 903) whose ControllingSwitchID (1303) is a
// hidden switch nothing drives: the drawstop "03. Bourdon" (1103) belongs to
// it by name alone, exactly as on Friesach.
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
    std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
    juce::AudioBuffer<float> tone(1, 4800);
    for (int i = 0; i < 4800; ++i)
      tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 130.81 * i / 48000.0)));
    w->writeFromAudioSampleBuffer(tone, 0, 4800);
  }
  const auto knob = [](int id, const char* name) {
    return std::string("<Switch><SwitchID>") + std::to_string(id) + "</SwitchID><Name>" + name +
           "</Name><Latching>Y</Latching><Clickable>Y</Clickable>"
           "<Disp_ImageSetInstanceID>" + std::to_string(id) + "</Disp_ImageSetInstanceID></Switch>";
  };
  const auto hidden = [](int id, const char* name) {
    return std::string("<Switch><SwitchID>") + std::to_string(id) + "</SwitchID><Name>" + name +
           "</Name><Latching>Y</Latching><Clickable>N</Clickable>"
           "<AccessibleForInput>N</AccessibleForInput></Switch>";
  };
  const auto stopRank = [](int stop) {
    return std::string("<StopRank><StopID>") + std::to_string(stop) +
           "</StopID><RankID>201</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
           "<NumberOfMappedDivisionInputNodes>1</NumberOfMappedDivisionInputNodes></StopRank>";
  };
  const std::string organ =
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
      "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Delay</Identification_Name>"
      "<Identification_UniqueOrganID>37</Identification_UniqueOrganID></_General></ObjectList>"
      "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
      "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
      "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
      "<SampleFilename>tone.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
      "<Pitch_ExactSamplePitch>130.81</Pitch_ExactSamplePitch></Sample></ObjectList>"
      "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>A</Name></Rank></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01\">"
      "<Pipe_SoundEngine01><PipeID>301</PipeID><RankID>201</RankID><NormalMIDINoteNumber>36</NormalMIDINoteNumber></Pipe_SoundEngine01>"
      "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">"
      "<Pipe_SoundEngine01_Layer><LayerID>401</LayerID><PipeID>301</PipeID></Pipe_SoundEngine01_Layer>"
      "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">"
      "<Pipe_SoundEngine01_AttackSample><UniqueID>501</UniqueID><LayerID>401</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>"
      "</ObjectList><ObjectList ObjectType=\"Keyboard\">"
      "<Keyboard><KeyboardID>701</KeyboardID><Name>GO</Name><DefaultInputOutputKeyboardAsgnCode>2</DefaultInputOutputKeyboardAsgnCode>"
      "<Hint_PrimaryAssociatedDivisionID>801</Hint_PrimaryAssociatedDivisionID>"
      "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>"
      "</ObjectList><ObjectList ObjectType=\"Division\"><Division><DivisionID>801</DivisionID><Name>Grand Orgue</Name></Division></ObjectList>"
      "<ObjectList ObjectType=\"KeyAction\">"
      "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>801</DestDivisionID>"
      "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>"
      "</ObjectList><ObjectList ObjectType=\"Stop\">"
      "<Stop><StopID>903</StopID><Name>Bourdon</Name><DivisionID>801</DivisionID><ControllingSwitchID>1303</ControllingSwitchID></Stop>"
      "</ObjectList><ObjectList ObjectType=\"StopRank\">" +
      stopRank(903) +
      "</ObjectList><ObjectList ObjectType=\"Switch\">" +
      knob(1103, "03. Bourdon") + hidden(1303, "DelayedStop: 3") +
      "</ObjectList></Hauptwerk>";
  const auto odf = defs.getChildFile("delay.Organ_Hauptwerk_xml");
  odf.replaceWithText(juce::String::fromUTF8(organ.c_str()));
  return odf;
}

int findBourdon(ControlModel& m) {
  Error e;
  const juce::var list = m.list(Type::Switch, e, true);
  const auto* items = list["items"].getArray();
  if (items != nullptr)
    for (int i = 0; i < items->size(); ++i)
      if ((*items)[i]["name"].toString() == "Bourdon") return i;
  return -1;
}

class RemoteStopKnobTest final : public mp::test::Test {
public:
  RemoteStopKnobTest() : Test("functional.control.remote-stop-moves-knob", Category::Functional) {}
  void run() override {
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-remote-stop-knob");
    const juce::File odf = writeOrgan(root);
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      const juce::File settings = proc.settingsFileFor(odf);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      ControlModel m(proc);

      const int bourdon = findBourdon(m);
      MP_CHECK(bourdon >= 0, "the remote lists the Bourdon");

      // Drawing it remotely moves the knob too, where the knob is a switch of
      // its own (#1786): the console must show it drawn, not only sound it.
      int v = 1;
      MP_CHECK(m.set(Type::Switch, bourdon, v) == Error::None && v == 1, "drawn through the remote");
      MP_CHECK(proc.stopEngaged(903), "the stop speaks");
      MP_CHECK(proc.switchEngaged(1103), "and its knob is drawn on the console, not left behind");

      v = 0;
      MP_CHECK(m.set(Type::Switch, bourdon, v) == Error::None && v == 0, "put back in through the remote");
      MP_CHECK(!proc.stopEngaged(903) && !proc.switchEngaged(1103), "the knob goes in with it");

      // Drawn on the console (the knob switch, as ConsoleView::toggleStop
      // does): the remote's copy of the stop follows, not just the switch it
      // happened to list.
      proc.setSwitchEngaged(1103, true);
      MP_CHECK(proc.stopEngaged(903), "drawn on the console, the stop speaks");
      int read = -1;
      Error e;
      MP_CHECK(m.get(Type::Switch, bourdon, read, e) && read == 1,
               "and the remote reads it as drawn too, not stale");

      proc.setSwitchEngaged(1103, false);
      MP_CHECK(m.get(Type::Switch, bourdon, read, e) && read == 0, "and as put in again");
      settings.deleteFile();
    }
    root.deleteRecursively();
  }
};
static RemoteStopKnobTest g_remoteStopKnob;

} // namespace
#endif
