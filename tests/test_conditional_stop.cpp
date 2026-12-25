// A stop whose switch the wiring drives only on a condition speaks only while
// the condition holds. Oloron's reeds and mixtures hang on a hidden switch
// that the drawstop engages through a linkage waiting on the division's
// Appel d'anches; the drawstop alone used to draw the stop (#779).
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#if MP_HAS_SCORE
#include "../src/mp_ui/ScoreRegistration.h"
#endif

#include <cmath>

namespace {

using mp::test::Category;

// One manual, three stops on one rank's pipe:
//   901 Montre   switch 1101, the drawstop itself
//   902 Clairon  hidden switch 1216, engaged by drawstop 1116 while the
//                call 1131 is engaged
//   903 Bourdon  "DelayedStop: 3", which nothing drives: the drawstop
//                "03. Bourdon" belongs to it by its name only, as on Friesach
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
      "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Appel</Identification_Name>"
      "<Identification_UniqueOrganID>36</Identification_UniqueOrganID></_General></ObjectList>"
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
      "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>801</DestDivisionID>"
      "<ConditionSwitchID>1225</ConditionSwitchID><ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged>"
      "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>"
      "</ObjectList><ObjectList ObjectType=\"Stop\">"
      "<Stop><StopID>901</StopID><Name>Montre</Name><DivisionID>801</DivisionID><ControllingSwitchID>1101</ControllingSwitchID></Stop>"
      "<Stop><StopID>902</StopID><Name>Clairon</Name><DivisionID>801</DivisionID><ControllingSwitchID>1216</ControllingSwitchID></Stop>"
      "<Stop><StopID>903</StopID><Name>Bourdon</Name><DivisionID>801</DivisionID><ControllingSwitchID>1303</ControllingSwitchID></Stop>"
      // Alessandria's Tuba division (#1240, #1218): a stop of no rank on a
      // hidden switch on from load, named as the console's knob for the
      // coupler into it.
      "<Stop><StopID>925</StopID><Name>GO  Tuba 8'</Name><DivisionID>801</DivisionID><ControllingSwitchID>10001</ControllingSwitchID></Stop>"
      "</ObjectList><ObjectList ObjectType=\"StopRank\">" +
      stopRank(901) + stopRank(902) + stopRank(903) +
      "</ObjectList><ObjectList ObjectType=\"Switch\">" +
      knob(1101, "01. Montre") + knob(1116, "16. Clairon") + knob(1131, "Appel d'anches: GO") +
      knob(1103, "03. Bourdon") + hidden(1216, "Anches: 8") + hidden(1303, "DelayedStop: 3") +
      knob(1125, "25. GO  Tuba 8'") + hidden(1225, "Wykonawcze 25") +
      "<Switch><SwitchID>10001</SwitchID><Name>NoiseSwitch</Name><Latching>Y</Latching><DefaultToEngaged>Y</DefaultToEngaged>"
      "<Clickable>N</Clickable><AccessibleForInput>N</AccessibleForInput></Switch>" +
      "</ObjectList><ObjectList ObjectType=\"SwitchLinkage\">"
      "<SwitchLinkage><SourceSwitchID>1116</SourceSwitchID><DestSwitchID>1216</DestSwitchID>"
      "<ConditionSwitchID>1131</ConditionSwitchID><SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged>"
      "<ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged><ReevaluateIfCondSwitchChangesState>Y</ReevaluateIfCondSwitchChangesState>"
      "<EngageLinkActionCode>1</EngageLinkActionCode><DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>"
      "<SwitchLinkage><SourceSwitchID>1125</SourceSwitchID><DestSwitchID>1225</DestSwitchID>"
      "<SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged>"
      "<EngageLinkActionCode>1</EngageLinkActionCode><DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>"
      "</ObjectList></Hauptwerk>";
  const auto odf = defs.getChildFile("appel.Organ_Hauptwerk_xml");
  odf.replaceWithText(juce::String::fromUTF8(organ.c_str()));
  return odf;
}

class ConditionalStopTest final : public mp::test::Test {
public:
  ConditionalStopTest() : Test("functional.control.conditional-stop", Category::Functional) {}
  void run() override {
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-conditional-stop");
    const juce::File odf = writeOrgan(root);
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      const juce::File settings = proc.settingsFileFor(odf);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      MP_CHECK(proc.switchEngaged(10001), "the hidden switch on from load");
      {
        bool listed = false;
        for (const auto& e : proc.stopList()) listed = listed || e.stopId == 925;
        MP_CHECK(!listed, "the stop on the hidden switch kept out of the stop list");
      }

      proc.setSwitchEngaged(1116, true);
      MP_CHECK(!proc.switchEngaged(1216), "the call in: the wiring leaves the reeds' switch off");
      MP_CHECK(!proc.stopEngaged(902), "the call in: the drawn Clairon is silent");
      proc.setSwitchEngaged(1131, true);
      MP_CHECK(proc.stopEngaged(902), "the call drawn: the Clairon speaks");
      proc.setSwitchEngaged(1131, false);
      MP_CHECK(!proc.stopEngaged(902), "the call put back in: the Clairon falls silent again");
      proc.setSwitchEngaged(1116, false);
      proc.setSwitchEngaged(1131, true);
      MP_CHECK(!proc.stopEngaged(902), "the call alone draws no Clairon");
      proc.setSwitchEngaged(1131, false);

      proc.setSwitchEngaged(1101, true);
      MP_CHECK(proc.stopEngaged(901), "a stop on its own drawstop follows it");
      proc.setSwitchEngaged(1101, false);
      MP_CHECK(!proc.stopEngaged(901), "and goes in with it");

      proc.setSwitchEngaged(1103, true);
      MP_CHECK(proc.stopEngaged(903), "a drawstop known by its name still draws a stop nothing wires");
      proc.setSwitchEngaged(1103, false);
      MP_CHECK(!proc.stopEngaged(903), "and puts it back in");

      // The stop belongs to the registration through that drawstop (#1295):
      // a general cancel puts it in, as it does every stop a player draws.
      proc.setSwitchEngaged(1103, true);
      MP_CHECK(proc.stopEngaged(903), "the Bourdon drawn again");
      proc.pressGeneralCancel();
      MP_CHECK(!proc.stopEngaged(903) && !proc.switchEngaged(1103),
               "a general cancel puts in a stop known by its drawstop's name");

      // The organ's own setting stays, the knob named like it is the
      // registration (#1240, #1218).
      MP_CHECK(proc.switchEngaged(10001), "the Tuba division open through the general cancel above");
      proc.setSwitchEngaged(1125, true);
      proc.pressGeneralCancel();
      MP_CHECK(proc.switchEngaged(10001), "a general cancel leaves the hidden switch on from load, named as a knob");
      MP_CHECK(!proc.switchEngaged(1125), "and puts the Tuba knob in, as registration");
      settings.deleteFile();
    }
    root.deleteRecursively();
  }
};
static ConditionalStopTest g_conditionalStop;

// Set stores the knobs the hands drew: a reed drawn while its division's
// Appel d'anches is in is silent, and still part of the registration. Caen,
// St. Etienne: the reeds of a division without its call fell out of the step
// (#1366).
class SetBehindCallTest final : public mp::test::Test {
public:
  SetBehindCallTest() : Test("functional.combinations.set-behind-call", Category::Functional) {}
  void run() override {
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-set-behind-call");
    const juce::File odf = writeOrgan(root);
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      const juce::File settings = proc.settingsFileFor(odf);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      proc.setSwitchEngaged(1131, false);
      proc.setSwitchEngaged(1116, true);
      MP_CHECK(!proc.stopEngaged(902), "the Clairon drawn, its call in: silent");
      proc.setCaptureMode(true);
      proc.pressGeneral(1);
      proc.setCaptureMode(false);
      proc.setSwitchEngaged(1116, false);
      proc.pressGeneral(1);
      MP_CHECK(proc.switchEngaged(1116), "General 1 draws the Clairon's knob again");
      proc.setSwitchEngaged(1131, true);
      MP_CHECK(proc.stopEngaged(902), "and with the call drawn, the Clairon speaks");
      settings.deleteFile();
    }
    root.deleteRecursively();
  }
};
static SetBehindCallTest g_setBehindCall;

// A knob that chooses a stop's pitch is registration (#1805): Hereford's
// Clarinet plays at 8' or, with the "16" beside it, at 16'. A general and a
// mark in the score brought the Clarinet back at 8'.
class PitchSelectorTest final : public mp::test::Test {
public:
  PitchSelectorTest() : Test("functional.combinations.pitch-selector", Category::Functional) {}
  void run() override {
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-pitch-selector");
    const juce::File odf = writeOrgan(root);
    // The Clairon's knob, 1116, draws stop 902 with the selector 1140 off and
    // stop 904 with it on.
    auto text = odf.loadFileAsString();
    const auto edit = [&text](const juce::String& from, const juce::String& to) {
      MP_CHECK(text.contains(from), "the organ's text has " + from.toStdString());
      text = text.replaceFirstOccurrenceOf(from, to);
    };
    edit("<Stop><StopID>903</StopID>",
         "<Stop><StopID>904</StopID><Name>Clairon 16</Name><DivisionID>801</DivisionID>"
         "<ControllingSwitchID>1217</ControllingSwitchID></Stop><Stop><StopID>903</StopID>");
    // A stop of no pipes cannot be drawn: the new one takes the same rank.
    edit("<StopRank><StopID>902</StopID>",
         "<StopRank><StopID>904</StopID><RankID>201</RankID>"
         "<MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
         "<NumberOfMappedDivisionInputNodes>1</NumberOfMappedDivisionInputNodes></StopRank>"
         "<StopRank><StopID>902</StopID>");
    edit("<Switch><SwitchID>10001</SwitchID>",
         "<Switch><SwitchID>1140</SwitchID><Name>16</Name><Latching>Y</Latching><Clickable>Y</Clickable>"
         "<Disp_ImageSetInstanceID>1140</Disp_ImageSetInstanceID></Switch>"
         "<Switch><SwitchID>1217</SwitchID><Name>Clairon at 16</Name><Latching>Y</Latching><Clickable>N</Clickable>"
         "<AccessibleForInput>N</AccessibleForInput></Switch><Switch><SwitchID>10001</SwitchID>");
    edit("<ConditionSwitchID>1131</ConditionSwitchID><SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged>"
         "<ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged>",
         "<ConditionSwitchID>1140</ConditionSwitchID><SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged>"
         "<ConditionSwitchLinkIfEngaged>N</ConditionSwitchLinkIfEngaged>");
    edit("<SwitchLinkage><SourceSwitchID>1125</SourceSwitchID>",
         "<SwitchLinkage><SourceSwitchID>1116</SourceSwitchID><DestSwitchID>1217</DestSwitchID>"
         "<ConditionSwitchID>1140</ConditionSwitchID><SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged>"
         "<ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged>"
         "<ReevaluateIfCondSwitchChangesState>Y</ReevaluateIfCondSwitchChangesState>"
         "<EngageLinkActionCode>1</EngageLinkActionCode><DisengageLinkActionCode>2</DisengageLinkActionCode>"
         "</SwitchLinkage><SwitchLinkage><SourceSwitchID>1125</SourceSwitchID>");
    odf.replaceWithText(text);
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      const juce::File settings = proc.settingsFileFor(odf);
      const juce::File combos = proc.combinationFileFor(odf);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      const auto plays = [&proc](bool at8, bool at16) {
        return proc.stopEngaged(902) == at8 && proc.stopEngaged(904) == at16;
      };
      proc.setSwitchEngaged(1116, true);
      MP_CHECK(plays(true, false), "the Clairon speaks at 8'");
      proc.setCaptureMode(true);
      proc.pressGeneral(1);
      proc.setCaptureMode(false);
#if MP_HAS_SCORE
      const auto mark8 = mp::ui::captureScoreState(proc);
#endif
      proc.setSwitchEngaged(1140, true);
      MP_CHECK(plays(false, true), "with the selector on, at 16'");
      proc.setCaptureMode(true);
      proc.pressGeneral(2);
      proc.setCaptureMode(false);
#if MP_HAS_SCORE
      const auto mark16 = mp::ui::captureScoreState(proc);
#endif

      proc.pressGeneral(1);
      MP_CHECK(plays(true, false) && !proc.switchEngaged(1140), "General 1 brings it back at 8'");
      proc.pressGeneral(2);
      MP_CHECK(plays(false, true) && proc.switchEngaged(1140), "General 2 at 16'");
      proc.pressGeneralCancel();
      MP_CHECK(plays(false, false) && !proc.switchEngaged(1140), "a general cancel puts both knobs in");
#if MP_HAS_SCORE
      mp::ui::applyScoreState(proc, mark16);
      MP_CHECK(plays(false, true), "a mark in the score at 16'");
      mp::ui::applyScoreState(proc, mark8);
      MP_CHECK(plays(true, false), "and one at 8'");
#endif
      settings.deleteFile();
      combos.deleteFile();
    }
    root.deleteRecursively();
  }
};
static PitchSelectorTest g_pitchSelector;

}  // namespace

#endif
