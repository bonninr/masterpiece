// A console's divisional pistons on every organ (#1259): learned on one
// organ, a divisional piston of the first manual works the first manual's
// division of the next organ, whatever its division is numbered there.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/CombinationsWindow.h"
#include "../src/mp_ui/MidiEventDialog.h"
#include "../src/mp_ui/SettingsPages.h"

#include <cmath>
#include <new>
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

// A console set up before the first organ is loaded (#1910): every kind of
// piston is in Settings > MIDI > Combination buttons, as many as the player
// wants, and works on the organs that follow. And a divisional cleared there
// stays cleared.
class ConsoleBeforeOrganTest final : public mp::test::Test {
public:
  ConsoleBeforeOrganTest() : Test("functional.midi.console-before-organ", Category::Functional) {}
  void run() override {
    using Kind = mp::MidiTargetKind;
    using mp::ui::Pistons;
    juce::MessageManager::getInstance();
    const juce::File before = mp::dataFolder();
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-console-first");
    root.deleteRecursively();
    root.getChildFile("data").createDirectory();
    mp::setDataFolder(root.getChildFile("data"));
    const juce::File first = writeOrgan(root.getChildFile("a"), 3, 19101),
                     second = writeOrgan(root.getChildFile("b"), 7, 19102),
                     upper = writeOrgan(root.getChildFile("c"), 5, 19103, 3);

    struct Page {
      explicit Page(mp::MasterpieceProcessor& p) : proc(p), list(p, mp::ui::MidiListPanel::Of::CombinationButtons) {
        list.setSize(900, 500);
      }
      int rowOf(Kind kind, mp::Id id) const {
        for (size_t i = 0; i < list.rows().size(); ++i)
          if (list.rows()[i].kind == kind && list.rows()[i].id == id) return static_cast<int>(i);
        return -1;
      }
      int count(Kind kind) const {
        int n = 0;
        for (const auto& r : list.rows()) n += r.kind == kind ? 1 : 0;
        return n;
      }
      juce::String mapping(Kind kind, mp::Id id) const {
        const int row = rowOf(kind, id);
        return row < 0 ? "no row" : list.mapping(list.rows()[static_cast<size_t>(row)]);
      }
      void press(int note) {
        for (const bool down : {true, false}) {
          juce::AudioBuffer<float> audio(2, 256);
          juce::MidiBuffer midi;
          midi.addEvent(down ? juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(100))
                             : juce::MidiMessage::noteOff(1, note), 0);
          proc.processBlock(audio, midi);
        }
        proc.serviceMidiRequests();  // as the window's timer does
        list.poll();
      }
      void learn(Kind kind, mp::Id id, int note) {
        const int row = rowOf(kind, id);
        MP_CHECK(row >= 0, "a row for kind " + std::to_string(static_cast<int>(kind)) + ", " + std::to_string(id));
        list.learn(row, false);
        press(note);
        MP_CHECK(mapping(kind, id).isNotEmpty() && list.learningRow() < 0, "and it is learned");
      }
      mp::MasterpieceProcessor& proc;
      mp::ui::MidiListPanel list;
    };
    const auto start = [](mp::MasterpieceProcessor& proc) {
      proc.prepareToPlay(48000.0, 256);
      proc.loadGlobalDefaults();
      proc.readConsoleMidi();
    };
    const auto mapped = [](const mp::MasterpieceProcessor& proc, Kind kind, mp::Id id) {
      return proc.midiMap().bindingsFor(kind, id).size();
    };
    const mp::Id lower2 = mp::divisionalOnManual(1, 2), upper1 = mp::divisionalOnManual(2, 1);

    {
      mp::MasterpieceProcessor proc;
      start(proc);
      Page page(proc);
      MP_CHECK(page.count(Kind::PlayerGeneral) == 10 && page.count(Kind::PlayerReversible) == 0, "the usual numbers");
      MP_CHECK(page.count(Kind::PlayerDivisional) == 6 * 5 && page.count(Kind::PlayerDivisionalCancel) == 6,
               "divisionals for the Pedal and five manuals: " + std::to_string(page.count(Kind::PlayerDivisional)));
      MP_CHECK(mp::ui::programButtonName(proc, Kind::PlayerDivisional, lower2) == "Manual 1: Divisional 2" &&
                   mp::ui::programButtonName(proc, Kind::PlayerDivisionalCancel, mp::divisionalCancelOnManual(0)) ==
                       "Pedal: Divisional cancel",
               "by the console's manuals");
      MP_CHECK(page.rowOf(Kind::CrescendoUp, 0) >= 0 && page.rowOf(Kind::CrescendoDown, 0) >= 0,
               "the crescendo's two buttons as well");

      page.list.step(Pistons::Generals, 1);
      page.list.step(Pistons::Divisionals, 1);
      page.list.step(Pistons::Reversibles, 1);
      page.list.step(Pistons::Scoped, 1);
      page.list.step(Pistons::Frames, 1);
      MP_CHECK(page.count(Kind::PlayerGeneral) == 20 && page.count(Kind::PlayerDivisional) == 6 * 6 &&
                   page.count(Kind::PlayerReversible) == 10 && page.count(Kind::PlayerScoped) == 10 &&
                   page.count(Kind::StepperHundred) == 10,
               "+ lists more of each kind");
      page.list.step(Pistons::Frames, -1);
      MP_CHECK(page.count(Kind::StepperHundred) == 0, "and - fewer");
      MP_CHECK(proc.sharedPistonCounts(), "the numbers are every organ's");

      page.learn(Kind::PlayerGeneral, 12, 40);
      page.learn(Kind::PlayerReversible, 4, 41);
      page.learn(Kind::PlayerScoped, 5, 42);
      page.learn(Kind::PlayerDivisional, lower2, 43);
      page.learn(Kind::PlayerDivisional, upper1, 44);
      page.press(43);  // nothing to press yet
      proc.saveMidiMapIfDirty();
    }
    {
      // The next start, still with no organ.
      mp::MasterpieceProcessor proc;
      start(proc);
      Page page(proc);
      MP_CHECK(page.count(Kind::PlayerGeneral) == 20 && page.count(Kind::PlayerReversible) == 10 &&
                   page.count(Kind::PlayerScoped) == 10 && page.count(Kind::PlayerDivisional) == 6 * 6,
               "as many as before");
      MP_CHECK(page.mapping(Kind::PlayerGeneral, 12).isNotEmpty() &&
                   page.mapping(Kind::PlayerDivisional, lower2).isNotEmpty() &&
                   page.mapping(Kind::PlayerDivisional, upper1).isNotEmpty(),
               "and learned as before");

      MP_CHECK(proc.loadOrgan(first, 0, false).ok, "the first organ loads");
      const auto& pc = proc.playerCombinations();
      MP_CHECK(pc.generalCount() == 20 && pc.divisionalCount() == 6 && pc.reversibleCount() == 10 &&
                   pc.scopedCount() == 10,
               "with these numbers");
      MP_CHECK(mapped(proc, Kind::PlayerGeneral, 12) == 1 && mapped(proc, Kind::PlayerReversible, 4) == 1 &&
                   mapped(proc, Kind::PlayerScoped, 5) == 1 &&
                   mapped(proc, Kind::PlayerDivisional, mp::playerDivisionalTarget(3, 2)) == 1,
               "and every piston works it");
      // A learned piston reads as itself, not as the manual of its number.
      MP_CHECK(mp::ui::MidiEventDialog::targetName(proc, Kind::PlayerGeneral, 2) == "General 2" &&
                   mp::ui::MidiEventDialog::targetName(proc, Kind::Keyboard, 2) != "General 2",
               mp::ui::MidiEventDialog::targetName(proc, Kind::PlayerGeneral, 2).toStdString());
      proc.saveMidiMap();
    }

    const auto keeps = [&](const juce::File& odf, mp::Id divisional) {
      mp::MasterpieceProcessor proc;
      start(proc);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "an organ loads");
      return mapped(proc, Kind::PlayerDivisional, divisional) == 1;
    };
    MP_CHECK(keeps(second, mp::playerDivisionalTarget(7, 2)), "the first manual's works on another organ");
    MP_CHECK(keeps(upper, mp::playerDivisionalTarget(5, 1)), "the second manual's where there is one");

    // The next organ does not load: the console's file keeps the pistons of
    // the manuals the last organ has none of.
    for (const bool cancelled : {false, true}) {
      mp::MasterpieceProcessor proc;
      start(proc);
      MP_CHECK(proc.loadOrgan(first, 0, false).ok, "the first organ again");
      proc.memoryProbe = [&]() -> int64_t {
        if (!cancelled) throw std::bad_alloc();
        proc.cancelLoad();
        return int64_t{1} << 40;
      };
      (void)proc.loadOrgan(second, 0, false);
      const std::string how = cancelled ? "a load cancelled" : "a load that fails";
      MP_CHECK(proc.loadedOrganFile() == juce::File(), how + " leaves no organ");
      MP_CHECK(mapped(proc, Kind::PlayerDivisional, lower2) == 1 && mapped(proc, Kind::PlayerDivisional, upper1) == 1,
               "the console's divisionals are by manual again after " + how);
      proc.saveMidiMap();
      MP_CHECK(keeps(upper, mp::playerDivisionalTarget(5, 1)), "nothing is lost after " + how);
    }

    // Cleared on an organ: gone there and everywhere, and the pistons of a
    // manual it does not have stay.
    {
      mp::MasterpieceProcessor proc;
      start(proc);
      MP_CHECK(proc.loadOrgan(first, 0, false).ok, "the first organ once more");
      Page page(proc);
      const int row = page.rowOf(Kind::PlayerDivisional, mp::playerDivisionalTarget(3, 2));
      MP_CHECK(row >= 0, "its divisional 2 is listed");
      page.list.clear(row);
    }
    MP_CHECK(!keeps(first, mp::playerDivisionalTarget(3, 2)), "a divisional cleared stays cleared");
    MP_CHECK(!keeps(second, mp::playerDivisionalTarget(7, 2)), "on every organ");
    MP_CHECK(keeps(upper, mp::playerDivisionalTarget(5, 1)), "another manual's stays");
    // Clear all mappings of an organ leaves the console's alone.
    {
      mp::MasterpieceProcessor proc;
      start(proc);
      MP_CHECK(proc.loadOrgan(upper, 0, false).ok, "the organ of the second manual");
      proc.clearOrganMidi();
      MP_CHECK(mapped(proc, Kind::PlayerDivisional, mp::playerDivisionalTarget(5, 1)) == 1,
               "Clear all mappings leaves the console's divisional");
    }
    MP_CHECK(keeps(upper, mp::playerDivisionalTarget(5, 1)), "in its file as well");
    // And with no organ loaded.
    {
      mp::MasterpieceProcessor proc;
      start(proc);
      Page page(proc);
      page.list.clear(page.rowOf(Kind::PlayerDivisional, upper1));
    }
    MP_CHECK(!keeps(upper, mp::playerDivisionalTarget(5, 1)), "cleared with no organ loaded, it stays cleared");

    // A button learned on an organ stays that organ's own. Learned with no
    // organ loaded it is the console's: every organ follows, but for one with
    // combination buttons of its own.
    const mp::Id lower3 = mp::divisionalOnManual(1, 3), first3 = mp::playerDivisionalTarget(3, 3),
                 second3 = mp::playerDivisionalTarget(7, 3);
    const auto buttons = [&](const juce::File& odf, mp::Id divisional) {
      mp::MasterpieceProcessor proc;
      start(proc);
      MP_CHECK(odf == juce::File() || proc.loadOrgan(odf, 0, false).ok, "an organ loads");
      std::string notes;
      for (const auto* b : proc.midiMap().bindingsFor(Kind::PlayerDivisional, divisional))
        notes += std::to_string(b->source.number) + " ";
      return notes;
    };
    const auto learn = [&](const juce::File& odf, mp::Id divisional, int note, bool ownButtons) {
      mp::MasterpieceProcessor proc;
      start(proc);
      MP_CHECK(odf == juce::File() || proc.loadOrgan(odf, 0, false).ok, "an organ loads");
      const juce::String shared = proc.sharedCombinationButtons();
      Page page(proc);
      page.learn(Kind::PlayerDivisional, divisional, note);
      if (ownButtons) MP_CHECK(proc.saveCombinationButtonsForOrgan(shared), "saved for this organ alone");
      else proc.saveMidiMap();
    };
    learn(first, first3, 45, false);
    learn(second, second3, 46, false);
    MP_CHECK(buttons(first, first3) == "45 " && buttons(second, second3) == "46 ", "each keeps the button learned on it");
    learn({}, lower3, 47, false);
    MP_CHECK(buttons(first, first3) == "47 " && buttons(second, second3) == "47 ",
             "learned with no organ loaded, every organ has it: " + buttons(first, first3) + "and " + buttons(second, second3));
    learn(second, second3, 48, true);
    learn({}, lower3, 49, false);
    MP_CHECK(buttons(first, first3) == "49 " && buttons(second, second3) == "48 ",
             "an organ with buttons of its own keeps them: " + buttons(first, first3) + "and " + buttons(second, second3));
    // Two buttons for one piston: both stay.
    {
      mp::MasterpieceProcessor proc;
      start(proc);
      mp::MidiBinding one = *proc.midiMap().bindingsFor(Kind::PlayerDivisional, lower3).front(), two = one;
      two.source.number = 50;
      proc.setObjectBindings(Kind::PlayerDivisional, lower3, {one, two});
    }
    for (const bool again : {false, true}) {
      mp::MasterpieceProcessor proc;
      start(proc);
      proc.saveMidiMap();
      MP_CHECK(mapped(proc, Kind::PlayerDivisional, lower3) == 2, again ? "and a second time" : "both buttons are read again");
    }
    MP_CHECK(buttons(first, first3) == "49 50 ", "and both work the organ: " + buttons(first, first3));

    mp::setDataFolder(before);
    root.deleteRecursively();
  }
};
static ConsoleBeforeOrganTest g_consoleBeforeOrgan;

}  // namespace

#endif
