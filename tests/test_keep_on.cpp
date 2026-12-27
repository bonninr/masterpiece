// A control the player keeps on (#1832): a Barker machine, a ventil or a
// coupler is drawn at every load, and no piston, cancel, sequencer or
// crescendo step moves it, the organ's own or the program's. The hand does.
#include "MpTest.h"

#include "../src/mp_control/PlayerCombinations.h"

#include <algorithm>
#include <set>
#include <string>
#include <vector>

using mp::test::Category;

namespace {

using PC = mp::PlayerCombinations;

PC::Element element(mp::Id id, mp::Id division = 0) {
  PC::Element e;
  e.id = id;
  e.divisionId = division;
  e.name = "element " + std::to_string(id);
  return e;
}

// What is drawn, moved by the changes a piston gives.
struct Drawn {
  std::set<mp::Id> on;
  PC::Reader reader() const {
    return [this](const PC::Element& e) { return on.count(e.id) != 0; };
  }
  void apply(std::vector<PC::Change>& changes) {
    for (const auto& c : changes) {
      if (c.engage) on.insert(c.id);
      else on.erase(c.id);
    }
    changes.clear();
  }
};

class KeepOnRegistrationsTest final : public mp::test::Test {
public:
  KeepOnRegistrationsTest() : Test("functional.combinations.keep-on", Category::Functional) {}

  void run() override {
    PC pc;
    // 1 and 2 are stops of division 10, 3 is the machine, in division 10 too.
    pc.reset({element(1, 10), element(2, 10), element(3, 10)}, {{10, "Great"}});
    pc.setReversibleCount(10);
    pc.setScopedCount(10);
    Drawn d;
    std::vector<PC::Change> out;
    const auto kept = [](const PC::Element& e) { return e.id == 3; };

    // A general stored before the choice, with the machine off.
    d.on = {1};
    MP_CHECK(pc.captureGeneral(1, d.reader()), "a general is stored");
    pc.setKeptOn(kept);
    d.on = {2, 3};
    pc.recallGeneral(1, out);
    d.apply(out);
    MP_CHECK((d.on == std::set<mp::Id>{1, 3}), "a general leaves the machine on");
    pc.generalCancel(out);
    d.apply(out);
    MP_CHECK((d.on == std::set<mp::Id>{3}), "a general cancel leaves it on");
    d.on = {1, 2, 3};
    pc.divisionalCancel(10, out);
    d.apply(out);
    MP_CHECK((d.on == std::set<mp::Id>{3}), "a divisional cancel leaves it on");

    // By hand it goes in, and a piston that stored it on leaves it so.
    d.on = {2, 3};
    MP_CHECK(pc.captureGeneral(2, d.reader()), "a general stored with the machine on");
    d.on = {1};
    pc.recallGeneral(2, out);
    d.apply(out);
    MP_CHECK((d.on == std::set<mp::Id>{2}), "a piston doesn't put it on either");

    // The sequencer and the divisionals.
    d.on = {1, 3};
    MP_CHECK(pc.captureDivisional(10, 1, d.reader()), "a divisional is stored");
    d.on = {3};
    pc.recallDivisional(10, 1, out);
    d.apply(out);
    MP_CHECK((d.on == std::set<mp::Id>{1, 3}), "a divisional draws its stop and leaves the machine");
    d.on = {2};
    (void)pc.stepNext(true, d.reader(), out);
    out.clear();
    d.on = {3};
    (void)pc.gotoFrame(1, false, d.reader(), out);
    d.apply(out);
    MP_CHECK((d.on == std::set<mp::Id>{2, 3}), "a frame leaves it on");

    // The crescendo, stored with the machine on: closing it leaves it on.
    d.on = {1, 3};
    MP_CHECK(pc.captureCrescendo(5, d.reader()), "a crescendo step is stored");
    pc.moveCrescendo(0, d.reader(), out);
    d.apply(out);
    MP_CHECK((d.on == std::set<mp::Id>{3}), "a closed crescendo leaves it on");
    d.on = {};
    pc.moveCrescendo(5, d.reader(), out);
    d.apply(out);
    MP_CHECK((d.on == std::set<mp::Id>{1}), "and an open one doesn't put it on");
    pc.moveCrescendo(0, d.reader(), out);
    out.clear();

    // A reversible stored with it on: the machine is no part of its press.
    d.on = {1, 3};
    MP_CHECK(pc.captureReversible(1, d.reader()), "a reversible is stored");
    d.on = {};
    pc.fireReversible(1, d.reader(), out);
    d.apply(out);
    MP_CHECK((d.on == std::set<mp::Id>{1}), "a reversible draws its stop alone");
    MP_CHECK(pc.reversibleLit(1, d.reader()), "and is lit with the machine off");
    d.on = {1, 3};
    pc.fireReversible(1, d.reader(), out);
    d.apply(out);
    MP_CHECK((d.on == std::set<mp::Id>{3}), "pressed again, it takes its stop back and leaves the machine");

    // A scoped piston, and Show scope.
    d.on = {1, 2, 3};
    MP_CHECK(pc.setScope(1, d.reader()), "a scope is set");
    d.on = {2};
    MP_CHECK(pc.captureScoped(1, d.reader()), "a scoped piston is stored");
    d.on = {1, 3};
    pc.recallScoped(1, out);
    d.apply(out);
    MP_CHECK((d.on == std::set<mp::Id>{2, 3}), "a scoped piston leaves it on");
    d.on = {1};
    MP_CHECK(pc.setScope(2, d.reader()), "a scope without the machine");
    d.on = {2, 3};
    pc.drawScope(2, out);
    d.apply(out);
    MP_CHECK((d.on == std::set<mp::Id>{1, 3}), "Show scope leaves it on");

    // Kept no longer: a piston recalls it as it was when the piston was stored.
    pc.setKeptOn({});
    d.on = {1};
    pc.recallGeneral(2, out);
    d.apply(out);
    MP_CHECK((d.on == std::set<mp::Id>{2, 3}), "a piston stored with it on draws it again");
    pc.recallGeneral(1, out);
    d.apply(out);
    MP_CHECK((d.on == std::set<mp::Id>{1}), "one stored with it off puts it in");
    pc.generalCancel(out);
    d.apply(out);
    MP_CHECK(d.on.empty(), "and a cancel cancels everything");
  }
};
static KeepOnRegistrationsTest g_keepOnRegistrations;

}  // namespace

#ifdef MP_TEST_HAS_AUDIO
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/Console.h"
#include "../src/mp_ui/MidiEventDialog.h"
#include "../src/mp_ui/ScoreRegistration.h"

namespace {

// Two manuals, a stop with a knob and an inner switch, a coupler wired the
// same way, a machine no key action reads, and the organ's own general,
// divisional cancel and general cancel, which move the inner switches.
constexpr const char* kOrgan =
    "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
    "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Keep on</Identification_Name></_General></ObjectList>"
    "<ObjectList ObjectType=\"Keyboard\">"
    "<Keyboard><KeyboardID>701</KeyboardID><Name>Great</Name><KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys>"
    "<KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey>"
    "<Hint_PrimaryAssociatedDivisionID>1</Hint_PrimaryAssociatedDivisionID></Keyboard>"
    "<Keyboard><KeyboardID>702</KeyboardID><Name>Swell</Name><KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys>"
    "<KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey>"
    "<Hint_PrimaryAssociatedDivisionID>2</Hint_PrimaryAssociatedDivisionID></Keyboard></ObjectList>"
    "<ObjectList ObjectType=\"Division\"><Division><DivisionID>1</DivisionID><Name>Great</Name></Division>"
    "<Division><DivisionID>2</DivisionID><Name>Swell</Name></Division></ObjectList>"
    "<ObjectList ObjectType=\"KeyAction\">"
    "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision>"
    "<DestDivisionID>1</DestDivisionID><Name>Great to Great</Name><ActionTypeCode>1</ActionTypeCode>"
    "<ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey>"
    "<NumberOfKeys>61</NumberOfKeys></KeyAction>"
    "<KeyAction><SourceKeyboardID>702</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision>"
    "<DestDivisionID>2</DestDivisionID><Name>Swell to Swell</Name><ActionTypeCode>1</ActionTypeCode>"
    "<ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey>"
    "<NumberOfKeys>61</NumberOfKeys></KeyAction>"
    "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision>"
    "<DestDivisionID>2</DestDivisionID><ConditionSwitchID>2020</ConditionSwitchID><Name>Swell to Great</Name>"
    "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode>"
    "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction></ObjectList>"
    "<ObjectList ObjectType=\"Switch\">"
    "<Switch><SwitchID>16</SwitchID><Name>Bordun 16</Name><Latching>Y</Latching><Clickable>Y</Clickable></Switch>"
    "<Switch><SwitchID>2016</SwitchID><Name>Bordun 16 inner</Name><Latching>Y</Latching><Clickable>N</Clickable>"
    "<AccessibleForInput>N</AccessibleForInput></Switch>"
    "<Switch><SwitchID>20</SwitchID><Name>Swell to Great</Name><Latching>Y</Latching><Clickable>Y</Clickable></Switch>"
    "<Switch><SwitchID>2020</SwitchID><Name>Swell to Great inner</Name><Latching>Y</Latching><Clickable>N</Clickable>"
    "<AccessibleForInput>N</AccessibleForInput></Switch>"
    "<Switch><SwitchID>30</SwitchID><Name>Barker</Name><Latching>Y</Latching><Clickable>Y</Clickable></Switch>"
    "<Switch><SwitchID>61</SwitchID><Name>General 1</Name><Latching>N</Latching><Clickable>Y</Clickable></Switch>"
    "<Switch><SwitchID>65</SwitchID><Name>Great cancel</Name><Latching>N</Latching><Clickable>Y</Clickable></Switch>"
    "<Switch><SwitchID>66</SwitchID><Name>General cancel</Name><Latching>N</Latching><Clickable>Y</Clickable></Switch>"
    "</ObjectList>"
    "<ObjectList ObjectType=\"SwitchLinkage\">"
    "<SwitchLinkage><SourceSwitchID>16</SourceSwitchID><DestSwitchID>2016</DestSwitchID>"
    "<EngageLinkActionCode>1</EngageLinkActionCode><DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>"
    "<SwitchLinkage><SourceSwitchID>2016</SourceSwitchID><DestSwitchID>16</DestSwitchID>"
    "<EngageLinkActionCode>1</EngageLinkActionCode><DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>"
    "<SwitchLinkage><SourceSwitchID>20</SourceSwitchID><DestSwitchID>2020</DestSwitchID>"
    "<EngageLinkActionCode>1</EngageLinkActionCode><DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>"
    "<SwitchLinkage><SourceSwitchID>2020</SourceSwitchID><DestSwitchID>20</DestSwitchID>"
    "<EngageLinkActionCode>1</EngageLinkActionCode><DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>"
    "</ObjectList>"
    "<ObjectList ObjectType=\"Stop\"><Stop><StopID>16</StopID><Name>Bordun 16</Name>"
    "<DivisionID>1</DivisionID><ControllingSwitchID>2016</ControllingSwitchID></Stop></ObjectList>"
    "<ObjectList ObjectType=\"Combination\">"
    "<Combination><CombinationID>61</CombinationID><Name>General 1</Name><CombinationTypeCode>2</CombinationTypeCode>"
    "<ActivatingSwitchID>61</ActivatingSwitchID><AllowsCapture>N</AllowsCapture></Combination>"
    "<Combination><CombinationID>65</CombinationID><Name>Great cancel</Name><CombinationTypeCode>7</CombinationTypeCode>"
    "<ActivatingSwitchID>65</ActivatingSwitchID><AllowsCapture>N</AllowsCapture></Combination>"
    "<Combination><CombinationID>66</CombinationID><Name>General cancel</Name><CombinationTypeCode>6</CombinationTypeCode>"
    "<ActivatingSwitchID>66</ActivatingSwitchID><AllowsCapture>N</AllowsCapture></Combination></ObjectList>"
    "<ObjectList ObjectType=\"CombinationElement\">"
    "<CombinationElement><CombinationElementID>1</CombinationElementID><CombinationID>61</CombinationID>"
    "<ControlledSwitchID>2016</ControlledSwitchID><InitialStoredStateIsEngaged>Y</InitialStoredStateIsEngaged></CombinationElement>"
    "<CombinationElement><CombinationElementID>2</CombinationElementID><CombinationID>61</CombinationID>"
    "<ControlledSwitchID>2020</ControlledSwitchID><InitialStoredStateIsEngaged>N</InitialStoredStateIsEngaged></CombinationElement>"
    "<CombinationElement><CombinationElementID>3</CombinationElementID><CombinationID>61</CombinationID>"
    "<ControlledSwitchID>30</ControlledSwitchID><InitialStoredStateIsEngaged>N</InitialStoredStateIsEngaged></CombinationElement>"
    "<CombinationElement><CombinationElementID>4</CombinationElementID><CombinationID>65</CombinationID>"
    "<ControlledSwitchID>2020</ControlledSwitchID><InitialStoredStateIsEngaged>N</InitialStoredStateIsEngaged></CombinationElement>"
    "<CombinationElement><CombinationElementID>5</CombinationElementID><CombinationID>66</CombinationID>"
    "<ControlledSwitchID>2016</ControlledSwitchID><InitialStoredStateIsEngaged>N</InitialStoredStateIsEngaged></CombinationElement>"
    "<CombinationElement><CombinationElementID>6</CombinationElementID><CombinationID>66</CombinationID>"
    "<ControlledSwitchID>2020</ControlledSwitchID><InitialStoredStateIsEngaged>N</InitialStoredStateIsEngaged></CombinationElement>"
    "<CombinationElement><CombinationElementID>7</CombinationElementID><CombinationID>66</CombinationID>"
    "<ControlledSwitchID>30</ControlledSwitchID><InitialStoredStateIsEngaged>N</InitialStoredStateIsEngaged></CombinationElement>"
    "</ObjectList></Hauptwerk>";

class KeepOnOrganTest final : public mp::test::Test {
public:
  KeepOnOrganTest() : Test("functional.control.keep-on", Category::Functional) {}

  // The item of the control's menu, by its name: 0 not there, 1 there, 2 ticked.
  static int item(mp::MasterpieceProcessor& proc, mp::Id sw) {
    const auto menu = mp::ui::switchMidiMenu(proc, sw);
    for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
      if (it.getItem().text == TRANS("Keep on")) return it.getItem().isTicked ? 2 : 1;
    return 0;
  }

  static juce::ToggleButton* tickIn(juce::Component& c) {
    for (auto* child : c.getChildren()) {
      if (auto* b = dynamic_cast<juce::ToggleButton*>(child); b != nullptr && b->getButtonText() == TRANS("Keep on"))
        return b;
      if (auto* found = tickIn(*child)) return found;
    }
    return nullptr;
  }

  void press(mp::MasterpieceProcessor& proc, mp::Id piston) {
    proc.setSwitchEngaged(piston, true);
    if (proc.switchEngaged(piston)) proc.setSwitchEngaged(piston, false);
  }

  void run() override {
    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-keep-on");
    dir.getChildFile("OrganDefinitions").createDirectory();
    const juce::File odf = dir.getChildFile("OrganDefinitions").getChildFile("keep.Organ_Hauptwerk_xml");
    odf.replaceWithText(kOrgan);
    juce::File settings;
    {
      mp::MasterpieceProcessor proc;
      settings = proc.settingsFileFor(odf);
      settings.deleteFile();
      MP_CHECK(proc.loadOrgan(odf, 0, /*graphicsOnly=*/true).ok, "the organ loads");
      MP_CHECK(proc.canKeepOn(20) && proc.canKeepOn(30) && proc.canKeepOn(16),
               "a coupler, a machine and a stop can be kept on");
      MP_CHECK(!proc.canKeepOn(61) && !proc.canKeepOn(66) && !proc.canKeepOn(999), "a piston can't");
      MP_CHECK(item(proc, 20) == 1 && item(proc, 61) == 0, "the menu offers it on a coupler and not on a piston");

      // As it was: the organ's own cancel puts everything in.
      for (const mp::Id sw : {16, 20, 30}) proc.setSwitchEngaged(sw, true);
      press(proc, 66);
      MP_CHECK(!proc.switchEngaged(16) && !proc.switchEngaged(20) && !proc.switchEngaged(30), "the organ's cancel cancels");

      // The choice draws it at once.
      proc.setKeptOn(20, true);
      proc.setKeptOn(30, true);
      proc.setKeptOn(61, true);
      MP_CHECK(proc.switchEngaged(20) && proc.switchEngaged(30), "a control kept on is drawn at once");
      MP_CHECK(proc.keptOn(20) && proc.keptOn(30) && !proc.keptOn(61), "and says so; the piston doesn't");
      MP_CHECK(item(proc, 20) == 2 && item(proc, 16) == 1, "its menu shows the tick, the others' don't");

      // The organ's own pistons, which move the inner switch.
      proc.setSwitchEngaged(16, true);
      press(proc, 66);
      MP_CHECK(!proc.switchEngaged(16), "the organ's general cancel takes the stop");
      MP_CHECK(proc.switchEngaged(20) && proc.switchEngaged(2020) && proc.switchEngaged(30),
               "and leaves the coupler and the machine");
      press(proc, 61);
      MP_CHECK(proc.switchEngaged(16) && proc.switchEngaged(20) && proc.switchEngaged(30), "so does its general");
      press(proc, 65);
      MP_CHECK(proc.switchEngaged(20), "and its divisional cancel");

      // The program's own.
      proc.pressGeneralCancel();
      MP_CHECK(!proc.switchEngaged(16) && proc.switchEngaged(20) && proc.switchEngaged(30),
               "the program's general cancel leaves them");
      proc.pressDivisionalCancel(1);
      MP_CHECK(proc.switchEngaged(20), "and its divisional cancel");

#if MP_HAS_SCORE
      // A score mark.
      mp::ui::ScoreOrganState mark = mp::ui::captureScoreState(proc);
      mark.drawn.clear();
      mp::ui::applyScoreState(proc, mark);
      MP_CHECK(proc.switchEngaged(20) && proc.switchEngaged(30), "a score mark leaves them");
#endif

      // The hand still moves it, and then no piston puts it back.
      proc.setSwitchEngaged(20, false);
      MP_CHECK(!proc.switchEngaged(20), "a click puts it in");
      press(proc, 61);
      proc.pressGeneralCancel();
      MP_CHECK(!proc.switchEngaged(20), "and the pistons leave it in");
      MP_CHECK(proc.saveOrganSettings(), "the organ's settings save");
      MP_CHECK(settings.loadFileAsString().contains("keepon 20") && settings.loadFileAsString().contains("keepon 30"),
               "the choice is in the organ's file");
    }
    {
      // On again at the next load, though it was left in.
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the organ loads again");
      MP_CHECK(proc.switchEngaged(20) && proc.switchEngaged(2020) && proc.switchEngaged(30), "both are on from the load");
      MP_CHECK(!proc.switchEngaged(16), "the stop isn't");
      press(proc, 66);
      MP_CHECK(proc.switchEngaged(20) && proc.switchEngaged(30), "and the organ's cancel leaves them");

      // The MIDI window has the same tick.
      auto window = mp::ui::MidiEventDialog::makeContent(proc, mp::MidiTargetKind::Switch, 20);
      window->setSize(1040, 530);
      auto* tick = tickIn(*window);
      MP_CHECK(tick != nullptr && tick->getToggleState(), "the MIDI window shows it ticked");
      MP_CHECK(tick != nullptr && !tick->getBounds().isEmpty() && tick->getParentComponent()->getLocalBounds().contains(tick->getBounds()),
               "in full view");
      if (tick != nullptr) tick->setToggleState(false, juce::sendNotificationSync);
      MP_CHECK(!proc.keptOn(20) && proc.switchEngaged(20), "unticked, it stays drawn for now");
      press(proc, 66);
      MP_CHECK(!proc.switchEngaged(20) && proc.switchEngaged(30), "and the next cancel puts it in");
      auto piston = mp::ui::MidiEventDialog::makeContent(proc, mp::MidiTargetKind::Switch, 61);
      MP_CHECK(tickIn(*piston) == nullptr, "a piston's window has no tick");
      MP_CHECK(proc.saveOrganSettings() && !settings.loadFileAsString().contains("keepon 20") &&
                   settings.loadFileAsString().contains("keepon 30"),
               "the file follows");
    }
    settings.deleteFile();
    dir.deleteRecursively();
  }
};
static KeepOnOrganTest g_keepOnOrgan;

// Caen, Azzio and Doesburg draw a coupler on several pages: each copy takes
// MIDI of its own, works the coupler and follows it, and the organ's cancel
// has an element for every one. With one of them left out, the cancel put a
// copy in and the copy took the kept coupler with it.
class KeepOnCopiesTest final : public mp::test::Test {
public:
  KeepOnCopiesTest() : Test("functional.control.keep-on-copies", Category::Functional) {}

  static juce::String organ() {
    juce::String text(kOrgan);
    juce::String copies, links, elements;
    int element = 100;
    for (const int copy : {1120, 1220}) {
      const juce::String id(copy);
      copies << "<Switch><SwitchID>" << id << "</SwitchID><Name>Swell to Great page " << id
             << "</Name><Latching>Y</Latching><Clickable>Y</Clickable></Switch>";
      for (const auto& [from, to] : {std::pair<juce::String, juce::String>{"20", id}, {id, "20"}})
        links << "<SwitchLinkage><SourceSwitchID>" << from << "</SourceSwitchID><DestSwitchID>" << to
              << "</DestSwitchID><EngageLinkActionCode>1</EngageLinkActionCode>"
                 "<DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>";
      for (const char* combination : {"61", "65", "66"})
        elements << "<CombinationElement><CombinationElementID>" << element++ << "</CombinationElementID><CombinationID>"
                 << combination << "</CombinationID><ControlledSwitchID>" << id
                 << "</ControlledSwitchID><InitialStoredStateIsEngaged>N</InitialStoredStateIsEngaged></CombinationElement>";
    }
    const auto into = [&](const char* list, const juce::String& rows) {
      const juce::String open = "<ObjectList ObjectType=\"" + juce::String(list) + "\">";
      text = text.replace(open, open + rows);
    };
    into("Switch", copies);
    into("SwitchLinkage", links);
    into("CombinationElement", elements);
    return text;
  }

  void press(mp::MasterpieceProcessor& proc, mp::Id piston) {
    proc.setSwitchEngaged(piston, true);
    if (proc.switchEngaged(piston)) proc.setSwitchEngaged(piston, false);
  }

  void run() override {
    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-keep-on-copies");
    dir.getChildFile("OrganDefinitions").createDirectory();
    const juce::File odf = dir.getChildFile("OrganDefinitions").getChildFile("copies.Organ_Hauptwerk_xml");
    odf.replaceWithText(organ());
    juce::File settings;
    const std::vector<mp::Id> pages{20, 1120, 1220};
    for (const mp::Id chosen : pages) {
      const auto say = [&](const char* what) { return "kept on at " + std::to_string(chosen) + ": " + what; };
      mp::MasterpieceProcessor proc;
      settings = proc.settingsFileFor(odf);
      settings.deleteFile();
      MP_CHECK(proc.loadOrgan(odf, 0, /*graphicsOnly=*/true).ok, "the organ loads");
      proc.setKeptOn(chosen, true);
      const auto allIn = [&] {
        return std::all_of(pages.begin(), pages.end(), [&](mp::Id id) { return proc.switchEngaged(id); });
      };
      const auto allSay = [&](bool kept) {
        return std::all_of(pages.begin(), pages.end(), [&](mp::Id id) { return proc.keptOn(id) == kept; });
      };
      MP_CHECK(allIn() && allSay(true), say("every page shows it, drawn and ticked"));
      for (const mp::Id piston : {66, 61, 65}) {
        press(proc, piston);
        MP_CHECK(allIn(), say("the organ's own pistons leave it in"));
      }
      proc.pressGeneralCancel();
      MP_CHECK(allIn(), say("and the program's cancel"));
      // The player's own hand still moves it, on any page.
      proc.setSwitchEngaged(1220, false);
      MP_CHECK(!proc.switchEngaged(20) && !proc.switchEngaged(1120), say("a click on any page puts it off"));
      // Unticked on another page than it was ticked on.
      proc.setKeptOn(chosen == 20 ? 1120 : 20, false);
      MP_CHECK(allSay(false), say("one untick unticks every page"));
      proc.setSwitchEngaged(20, true);
      press(proc, 66);
      MP_CHECK(!proc.switchEngaged(20) && !proc.switchEngaged(1120) && !proc.switchEngaged(1220),
               say("and the cancel takes it again"));
      proc.setKeptOn(chosen, true);
      MP_CHECK(proc.saveOrganSettings(), "the settings save");
    }
    // A file that names a copy, saved before the pages counted as one.
    settings.replaceWithText(settings.loadFileAsString().replace("keepon 20", "keepon 1220"));
    MP_CHECK(settings.loadFileAsString().contains("keepon 1220"), "the file names the copy");
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the organ loads again");
      MP_CHECK(proc.switchEngaged(20) && proc.keptOn(20) && proc.keptOn(1120), "the control is in and ticked");
      press(proc, 66);
      MP_CHECK(proc.switchEngaged(20), "and the cancel leaves it");
    }
    settings.deleteFile();
    dir.deleteRecursively();
  }
};
static KeepOnCopiesTest g_keepOnCopies;

}  // namespace
#endif  // MP_TEST_HAS_AUDIO
