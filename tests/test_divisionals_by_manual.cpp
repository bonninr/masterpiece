// A console's divisional pistons on every organ (#1259): learned on one
// organ, a divisional piston of the first manual works the first manual's
// division of the next organ, whatever its division is numbered there.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <cmath>
#include <string>

namespace {

using mp::test::Category;

// One manual (keyboard 2, the first manual by Hauptwerk's assignment code)
// playing division `division`.
juce::File writeOrgan(const juce::File& root, int division, int organId, int code = 2) {
  root.deleteRecursively();
  const auto defs = root.getChildFile("OrganDefinitions");
  const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
  defs.createDirectory();
  pkg.createDirectory();
  {
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile("tone.wav").createOutputStream());
    std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, {}, 0));
    juce::AudioBuffer<float> tone(1, 4800);
    for (int i = 0; i < 4800; ++i)
      tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 261.63 * i / 48000.0)));
    w->writeFromAudioSampleBuffer(tone, 0, 4800);
  }
  const auto d = std::to_string(division);
  const auto odf = defs.getChildFile("organ" + juce::String(organId) + ".Organ_Hauptwerk_xml");
  odf.replaceWithText(juce::String(
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
      "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Organ " + std::to_string(organId) +
      "</Identification_Name><Identification_UniqueOrganID>" + std::to_string(organId) +
      "</Identification_UniqueOrganID></_General></ObjectList>"
      "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
      "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
      "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
      "<SampleFilename>tone.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
      "<Pitch_ExactSamplePitch>261.63</Pitch_ExactSamplePitch></Sample></ObjectList>"
      "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>Principal</Name></Rank></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01\"><Pipe_SoundEngine01><PipeID>301</PipeID><RankID>201</RankID>"
      "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></Pipe_SoundEngine01></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\"><Pipe_SoundEngine01_Layer><LayerID>401</LayerID>"
      "<PipeID>301</PipeID></Pipe_SoundEngine01_Layer></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\"><Pipe_SoundEngine01_AttackSample><UniqueID>501</UniqueID>"
      "<LayerID>401</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample></ObjectList>"
      "<ObjectList ObjectType=\"Keyboard\"><Keyboard><KeyboardID>2</KeyboardID><Name>Manual I</Name>"
      "<DefaultInputOutputKeyboardAsgnCode>" + std::to_string(code) + "</DefaultInputOutputKeyboardAsgnCode>"
      "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey>"
      "<Hint_PrimaryAssociatedDivisionID>" + d + "</Hint_PrimaryAssociatedDivisionID></Keyboard></ObjectList>"
      "<ObjectList ObjectType=\"Division\"><Division><DivisionID>" + d + "</DivisionID><Name>Great</Name></Division></ObjectList>"
      "<ObjectList ObjectType=\"KeyAction\"><KeyAction><SourceKeyboardID>2</SourceKeyboardID>"
      "<DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>" + d + "</DestDivisionID>"
      "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode>"
      "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction></ObjectList>"
      "<ObjectList ObjectType=\"Stop\"><Stop><StopID>901</StopID><Name>Principal 8</Name><DivisionID>" + d +
      "</DivisionID><ControllingSwitchID>1302</ControllingSwitchID></Stop></ObjectList>"
      "<ObjectList ObjectType=\"StopRank\"><StopRank><StopID>901</StopID><RankID>201</RankID>"
      "<MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
      "<NumberOfMappedDivisionInputNodes>61</NumberOfMappedDivisionInputNodes></StopRank></ObjectList>"
      "<ObjectList ObjectType=\"Switch\"><Switch><SwitchID>1302</SwitchID><Name>Principal 8</Name>"
      "<Latching>Y</Latching><DefaultToEngaged>N</DefaultToEngaged></Switch></ObjectList></Hauptwerk>"));
  return odf;
}

class DivisionalsByManualTest final : public mp::test::Test {
public:
  DivisionalsByManualTest() : Test("functional.midi.divisionals-by-manual", Category::Functional) {}
  void run() override {
    const auto tmp = juce::File::getSpecialLocation(juce::File::tempDirectory);
    const juce::File odfA = writeOrgan(tmp.getChildFile("mp-divisionals-a"), 3, 12591);
    const juce::File odfB = writeOrgan(tmp.getChildFile("mp-divisionals-b"), 7, 12592);
    mp::MasterpieceProcessor::consoleMidiFile().deleteFile();

    mp::MidiBinding piston;
    piston.source.kind = mp::MidiSourceKind::ControlChange;
    piston.source.channel = 1;
    piston.source.number = 30;
    piston.targetKind = mp::MidiTargetKind::PlayerDivisional;
    piston.trigger = mp::MidiTrigger::Momentary;
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odfA, 0, false).ok, "organ A loads");
      const mp::Id onA = mp::playerDivisionalTarget(3, 2);
      MP_CHECK(proc.divisionalByManual(mp::MidiTargetKind::PlayerDivisional, onA) != 0,
               "division 3 is known by its manual");
      piston.targetId = onA;
      proc.midiMap().setBindingsFor(mp::MidiTargetKind::PlayerDivisional, onA, {piston});
      MP_CHECK(proc.saveMidiMap(), "the maps are saved");
    }
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odfB, 0, false).ok, "organ B loads");
      const mp::Id onB = mp::playerDivisionalTarget(7, 2);
      const auto found = proc.midiMap().bindingsFor(mp::MidiTargetKind::PlayerDivisional, onB);
      MP_CHECK(found.size() == 1 && found[0]->source.number == 30,
               "the first manual's divisional 2 is mapped on organ B too: " + std::to_string(found.size()));
      MP_CHECK(proc.divisionalFromManual(mp::MidiTargetKind::PlayerDivisional,
                                         proc.divisionalByManual(mp::MidiTargetKind::PlayerDivisional, onB)) == onB,
               "by manual and back is the same piston");
    }
    mp::MasterpieceProcessor::consoleMidiFile().deleteFile();
    for (const auto& odf : {odfA, odfB}) {
      mp::MasterpieceProcessor p;
      p.settingsFileFor(odf).deleteFile();
      odf.getParentDirectory().getParentDirectory().deleteRecursively();
    }
  }
};
static DivisionalsByManualTest g_divisionalsByManual;

// A piston kept for a manual the organ saving has none of keeps its device
// (#1554): organ A maps the second manual's divisional from a second device,
// organ B (one manual, its own devices) saves the console again, and organ C
// gets the piston from A's device, not from whichever device B numbered the
// same.
class DivisionalsKeptDeviceTest final : public mp::test::Test {
public:
  DivisionalsKeptDeviceTest() : Test("functional.midi.divisionals-by-manual-device", Category::Functional) {}
  void run() override {
    const auto tmp = juce::File::getSpecialLocation(juce::File::tempDirectory);
    const juce::File odfA = writeOrgan(tmp.getChildFile("mp-divisionals-dev-a"), 3, 12593, 3);
    const juce::File odfB = writeOrgan(tmp.getChildFile("mp-divisionals-dev-b"), 5, 12594, 2);
    const juce::File odfC = writeOrgan(tmp.getChildFile("mp-divisionals-dev-c"), 9, 12595, 3);
    mp::MasterpieceProcessor::consoleMidiFile().deleteFile();

    mp::MidiBinding piston;
    piston.source.kind = mp::MidiSourceKind::Note;
    piston.source.channel = 3;
    piston.source.number = 20;
    piston.targetKind = mp::MidiTargetKind::PlayerDivisional;
    piston.trigger = mp::MidiTrigger::Momentary;
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odfA, 0, false).ok, "organ A loads");
      proc.midiMap().devices().idFor("Keys");
      piston.source.deviceId = proc.midiMap().devices().idFor("Pistons");
      piston.targetId = mp::playerDivisionalTarget(3, 2);
      proc.midiMap().setBindingsFor(mp::MidiTargetKind::PlayerDivisional, piston.targetId, {piston});
      MP_CHECK(proc.saveMidiMap(), "organ A's maps are saved");
    }
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odfB, 0, false).ok, "organ B loads");
      mp::MidiBinding own = piston;
      own.source.channel = 2;
      own.source.deviceId = proc.midiMap().devices().idFor("Other");
      proc.midiMap().devices().idFor("Another");
      own.targetId = mp::playerDivisionalTarget(5, 1);
      proc.midiMap().setBindingsFor(mp::MidiTargetKind::PlayerDivisional, own.targetId, {own});
      MP_CHECK(proc.saveMidiMap(), "organ B's maps are saved");
    }
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odfC, 0, false).ok, "organ C loads");
      const auto found = proc.midiMap().bindingsFor(mp::MidiTargetKind::PlayerDivisional,
                                                    mp::playerDivisionalTarget(9, 2));
      MP_CHECK(found.size() == 1, "the second manual's divisional 2 is mapped on organ C");
      if (found.size() == 1)
        MP_CHECK(proc.midiMap().devices().nameFor(found[0]->source.deviceId) == "Pistons",
                 "from the device it was learned from, not " +
                     proc.midiMap().devices().nameFor(found[0]->source.deviceId));
    }
    mp::MasterpieceProcessor::consoleMidiFile().deleteFile();
    for (const auto& odf : {odfA, odfB, odfC}) {
      mp::MasterpieceProcessor p;
      p.settingsFileFor(odf).deleteFile();
      odf.getParentDirectory().getParentDirectory().deleteRecursively();
    }
  }
};
static DivisionalsKeptDeviceTest g_divisionalsKeptDevice;

// A console button moved from a divisional piston to a scoped piston or a
// reversible stays moved (D#1214): the console file kept the divisional by
// its manual, and each save bound it over the player's new choice.
class ConsoleButtonMovedTest final : public mp::test::Test {
public:
  ConsoleButtonMovedTest() : Test("functional.midi.console-button-moved", Category::Functional) {}
  void run() override {
    using Kind = mp::MidiTargetKind;
    const auto tmp = juce::File::getSpecialLocation(juce::File::tempDirectory);
    const juce::File odfA = writeOrgan(tmp.getChildFile("mp-button-moved-a"), 3, 12596);
    const juce::File odfB = writeOrgan(tmp.getChildFile("mp-button-moved-b"), 7, 12597);

    mp::MidiBinding button;
    button.source.kind = mp::MidiSourceKind::ControlChange;
    button.source.channel = 1;
    button.source.number = 30;
    button.trigger = mp::MidiTrigger::Momentary;
    const auto pressed = [&](mp::MasterpieceProcessor& proc) { return proc.midiMap().actionFor(button.source, 127); };
    const auto map = [&](mp::MasterpieceProcessor& proc, Kind kind, mp::Id id, bool beside) {
      mp::MidiBinding b = button;
      b.alongside = beside;
      proc.midiMap().setBindingsFor(kind, id, {b});
    };

    for (const Kind kind : {Kind::PlayerScoped, Kind::PlayerReversible}) {
      const std::string what = kind == Kind::PlayerScoped ? "scoped piston" : "reversible";
      mp::MasterpieceProcessor::consoleMidiFile().deleteFile();
      {
        mp::MasterpieceProcessor proc;
        MP_CHECK(proc.loadOrgan(odfA, 0, false).ok, "organ A loads");
        map(proc, Kind::PlayerDivisional, mp::playerDivisionalTarget(3, 2), false);
        MP_CHECK(proc.saveMidiMap(), "the divisional is saved");
        map(proc, kind, 4, false);
        MP_CHECK(pressed(proc).kind == kind, "the button works the " + what + " as soon as it is learned");
        MP_CHECK(proc.saveMidiMap(), "the " + what + " is saved");
      }
      for (const auto& odf : {odfA, odfB, odfA}) {
        mp::MasterpieceProcessor proc;
        MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads again");
        MP_CHECK(proc.midiMap().bindingsFor(kind, 4).size() == 1, "the " + what + " shows its mapping");
        const auto action = pressed(proc);
        MP_CHECK(action.kind == kind && action.targetId == 4,
                 "and the button works it, kind " + std::to_string(static_cast<int>(action.kind)));
        MP_CHECK(proc.saveMidiMap(), "saved once more");
      }
    }

    // Kept both: the button works the divisional and the scoped piston, now
    // and after the organ is loaded again.
    mp::MasterpieceProcessor::consoleMidiFile().deleteFile();
    const mp::Id divisional = mp::playerDivisionalTarget(3, 2);
    const auto both = [&](mp::MasterpieceProcessor& proc, const std::string& when) {
      bool scoped = false, division = false;
      const auto look = [&](const mp::MidiAction& a) {
        scoped = scoped || (a.kind == Kind::PlayerScoped && a.targetId == 4);
        division = division || (a.kind == Kind::PlayerDivisional && a.targetId == divisional);
      };
      look(pressed(proc));
      mp::MidiAction more[mp::MidiMap::kMaxCross];
      const int n = proc.midiMap().crossActions(button.source, 127, more, mp::MidiMap::kMaxCross);
      for (int i = 0; i < n; ++i) look(more[i]);
      MP_CHECK(scoped, "the scoped piston answers " + when);
      MP_CHECK(division, "the divisional answers " + when);
    };
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odfA, 0, false).ok, "organ A loads");
      map(proc, Kind::PlayerDivisional, divisional, false);
      map(proc, Kind::PlayerScoped, 4, true);
      both(proc, "when learned");
      MP_CHECK(proc.saveMidiMap(), "both are saved");
    }
    for (int again = 0; again < 2; ++again) {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odfA, 0, false).ok, "organ A loads again");
      both(proc, "after load " + std::to_string(again + 1));
      MP_CHECK(proc.saveMidiMap(), "both are saved again");
    }

    // A stop of organ A learned on the divisional's button: the stop's there,
    // the divisional's on organ B.
    mp::MasterpieceProcessor::consoleMidiFile().deleteFile();
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odfA, 0, false).ok, "organ A loads");
      proc.midiMap().setBindingsFor(Kind::PlayerScoped, 4, {});
      map(proc, Kind::PlayerDivisional, divisional, false);
      MP_CHECK(proc.saveMidiMap(), "the divisional is saved");
      map(proc, Kind::Switch, 1302, false);
      MP_CHECK(pressed(proc).kind == Kind::Switch, "the button draws the stop");
      MP_CHECK(proc.saveMidiMap(), "the stop's button is saved");
    }
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odfA, 0, false).ok, "organ A loads once more");
      MP_CHECK(pressed(proc).kind == Kind::Switch, "the button still draws the stop");
    }
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odfB, 0, false).ok, "organ B loads");
      MP_CHECK(pressed(proc).kind == Kind::PlayerDivisional, "organ B's divisional answers the button");
    }

    mp::MasterpieceProcessor::consoleMidiFile().deleteFile();
    for (const auto& odf : {odfA, odfB}) {
      mp::MasterpieceProcessor p;
      p.settingsFileFor(odf).deleteFile();
      odf.getParentDirectory().getParentDirectory().deleteRecursively();
    }
  }
};
static ConsoleButtonMovedTest g_consoleButtonMoved;

}  // namespace

#endif
