// Caen, St. Etienne wires every Grand Orgue stop through two hidden switches:
// the drawstop engages a "Slider" while the stop's "DrawInter" is off, and
// the DrawInter is on while the division's call is in. The foundations wait
// on "Cp: G.O." (the manual's unison off, its keys reach the division only
// while it is drawn), the reeds on it and on "Cp: Anches GO". A stop drawn
// with its call in is silent and still part of the registration: Set stores
// the knobs the hands drew, in a general and in a step (#1366).
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/PerformanceCheckWindow.h"

#include <cmath>

namespace {

using mp::test::Category;

// The Grand Orgue as the set wires it, its ids kept:
//   stop 2  Montre 8     Slider 19002, drawstop 1302, DrawInter 16002
//   stop 14 Trompette 8  Slider 19014, drawstop 1314, DrawInter 16014
//   1379 Cp: G.O.        -> Slider 19079, off: every DrawInter on
//   1368 Cp: Anches GO   -> Slider 19068, off: the reeds' DrawInter on
// Both calls are drawn from load, as on the set.
juce::File writeCaen(const juce::File& root) {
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
  const auto knob = [](int id, const char* name, bool on) {
    return std::string("<Switch><SwitchID>") + std::to_string(id) + "</SwitchID><Name>" + name +
           "</Name><Latching>Y</Latching><Clickable>Y</Clickable>" +
           (on ? "<DefaultToEngaged>Y</DefaultToEngaged>" : "") + "<Disp_ImageSetInstanceID>" +
           std::to_string(id) + "</Disp_ImageSetInstanceID></Switch>";
  };
  const auto hidden = [](int id, const char* name) {
    return std::string("<Switch><SwitchID>") + std::to_string(id) + "</SwitchID><Name>" + name +
           "</Name><Latching>N</Latching><Clickable>N</Clickable>"
           "<AccessibleForInput>N</AccessibleForInput></Switch>";
  };
  const auto link = [](int src, int dest, bool srcOn, int cond, bool condOn) {
    std::string s = "<SwitchLinkage><SourceSwitchID>" + std::to_string(src) + "</SourceSwitchID><DestSwitchID>" +
                    std::to_string(dest) + "</DestSwitchID><SourceSwitchLinkIfEngaged>" + (srcOn ? "Y" : "N") +
                    "</SourceSwitchLinkIfEngaged>";
    if (cond != 0)
      s += "<ConditionSwitchID>" + std::to_string(cond) + "</ConditionSwitchID><ConditionSwitchLinkIfEngaged>" +
           (condOn ? "Y" : "N") + "</ConditionSwitchLinkIfEngaged>";
    return s + "<EngageLinkActionCode>1</EngageLinkActionCode><DisengageLinkActionCode>2</DisengageLinkActionCode>"
               "</SwitchLinkage>";
  };
  const auto stopRank = [](int stop) {
    return std::string("<StopRank><StopID>") + std::to_string(stop) +
           "</StopID><RankID>201</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
           "<NumberOfMappedDivisionInputNodes>1</NumberOfMappedDivisionInputNodes></StopRank>";
  };
  const std::string organ =
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
      "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Caen</Identification_Name>"
      "<Identification_UniqueOrganID>1366</Identification_UniqueOrganID></_General></ObjectList>"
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
      "<Keyboard><KeyboardID>701</KeyboardID><Name>G.O.</Name><DefaultInputOutputKeyboardAsgnCode>2</DefaultInputOutputKeyboardAsgnCode>"
      "<Hint_PrimaryAssociatedDivisionID>801</Hint_PrimaryAssociatedDivisionID>"
      "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>"
      "</ObjectList><ObjectList ObjectType=\"Division\"><Division><DivisionID>801</DivisionID><Name>Grand Orgue</Name></Division></ObjectList>"
      "<ObjectList ObjectType=\"KeyAction\">"
      "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>801</DestDivisionID>"
      "<ConditionSwitchID>1379</ConditionSwitchID><ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged>"
      "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>"
      "</ObjectList><ObjectList ObjectType=\"Stop\">"
      "<Stop><StopID>2</StopID><Name>GO: Montre 8</Name><DivisionID>801</DivisionID><ControllingSwitchID>19002</ControllingSwitchID></Stop>"
      "<Stop><StopID>14</StopID><Name>GO: Trompette 8</Name><DivisionID>801</DivisionID><ControllingSwitchID>19014</ControllingSwitchID></Stop>"
      "</ObjectList><ObjectList ObjectType=\"StopRank\">" +
      stopRank(2) + stopRank(14) + "</ObjectList><ObjectList ObjectType=\"Switch\">" +
      knob(1302, " GO: Montre 8", false) + knob(1314, " GO: Trompette 8", false) +
      knob(1368, " Cp: Anches GO", true) + knob(1379, " Cp: G.O.", true) + hidden(19002, "Slider GO: Montre 8") +
      hidden(16002, "DrawInter GO: Montre 8") + hidden(19014, "Slider GO: Trompette 8") +
      hidden(16014, "DrawInter GO: Trompette 8") + hidden(19068, "Slider Cp: Anches GO") +
      hidden(19079, "Slider Cp: G.O.") + "</ObjectList><ObjectList ObjectType=\"SwitchLinkage\">" +
      link(1302, 19002, true, 16002, false) + link(1314, 19014, true, 16014, false) + link(1368, 19068, true, 0, false) +
      link(1379, 19079, true, 0, false) + link(19079, 16002, false, 0, false) + link(19079, 16014, false, 0, false) +
      link(19068, 16014, false, 0, false) + "</ObjectList></Hauptwerk>";
  const auto odf = defs.getChildFile("caen.Organ_Hauptwerk_xml");
  odf.replaceWithText(juce::String::fromUTF8(organ.c_str()));
  return odf;
}

class SetBehindUnisonOffTest final : public mp::test::Test {
public:
  SetBehindUnisonOffTest() : Test("functional.combinations.set-behind-unison-off", Category::Functional) {}
  void run() override {
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-set-behind-unison-off");
    const juce::File odf = writeCaen(root);
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      MP_CHECK(proc.switchEngaged(1379) && proc.switchEngaged(1368), "both calls drawn from load");
      MP_CHECK(proc.stopKnobFor(2) == 1302, "the Montre's knob found through its Slider");

      proc.setSwitchEngaged(1302, true);
      MP_CHECK(proc.stopEngaged(2), "the Montre drawn with Cp: G.O. drawn speaks");
      proc.setSwitchEngaged(1379, false);
      MP_CHECK(!proc.stopEngaged(2) && proc.switchEngaged(1302), "Cp: G.O. in: the Montre silent, its knob drawn");

      // A general.
      proc.setCaptureMode(true);
      proc.pressGeneral(1);
      proc.setCaptureMode(false);
      proc.setSwitchEngaged(1302, false);
      proc.pressGeneral(1);
      MP_CHECK(proc.switchEngaged(1302), "General 1 draws the Montre's knob again");

      // Two steps: the foundation drawn behind Cp: G.O. in the first, the
      // reed behind both calls in the second.
      proc.pressGeneralCancel();
      proc.setSwitchEngaged(1379, false);
      proc.setSwitchEngaged(1302, true);
      proc.setSetOffAfterStore(false);
      proc.setCaptureMode(true);
      MP_CHECK(proc.stepperNext(), "step 1 stored");
      proc.setSwitchEngaged(1302, false);
      proc.setSwitchEngaged(1368, false);
      proc.setSwitchEngaged(1314, true);
      MP_CHECK(!proc.stopEngaged(14), "the Trompette drawn with both calls in is silent");
      MP_CHECK(proc.stepperNext(), "step 2 stored");
      proc.setCaptureMode(false);

      proc.pressGeneralCancel();
      MP_CHECK(proc.stepperPrev(), "back to step 1");
      MP_CHECK(proc.switchEngaged(1302), "step 1 draws the Montre's knob");
      proc.setSwitchEngaged(1379, true);
      MP_CHECK(proc.stopEngaged(2), "Cp: G.O. drawn: the Montre speaks");
      MP_CHECK(proc.stepperNext(), "on to step 2");
      MP_CHECK(proc.switchEngaged(1314) && !proc.switchEngaged(1302), "step 2 draws the Trompette's knob alone");
      proc.setSwitchEngaged(1379, true);
      proc.setSwitchEngaged(1368, true);
      MP_CHECK(proc.stopEngaged(14), "both calls drawn: the Trompette speaks");

      proc.settingsFileFor(odf).deleteFile();
      proc.combinationFileFor(odf).deleteFile();
    }
    root.deleteRecursively();
  }
};
static SetBehindUnisonOffTest g_setBehindUnisonOff;

// The performance check draws the calls a Tutti draws (#1533): with both
// calls in, every stop it draws is silent and the check measures nothing.
class PerfCheckCallsTest final : public mp::test::Test {
public:
  PerfCheckCallsTest() : Test("functional.diagnostics.performance-check-calls", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-perf-check-calls");
    const juce::File odf = writeCaen(root);
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      proc.setSwitchEngaged(1379, false);
      proc.setSwitchEngaged(1368, false);
      proc.setSwitchEngaged(1314, true);
      MP_CHECK(!proc.stopEngaged(14), "the Trompette waits for its call");
      mp::ui::ProcessorPerfRig rig(proc);
      mp::PerformanceCheck::Timing t;
      t.settleMs = 50;
      t.strikeMs = 30;
      t.levelMs = 100;
      mp::PerformanceCheck check(rig, t);
      check.start(0, {mp::PerformanceCheck::Option::EveryProcessor});
      MP_CHECK(proc.switchEngaged(1379), "Cp: G.O. drawn for the check, as the Tutti draws it");
      MP_CHECK(proc.stopEngaged(2) && proc.stopEngaged(14), "the Montre and the Trompette speak");
      check.cancel();
      MP_CHECK(!proc.switchEngaged(1379) && !proc.switchEngaged(1368), "both calls in again after the check");
      MP_CHECK(proc.switchEngaged(1314) && !proc.stopEngaged(14), "the Trompette waits again, its knob out");
      MP_CHECK(!proc.switchEngaged(1302) && !proc.stopEngaged(2), "the Montre is in again");
      proc.settingsFileFor(odf).deleteFile();
      proc.combinationFileFor(odf).deleteFile();
    }
    root.deleteRecursively();
  }
};
static PerfCheckCallsTest g_perfCheckCalls;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
