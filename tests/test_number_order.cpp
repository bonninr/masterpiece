// Names and lists by the numbers in the organ's definition. The tables an
// organ is kept in have no order of their own: the first one found was the
// last in the file on one system and the first on another.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_control/Combinations.h"
#include "../src/mp_ui/Panels.h"
#ifdef MP_TEST_HAS_API
#include "../src/mp_api/ControlModel.h"
#endif

#include <string>

namespace {

using mp::test::Category;
using mp::test::Hands;
using mp::test::noteOff;
using mp::test::noteOn;
using mp::test::onBothNetworks;
using mp::test::SmallOrgan;

juce::String list(const char* type, const juce::String& rows) {
  return "<ObjectList ObjectType=\"" + juce::String(type) + "\">" + rows + "</ObjectList>";
}

juce::String button(int id) {
  return "<Switch><SwitchID>" + juce::String(id) + "</SwitchID><Name>W" + juce::String(id) +
         "</Name><Latching>N</Latching></Switch>";
}

// The swell shoes of a panel stand in the order of their boxes, and a finger
// on one moves the shoe alone, not the panel under it.
class PanelShoesTest final : public mp::test::Test {
public:
  PanelShoesTest() : Test("functional.ui.panel-shoes", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    juce::String boxes, shoes;
    for (const auto& [id, name] : {std::pair<int, const char*>{3, "Solo"}, {1, "Swell"}, {2, "Choir"}}) {
      boxes << "<Enclosure><EnclosureID>" << id << "</EnclosureID><Name>" << name
            << "</Name><ShutterPositionContinuousControlID>" << 10 + id
            << "</ShutterPositionContinuousControlID></Enclosure>";
      shoes << "<ContinuousControl><ControlID>" << 10 + id << "</ControlID><Name>" << name
            << "</Name></ContinuousControl>";
    }
    SmallOrgan organ("mp-panel-shoes", 1, 7168, false, {}, list("ContinuousControl", shoes) + list("Enclosure", boxes));
    Hands hands(organ.odf);
    const auto sections = mp::ui::panelSections(hands.proc);
    MP_CHECK(!sections.empty() && sections.back().kind == mp::ui::PanelSection::Kind::Controls, "the panel has shoes");
    std::string names;
    for (const auto& e : sections.back().elements) names += " " + e.name;
    MP_CHECK(names.rfind(" Swell Choir Solo", 0) == 0, "in the order of their boxes:" + names);

    mp::ui::PanelView view(hands.proc, 0, {});
    view.setSize(800, 400);
    int cell = 0;
    for (const auto& s : sections)
      for (const auto& e : s.elements) {
        const auto* c = view.cellForTest(cell++);
        MP_CHECK(c != nullptr, "the panel shows " + e.name);
        if (s.kind == mp::ui::PanelSection::Kind::Controls)
          MP_CHECK(c->getViewportIgnoreDragFlag(), "the panel leaves a finger on " + e.name + " alone");
      }
  }
};
PanelShoesTest g_panelShoes;

// Three stops on one knob: the first of them names it. Three switches with
// the code of General 1: the first is its piston. Three switches drawn for
// one key: the last is the key, on both networks.
class FirstByNumberTest final : public mp::test::Test {
public:
  FirstByNumberTest() : Test("functional.control.first-by-number", Category::Functional) {}
  void run() override {
    juce::String stops, switches, keys;
    for (const auto& [id, name] : {std::pair<int, const char*>{960, "Third"}, {950, "First"}, {955, "Second"}})
      stops << "<Stop><StopID>" << id << "</StopID><Name>" << name
            << "</Name><DivisionID>801</DivisionID><ControllingSwitchID>1190</ControllingSwitchID></Stop>";
    for (const int id : {1341, 1343, 1342}) {
      switches << button(id);
      keys << "<KeyboardKey><KeyboardID>701</KeyboardID><SwitchID>" << id
           << "</SwitchID><NormalMIDINoteNumber>40</NormalMIDINoteNumber></KeyboardKey>";
    }
    // One pipe behind a pallet: without any, the classic network leaves the
    // switches of the keys as they are.
    const juce::String pallet =
        list("Rank", "<Rank><RankID>290</RankID><Name>Action</Name></Rank>") +
        list("Pipe_SoundEngine01",
             "<Pipe_SoundEngine01><PipeID>3900</PipeID><RankID>290</RankID>"
             "<ControllingPalletSwitchID>1194</ControllingPalletSwitchID>"
             "<NormalMIDINoteNumber>40</NormalMIDINoteNumber></Pipe_SoundEngine01>") +
        list("Pipe_SoundEngine01_Layer",
             "<Pipe_SoundEngine01_Layer><LayerID>4900</LayerID><PipeID>3900</PipeID></Pipe_SoundEngine01_Layer>") +
        list("Pipe_SoundEngine01_AttackSample",
             "<Pipe_SoundEngine01_AttackSample><UniqueID>5900</UniqueID><LayerID>4900</LayerID>"
             "<SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>");
    SmallOrgan organ("mp-first-by-number", 1, 7169, false, switches,
                     list("Stop", stops) + list("KeyboardKey", keys) + pallet);
    onBothNetworks([&](mp::OrganNetwork::Kind kind, const std::string& which) {
      Hands hands(organ.odf, kind);
      auto& proc = hands.proc;
      MP_CHECK(proc.displayNameOf(mp::MidiTargetKind::Switch, 1190) == "First",
               "the first stop names the knob" + which + ": " + proc.displayNameOf(mp::MidiTargetKind::Switch, 1190));
      const auto in = [&] {
        hands.run(2);
        std::string out;
        for (const int id : {1341, 1342, 1343})
          if (proc.shownSwitchEngaged(id)) out += " " + std::to_string(id);
        return out;
      };
      proc.clearChannelAssignments();
      proc.setKeyboardForChannel(1, 701);
      hands.host({noteOn(1, 40)});
      MP_CHECK(in() == " 1343", "the last switch is the key" + which + ":" + in());
      hands.host({noteOff(1, 40)});
      MP_CHECK(in().empty(), "and comes up with it" + which + ":" + in());
    });

    mp::OrganModel m;
    for (const int id : {30, 10, 20}) {
      m.switches[id].switchId = id;
      m.switches[id].asgnCode = 101;
    }
    m.combinations[1].combinationId = 1;
    m.combinations[1].type = 101;
    mp::CombinationSystem cs;
    cs.reset(m);
    MP_CHECK(cs.combinationForSwitch(10) == 1 && cs.combinationForSwitch(20) == 0 && cs.combinationForSwitch(30) == 0,
             "the first switch with its code is the piston");
  }
};
FirstByNumberTest g_firstByNumber;

#ifdef MP_TEST_HAS_API
// A manual with the stops of three divisions: its coupler is listed with the
// division the manual is named for.
class CouplerDivisionTest final : public mp::test::Test {
public:
  CouplerDivisionTest() : Test("functional.api.coupler-division", Category::Functional) {}
  void run() override {
    const auto division = [](int id, const char* name) {
      return "<Division><DivisionID>" + juce::String(id) + "</DivisionID><Name>" + name + "</Name></Division>";
    };
    SmallOrgan organ(
        "mp-coupler-division", 1, 7170, false, {},
        list("Division", division(851, "Anches") + division(852, "Grand Orgue") + division(853, "Solo")) +
            list("Keyboard", "<Keyboard><KeyboardID>750</KeyboardID><Name>GO</Name>"
                             "<Hint_PrimaryAssociatedDivisionID>852</Hint_PrimaryAssociatedDivisionID>"
                             "<Hint_SecondAssociatedDivisionID>851</Hint_SecondAssociatedDivisionID>"
                             "<Hint_ThirdAssociatedDivisionID>853</Hint_ThirdAssociatedDivisionID></Keyboard>") +
            list("KeyAction", "<KeyAction><SourceKeyboardID>750</SourceKeyboardID>"
                              "<DestIsKeyboardNotDivision>Y</DestIsKeyboardNotDivision><DestKeyboardID>701</DestKeyboardID>"
                              "<ConditionSwitchID>1191</ConditionSwitchID><ActionTypeCode>1</ActionTypeCode>"
                              "<ActionEffectCode>1</ActionEffectCode>"
                              "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey>"
                              "<NumberOfKeys>61</NumberOfKeys></KeyAction>"));
    Hands hands(organ.odf);
    mp::api::ControlModel m(hands.proc);
    mp::api::Error e{};
    const juce::var all = m.list(mp::api::Type::Switch, e, true);
    MP_CHECK(all["items"].isArray(), "the organ's switches are listed");
    int at = -1;
    for (const auto& item : *all["items"].getArray())
      if (static_cast<int>(item["odfId"]) == 1191) at = static_cast<int>(item["division"]);
    const juce::var of = m.describe(mp::api::Type::Division, at, e);
    MP_CHECK(of["name"].toString() == "Grand Orgue", "the coupler is the Grand Orgue's: " + of["name"].toString().toStdString());
  }
};
CouplerDivisionTest g_couplerDivision;
#endif

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
