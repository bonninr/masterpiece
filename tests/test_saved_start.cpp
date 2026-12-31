// The saved state on an organ whose own start-up routine moves knobs, and the
// knobs the organ's combinations store (#1847). Both as Caen is wired.
#include "test_core.h"

#ifdef MP_TEST_HAS_AUDIO
namespace {

using mp::test::Category;

// The minimal organ with three knobs. A control that climbs by itself after
// the load draws the first two and pushes them in again.
juce::File writeStartOrgan(const juce::File& folder) {
  folder.deleteRecursively();
  folder.createDirectory();
  juce::String text =
      juce::File(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml").loadFileAsString();
  text = text.replace("<ObjectList ObjectType=\"Switch\">",
                      "<ObjectList ObjectType=\"ContinuousControl\">"
                      "<o><a>10</a><b>Constant</b><f>1</f></o><o><a>12</a><b>StartUp</b></o></ObjectList>"
                      "<ObjectList ObjectType=\"ContinuousControlLinkage\">"
                      "<o><a>10</a><b>12</b><d>2</d><c>Start</c><e>4e+2</e><l>1.27e+2</l></o></ObjectList>"
                      "<ObjectList ObjectType=\"ContinuousControlStageSwitch\">"
                      "<o><b>12</b><d>1367</d><c>40</c><f>N</f><g>N</g><h>N</h></o>"
                      "<o><b>12</b><d>1368</d><c>40</c><f>N</f><g>N</g><h>N</h></o>"
                      "<o><b>12</b><d>1367</d><c>90</c><e>N</e><f>N</f><h>N</h></o>"
                      "<o><b>12</b><d>1368</d><c>90</c><e>N</e><f>N</f><h>N</h></o></ObjectList>"
                      "<ObjectList ObjectType=\"Switch\">"
                      "<o><a>1367</a><b>Anches Ped</b><k>20</k><i>Y</i></o>"
                      "<o><a>1368</a><b>Anches GO</b><k>20</k><i>Y</i></o>"
                      "<o><a>1369</a><b>Tremblant</b><k>20</k><i>Y</i></o>");
  const auto odf = folder.getChildFile("start.Organ_Hauptwerk_xml");
  odf.replaceWithText(text, false, false, "\n");
  return odf;
}

class SavedStartRoutineTest final : public mp::test::Test {
public:
  SavedStartRoutineTest() : Test("functional.organ.saved-state-start-routine", Category::Functional) {}
  void run() override {
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-saved-start");
    const auto odf = writeStartOrgan(folder);
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    const auto play = [&](mp::MasterpieceProcessor& proc, double seconds) {
      for (double t = 0.0; t < seconds; t += 512.0 / 48000.0) {
        buffer.clear();
        proc.processBlock(buffer, midi);
      }
    };
    for (const auto kind : {mp::OrganNetwork::Kind::Event, mp::OrganNetwork::Kind::Legacy}) {
      const std::string on = kind == mp::OrganNetwork::Kind::Event ? " (event)" : " (legacy)";
      const auto load = [&](mp::MasterpieceProcessor& proc) {
        proc.setNetworkOverride(kind);
        proc.prepareToPlay(48000.0, 512);
        MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the organ loads" + on);
      };
      {
        mp::MasterpieceProcessor proc;
        proc.settingsFileFor(odf).deleteFile();
        load(proc);
        play(proc, 1.0);
        MP_CHECK(!proc.switchEngaged(1367) && !proc.switchEngaged(1368),
                 "with nothing saved, the organ's routine leaves both in" + on);
        proc.setSwitchEngaged(1368, true);
        MP_CHECK(proc.saveCurrentState(), "the state saves" + on);
      }
      {
        mp::MasterpieceProcessor proc;
        load(proc);
        for (int i = 0; i < 100; ++i) {
          play(proc, 0.01);
          MP_CHECK(proc.switchEngaged(1368), "the saved knob stays drawn through the routine" + on);
          MP_CHECK(!proc.switchEngaged(1367), "and the other one stays in" + on);
        }
      }
      {
        // The player is quicker than the routine: their knob stays.
        mp::MasterpieceProcessor proc;
        load(proc);
        play(proc, 0.02);
        proc.setSwitchEngaged(1368, false);
        proc.setSwitchEngaged(1367, true);
        play(proc, 1.0);
        MP_CHECK(!proc.switchEngaged(1368) && proc.switchEngaged(1367), "what the player moves stays there" + on);
        proc.settingsFileFor(odf).deleteFile();
      }
    }
    folder.deleteRecursively();
  }
};
static SavedStartRoutineTest g_savedStartRoutine;

}  // namespace
#endif

namespace {

// Caen's "Anches GO": off, it holds a reed through two switches nobody sees.
class StoredKnobTest final : public mp::test::Test {
public:
  StoredKnobTest() : Test("functional.combinations.stored-knob", mp::test::Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    const auto add = [&m](mp::Id id, const char* name, bool drawn) {
      mp::Switch s;
      s.switchId = id;
      s.name = name;
      s.dispInstanceId = drawn ? id : 0;
      s.clickable = s.accessibleForInput = drawn;
      m.switches[id] = s;
    };
    const auto wire = [&m](mp::Id from, mp::Id to, mp::Id condition, bool whenOn) {
      mp::SwitchLinkage l;
      l.sourceSwitchId = from;
      l.destSwitchId = to;
      l.conditionSwitchId = condition;
      l.sourceWhenEngaged = whenOn;
      l.engageAction = 1;
      l.disengageAction = 2;
      m.switchLinkages.push_back(l);
    };
    mp::Division great;
    great.divisionId = 2;
    great.manualNumber = 1;
    m.divisions[2] = great;
    add(1313, "Bombarde 16", true);
    add(1368, "Anches GO", true);
    add(1390, "Show the pedals", true);
    add(1307, "Werckventil", true);
    m.switches[1307].defaultEngaged = true;
    add(1391, "Blower", true);
    add(19068, "inverter", false);
    add(16013, "DrawInter GO: Bombarde 16", false);
    add(19013, "stop", false);
    wire(1368, 19068, 0, true);
    wire(19068, 16013, 0, true);
    wire(1313, 19013, 16013, true);
    wire(1391, 19068, 0, true);
    wire(1307, 19068, 0, true);
    mp::Stop reed;
    reed.stopId = 13;
    reed.divisionId = 2;
    reed.name = "Bombarde 16";
    reed.controllingSwitchId = 19013;
    m.stops[13] = reed;

    using PC = mp::PlayerCombinations;
    const auto knobOf = [](mp::Id sw) { return sw == 19013 ? mp::Id{1313} : sw; };
    const auto division = [&](mp::Id sw) {
      for (const auto& e : PC::collect(m, knobOf))
        if (e.kind == PC::ElementKind::Switch && e.id == sw) return e.divisionId;
      return mp::Id{-1};
    };
    MP_CHECK(division(1368) == -1, "a knob nothing stores is left to the console");
    mp::Combination own;
    own.combinationId = 1;
    own.name = "Registration";
    for (const mp::Id sw : {1313, 1368, 1390, 1391, 1307}) {
      mp::CombinationElement e;
      e.capturedSwitchId = e.controlledSwitchId = sw;
      own.elements.push_back(e);
    }
    m.combinations[1] = own;
    MP_CHECK(division(1368) == 2, "the knob the organ stores is registration, in the division of its reed");
    MP_CHECK(division(1390) == -1, "a stored knob that reaches no stop is not");
    MP_CHECK(division(1391) == -1, "and neither is the blower");
    MP_CHECK(division(1307) == -1, "a wind valve open at the start is left to the console");
    PC player;
    player.reset(PC::collect(m, knobOf), {{2, "Great"}});
    std::vector<PC::Change> moved;
    player.generalCancel(moved);
    for (const auto& c : moved) MP_CHECK(c.id != 1307, "a general cancel leaves the wind on");
    MP_CHECK(!moved.empty(), "and still pushes in the rest");
    MP_CHECK(division(1313) == -1, "the stop's own knob is held as the stop, once");
  }
};
static StoredKnobTest g_storedKnob;

}  // namespace
