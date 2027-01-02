#include "test_core.h"

// #53: one stop drawn on several pages, the copies linked both ways -- Nancy's
// Bourdon 8' has its Console knob (17), a Left Jamb image (2017) and a Simple
// Jamb knob (344848), each following the others, and only the Console knob
// drives the stop (17 -> 20117 -> 20017). Pushing in the Simple Jamb copy has
// to push the stop in; it used to leave it sounding, the other copies holding
// the Console knob on. Two independent routes into one switch still OR.
class SwitchMirrorTest final : public mp::test::Test {
public:
  SwitchMirrorTest() : Test("functional.switches.mirrored-copies", Category::Functional) {}
  static void wire(mp::OrganModel& m, mp::Id from, mp::Id to) {
    mp::SwitchLinkage l;
    l.sourceSwitchId = from;
    l.destSwitchId = to;
    m.switchLinkages.push_back(l);
  }
  void run() override {
    mp::OrganModel m;
    for (mp::Id id : {17, 2017, 344848, 20117, 20017, 1, 2, 3}) {
      mp::Switch sw;
      sw.switchId = id;
      m.switches[id] = sw;
    }
    wire(m, 344848, 17);
    wire(m, 17, 344848);
    wire(m, 2017, 17);
    wire(m, 17, 2017);
    wire(m, 17, 20117);
    wire(m, 20117, 20017);
    // A pallet reached by two keys: not copies of each other.
    wire(m, 1, 3);
    wire(m, 2, 3);

    mp::SwitchNetwork net;
    net.reset(m);
    net.set(344848, true);
    MP_CHECK(net.engaged(17) && net.engaged(2017) && net.engaged(20017),
             "drawing the Simple Jamb copy draws the Console knob, the other copy and the stop");
    net.set(344848, false);
    MP_CHECK(!net.engaged(17) && !net.engaged(2017) && !net.engaged(20017),
             "and pushing it in pushes them all in -- the other copy does not hold the stop on");
    net.set(17, true);
    net.set(2017, false);
    MP_CHECK(!net.engaged(17) && !net.engaged(344848) && !net.engaged(20017),
             "the same from the Left Jamb copy");

    net.set(1, true);
    net.set(2, true);
    net.set(1, false);
    MP_CHECK(net.engaged(3), "a switch reached by two independent routes stays on while either holds it");
    net.set(2, false);
    MP_CHECK(!net.engaged(3), "and goes off when neither does");
  }
};
static SwitchMirrorTest g_switchMirror;


// A reversible piston flips its drawstop on each press and does nothing when
// let go: a 3/7 linkage, as the reversibles of Friesach, Giubiasco and
// Alessandria are wired, and as a GrandOrgue reversible piston is imported.
// The same organ's general sets and clears what it names and leaves the rest.
class ReversiblePistonTest final : public mp::test::Test {
public:
  ReversiblePistonTest() : Test("functional.switches.reversible-piston", Category::Functional) {}
  void run() override {
    const std::string organ =
        "[Organ]\nChurchName=T\nHasPedals=N\nNumberOfManuals=1\nNumberOfRanks=1\n"
        "NumberOfReversiblePistons=1\nNumberOfGenerals=1\n"
        "[ReversiblePiston001]\nName=Rev\nObjectType=STOP\nManualNumber=1\nObjectNumber=1\n"
        "[General001]\nName=G\nNumberOfStops=2\nStopManual001=1\nStopNumber001=1\n"
        "StopManual002=1\nStopNumber002=-2\n"
        "[Rank001]\nName=P\nFirstMidiNoteNumber=36\nNumberOfLogicalPipes=1\nPipe001=p.wav\n"
        "[Manual001]\nName=I\nNumberOfLogicalKeys=1\nNumberOfAccessibleKeys=1\n"
        "FirstAccessibleKeyMIDINoteNumber=36\nNumberOfStops=3\nStop001=1\nStop002=2\nStop003=3\n"
        "[Stop001]\nName=A\nNumberOfRanks=1\nRank001=1\nNumberOfAccessiblePipes=1\n"
        "[Stop002]\nName=B\nNumberOfRanks=1\nRank001=1\nNumberOfAccessiblePipes=1\n"
        "[Stop003]\nName=C\nNumberOfRanks=1\nRank001=1\nNumberOfAccessiblePipes=1\n";
    const auto rep = mp::convertGrandOrgueText(organ);
    MP_CHECK(rep.ok, rep.error);
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(rep.xml, "t.organ", o, m, d), "converted definition must load");
    MP_CHECK(d.unmappedLinkageCodes.empty(), "3/7 is a known wiring");
    const mp::Id stopA = m.stops.at(2001).controllingSwitchId;
    mp::SwitchNetwork net;
    net.reset(m);
    const mp::Id piston = 12501;
    MP_CHECK(!net.engaged(stopA), "the stop starts off");
    net.set(piston, true);
    MP_CHECK(net.engaged(stopA), "a press draws it");
    net.set(piston, false);
    MP_CHECK(net.engaged(stopA), "letting go does nothing");
    net.set(piston, true);
    net.set(piston, false);
    MP_CHECK(!net.engaged(stopA), "the next press puts it back in");

    MP_CHECK(m.combinations.size() == 1, "the general is a combination");
    const auto& combo = m.combinations.begin()->second;
    MP_CHECK(combo.elements.size() == 2, "naming two stops, not the third");
    bool aOn = false, bOff = false;
    for (const auto& e : combo.elements) {
      if (e.controlledSwitchId == stopA) aOn = e.storedEngaged;
      if (e.controlledSwitchId == m.stops.at(2002).controllingSwitchId) bOff = !e.storedEngaged;
    }
    MP_CHECK(aOn && bOff, "A is stored on, B off");
  }
};
static ReversiblePistonTest g_reversiblePiston;

// A GrandOrgue reversible piston is drawn lit while its drawstop is drawn, and
// dark while it is not, as GrandOrgue draws it (#587). It used to show its own
// state: lit only while held. A drawstop displayed inverted inverts its
// piston too.
class ReversiblePistonShowsItsStopTest final : public mp::test::Test {
public:
  ReversiblePistonShowsItsStopTest()
      : Test("functional.switches.reversible-piston-shows-its-stop", Category::Functional) {}
  void run() override {
    const std::string organ =
        "[Organ]\nChurchName=T\nHasPedals=N\nNumberOfManuals=1\nNumberOfRanks=1\n"
        "NumberOfReversiblePistons=2\n"
        "[ReversiblePiston001]\nName=RevA\nObjectType=STOP\nManualNumber=1\nObjectNumber=1\n"
        "Displayed=Y\n"
        "[ReversiblePiston002]\nName=RevB\nObjectType=STOP\nManualNumber=1\nObjectNumber=2\n"
        "Displayed=Y\n"
        "[Rank001]\nName=P\nFirstMidiNoteNumber=36\nNumberOfLogicalPipes=1\nPipe001=p.wav\n"
        "[Manual001]\nName=I\nNumberOfLogicalKeys=1\nNumberOfAccessibleKeys=1\n"
        "FirstAccessibleKeyMIDINoteNumber=36\nNumberOfStops=2\nStop001=1\nStop002=2\n"
        "[Stop001]\nName=A\nNumberOfRanks=1\nRank001=1\nNumberOfAccessiblePipes=1\nDisplayed=Y\n"
        "[Stop002]\nName=B\nNumberOfRanks=1\nRank001=1\nNumberOfAccessiblePipes=1\nDisplayed=Y\n"
        "DisplayInInvertedState=Y\n";
    const auto rep = mp::convertGrandOrgueText(organ);
    MP_CHECK(rep.ok, rep.error);
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(rep.xml, "t.organ", o, m, d), "converted definition must load");
    const mp::Id stopA = m.stops.at(2001).controllingSwitchId;
    const mp::Id stopB = m.stops.at(2002).controllingSwitchId;
    const auto& revA = m.switches.at(12501);
    const auto& revB = m.switches.at(12502);
    MP_CHECK(revA.dispInstanceId != 0 && revB.dispInstanceId != 0, "both pistons are drawn");
    MP_CHECK(revA.dispShownSwitchId == stopA, "the first piston shows stop A");
    MP_CHECK(revB.dispShownSwitchId == stopB, "the second shows stop B");
    MP_CHECK(!revA.latching && revA.clickable, "the piston stays a button that is pressed");
    MP_CHECK(m.switches.at(stopA).dispShownSwitchId == 0, "a drawstop shows itself");

    // The frame drawn for "off" (the first) is the piston's off picture, and
    // its on picture for the piston of an inverted drawstop.
    auto offFrame = [&](mp::Id instanceId) {
      for (const auto& [pid, page] : m.displayPages) {
        (void)pid;
        for (const auto& inst : page.instances) {
          if (inst.instanceId != instanceId) continue;
          for (const auto& el : m.imageSets.at(inst.imageSetId).elements)
            if (el.index == revA.dispIndexDisengaged) return el.bitmapFile + el.name;
        }
      }
      return std::string();
    };
    const std::string offA = offFrame(revA.dispInstanceId), offB = offFrame(revB.dispInstanceId);
    MP_CHECK(offA.find("_off") != std::string::npos, "piston A is dark while A is off: " + offA);
    MP_CHECK(offB.find("_on") != std::string::npos, "piston B, inverted as B is: " + offB);

    // A press still flips the stop, and a release leaves it.
    mp::SwitchNetwork net;
    net.reset(m);
    net.set(12501, true);
    net.set(12501, false);
    MP_CHECK(net.engaged(stopA) && !net.engaged(12501), "drawn by a press; the piston itself is let go");
  }
};
static ReversiblePistonShowsItsStopTest g_reversiblePistonShowsItsStop;

// A drawstop latches when the definition marks it momentary (#445). Stop 2
// is wired as Pekela's demo wires sixteen of its stops: the knob and the stop
// switch Latching N, each following the one before. A Tutti that reaches two
// stops, a reversible on a toggling link, and a stop no drawn switch reaches
// keep the definition's momentary switches.
class DrawstopLatchesTest final : public mp::test::Test {
public:
  DrawstopLatchesTest() : Test("functional.switches.drawstop-latches", Category::Functional) {}
  void run() override {
    const std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><o><a>1</a></o></ObjectList>"
        "<ObjectList ObjectType=\"Switch\">"
        "<o><a>10</a><b>knob 1</b><i>Y</i><k>1</k></o>"
        "<o><a>11</a><b>stop 1</b></o>"
        "<o><a>12</a><b>node 1</b><d>N</d></o>"
        "<o><a>20</a><b>knob 2</b><d>N</d><i>Y</i><k>2</k></o>"
        "<o><a>21</a><b>stop 2</b><d>N</d></o>"
        "<o><a>22</a><b>node 2</b><d>N</d></o>"
        "<o><a>30</a><b>Tutti</b><d>N</d><i>Y</i><k>3</k></o>"
        "<o><a>40</a><b>reversible</b><d>N</d><i>Y</i><k>4</k></o>"
        "<o><a>50</a><b>input 3</b><d>N</d></o>"
        "<o><a>51</a><b>stop 3</b><d>N</d></o>"
        "<o><a>52</a><b>node 3</b><d>N</d></o>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"SwitchLinkage\">"
        "<o><a>10</a><b>11</b></o><o><a>11</a><b>10</b></o><o><a>11</a><b>12</b></o>"
        "<o><a>20</a><b>21</b></o><o><a>21</a><b>22</b></o>"
        "<o><a>30</a><b>11</b></o><o><a>30</a><b>21</b></o>"
        "<o><a>40</a><b>21</b><f>3</f><g>7</g></o>"
        "<o><a>50</a><b>51</b></o><o><a>51</a><b>52</b></o>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"Stop\">"
        "<o><a>1</a><b>one</b><d>12</d></o><o><a>2</a><b>two</b><d>22</d></o>"
        "<o><a>3</a><b>three</b><d>52</d></o></ObjectList></Hauptwerk>";
    mp::OdfLoader l;
    mp::OdfLoader::Options o;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(l.loadFromXmlString(odf, "a.Organ_Hauptwerk_xml", o, m, d), "the definition loads");
    auto latching = [&m](mp::Id id) { return m.switches.at(id).latching; };
    MP_CHECK(latching(10) && latching(11), "the latching stop is as it was");
    MP_CHECK(latching(20), "the momentary knob latches");
    MP_CHECK(latching(21), "and so does the stop switch it drives");
    MP_CHECK(!latching(22), "the node the engine reads is left as the definition has it");
    MP_CHECK(!latching(30), "a Tutti reaching two stops stays a button");
    MP_CHECK(!latching(40), "a reversible piston stays a button");
    MP_CHECK(!latching(50) && !latching(51), "a stop no drawn switch reaches is left alone");
    MP_CHECK(d.latchedDrawstops == std::vector<mp::Id>({20, 21}), "the two are reported");
  }
};
static DrawstopLatchesTest g_drawstopLatches;

// A latched knob follows its stop switch (#920). Pekela wires a momentary stop
// with a knob on each page, both driving the stop switch and neither driven
// back. The general cancel and the combinations move the stop switch; the
// knobs go with it, on both pages.
class LatchedKnobsFollowTest final : public mp::test::Test {
public:
  LatchedKnobsFollowTest() : Test("functional.switches.latched-knobs-follow", Category::Functional) {}
  void run() override {
    const std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><o><a>1</a></o></ObjectList>"
        "<ObjectList ObjectType=\"Switch\">"
        "<o><a>20</a><b>knob, first page</b><d>N</d><i>Y</i><k>1</k></o>"
        "<o><a>23</a><b>knob, second page</b><d>N</d><i>Y</i><k>2</k></o>"
        "<o><a>21</a><b>stop</b><d>N</d></o>"
        "<o><a>22</a><b>node</b><d>N</d></o>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"SwitchLinkage\">"
        "<o><a>20</a><b>21</b></o><o><a>23</a><b>21</b></o><o><a>21</a><b>22</b></o>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"Stop\"><o><a>1</a><b>one</b><d>22</d></o></ObjectList></Hauptwerk>";
    mp::OdfLoader l;
    mp::OdfLoader::Options o;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(l.loadFromXmlString(odf, "a.Organ_Hauptwerk_xml", o, m, d), "the definition loads");
    MP_CHECK(d.latchedDrawstops == std::vector<mp::Id>({20, 21, 23}), "both knobs and the stop switch latch");
    mp::SwitchNetwork net;
    net.reset(m);
    net.set(23, true);
    MP_CHECK(net.engaged(21) && net.engaged(22), "the second page's knob draws the stop");
    MP_CHECK(net.engaged(20), "and the first page shows it drawn");
    net.set(21, false);  // a general cancel
    MP_CHECK(!net.engaged(20) && !net.engaged(23) && !net.engaged(22), "a general cancel puts both knobs in");
    net.set(21, true);  // a combination
    MP_CHECK(net.engaged(20) && net.engaged(23) && net.engaged(22), "a combination draws both knobs");
    net.set(20, false);
    MP_CHECK(!net.engaged(21) && !net.engaged(23) && !net.engaged(22), "pushing a knob in takes the stop off");
  }
};
static LatchedKnobsFollowTest g_latchedKnobsFollow;

#ifdef MP_TEST_HAS_AUDIO
// The player's own console: channels set on one organ, taken as the default,
// are what an organ with nothing saved for it starts from -- by role, the
// pedal on the pedal and the first manual on the first manual.
class DefaultConsoleTest final : public mp::test::Test {
public:
  DefaultConsoleTest() : Test("functional.midi.default-console", Category::Functional) {}
  static juce::File organ(const juce::File& dir, const char* name, int id) {
    const juce::String xml =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>" + juce::String(name) +
        "</Identification_Name><Identification_UniqueOrganID>" + juce::String(id) +
        "</Identification_UniqueOrganID></_General></ObjectList>"
        "<ObjectList ObjectType=\"Division\"><Division><DivisionID>1</DivisionID><Name>Pedal</Name></Division>"
        "<Division><DivisionID>2</DivisionID><Name>Great</Name></Division></ObjectList>"
        "<ObjectList ObjectType=\"Keyboard\">"
        "<Keyboard><KeyboardID>1</KeyboardID><Name>Pedal</Name><DefaultInputOutputKeyboardAsgnCode>1</DefaultInputOutputKeyboardAsgnCode>"
        "<Hint_PrimaryAssociatedDivisionID>1</Hint_PrimaryAssociatedDivisionID></Keyboard>"
        "<Keyboard><KeyboardID>2</KeyboardID><Name>Great</Name><DefaultInputOutputKeyboardAsgnCode>2</DefaultInputOutputKeyboardAsgnCode>"
        "<Hint_PrimaryAssociatedDivisionID>2</Hint_PrimaryAssociatedDivisionID></Keyboard></ObjectList>"
        "<ObjectList ObjectType=\"KeyAction\">"
        "<KeyAction><SourceKeyboardID>1</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision>"
        "<DestDivisionID>1</DestDivisionID><ActionTypeCode>1</ActionTypeCode></KeyAction>"
        "<KeyAction><SourceKeyboardID>2</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision>"
        "<DestDivisionID>2</DestDivisionID><ActionTypeCode>1</ActionTypeCode></KeyAction></ObjectList>"
        "</Hauptwerk>";
    const auto f = dir.getChildFile(juce::String(name) + ".Organ_Hauptwerk_xml");
    f.replaceWithText(xml);
    return f;
  }
  void run() override {
    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                               .getChildFile("mp-default-console");
    dir.createDirectory();
    const juce::File a = organ(dir, "ConsoleA", 918273641);
    const juce::File b = organ(dir, "ConsoleB", 918273642);
    mp::MasterpieceProcessor proc;
    const juce::File global = proc.globalSettingsFile();
    const bool hadGlobal = global.existsAsFile();
    const juce::String globalText = hadGlobal ? global.loadFileAsString() : juce::String();

    proc.loadGlobalDefaults();
    MP_CHECK(proc.loadOrgan(a, 0, true).ok, "organ A loads");
    proc.setKeyboardForChannel(5, 1);
    proc.setKeyboardForChannel(1, 2);
    proc.useChannelsAsDefaultConsole();
    MP_CHECK(proc.defaultConsole().at(0) == 5 && proc.defaultConsole().at(1) == 1,
             "the pedal on 5 and the first manual on 1 become the default");

    MP_CHECK(proc.loadOrgan(b, 0, true).ok, "organ B loads");
    MP_CHECK(proc.channelForKeyboard(1) == 5 && proc.channelForKeyboard(2) == 1,
             "an organ with nothing saved starts from the default console");

    // #942: each role can name its device. Saved with the default, and an
    // organ with nothing saved takes the first manual from that device alone.
    const int one = proc.registerMidiDevice("Console One");
    const int two = proc.registerMidiDevice("Console Two");
    proc.setDefaultConsoleDevice(1, "Console Two");
    MP_CHECK(global.loadFileAsString().contains("consolechannel 1 1 Console Two"),
             "the device is saved after the channel, spaces and all");
    {
      mp::MasterpieceProcessor fresh;
      fresh.loadGlobalDefaults();
      MP_CHECK(fresh.defaultConsole().at(1) == 1 && fresh.defaultConsoleDevices().count(1) == 1 &&
                   fresh.defaultConsoleDevices().at(1) == "Console Two" &&
                   fresh.defaultConsoleDevices().count(0) == 0,
               "and read back: the first manual from Console Two, the pedal from any device");
    }
    const juce::File c = organ(dir, "ConsoleC", 918273643);
    MP_CHECK(proc.loadOrgan(c, 0, true).ok, "organ C loads");
    MP_CHECK(proc.keyboardForChannel(1, two) == 2, "channel 1 of Console Two plays the first manual");
    MP_CHECK(proc.keyboardForChannel(1, one) == 0, "channel 1 of Console One plays nothing");
    MP_CHECK(proc.keyboardForChannel(5, one) == 1 && proc.keyboardForChannel(5, two) == 1,
             "the pedal, set with no device, plays from either");
    MP_CHECK(proc.keyboardForChannel(2, one) == 0,
             "channel 2, the Great's own number, plays nothing from a device");

    // An installation asked once for its keyboards' channels after an
    // upgrade keeps that in the global file, and is not asked again.
    proc.setConsoleAsked();
    MP_CHECK(global.loadFileAsString().contains("consoleasked 1"), "the question asked is saved");
    {
      mp::MasterpieceProcessor fresh;
      fresh.loadGlobalDefaults();
      MP_CHECK(fresh.consoleAsked(), "and read back");
    }

    proc.clearDefaultConsole();
    MP_CHECK(proc.defaultConsole().empty() && proc.defaultConsoleDevices().empty(),
             "and the default can be cleared, devices too");

    for (const auto& f : {a, b, c}) {
      proc.settingsFileFor(f).deleteFile();
      proc.midiMapFileFor(f).deleteFile();
    }
    if (hadGlobal) global.replaceWithText(globalText);
    else global.deleteFile();
    dir.deleteRecursively();
  }
};
static DefaultConsoleTest g_defaultConsole;

// The default channels of Settings hold on every organ with no channels of its
// own, also after they change (D#1909). Opening an organ once wrote the
// channels of that day into its own file: from then on it kept them, and its
// manuals played other divisions than Settings said.
class FollowsDefaultChannelsTest final : public mp::test::Test {
public:
  FollowsDefaultChannelsTest() : Test("functional.midi.follows-default-channels", Category::Functional) {}
  void run() override {
    const juce::File dir =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-follows-default");
    dir.createDirectory();
    const juce::File a = DefaultConsoleTest::organ(dir, "FollowsA", 918273644);
    const juce::File b = DefaultConsoleTest::organ(dir, "FollowsB", 918273645);
    mp::MasterpieceProcessor proc;
    const juce::File global = proc.globalSettingsFile();
    const bool hadGlobal = global.existsAsFile();
    const juce::String globalText = hadGlobal ? global.loadFileAsString() : juce::String();
    for (const auto& f : {a, b}) {
      proc.settingsFileFor(f).deleteFile();
      proc.midiMapFileFor(f).deleteFile();
    }
    const auto console = [](mp::MasterpieceProcessor& p, int pedal, int manual) {
      p.setDefaultConsoleChannel(0, pedal);
      p.setDefaultConsoleChannel(1, manual);
    };
    const auto keyboardsIn = [&proc](const juce::File& f) {
      mp::MidiMap saved;
      saved.fromText(proc.midiMapFileFor(f).loadFileAsString().toStdString());
      return saved.keyboardBindings().size();
    };
    mp::MidiBinding stop;
    stop.source.kind = mp::MidiSourceKind::Note;
    stop.source.channel = 9;
    stop.source.number = 40;
    stop.targetKind = mp::MidiTargetKind::Switch;
    stop.targetId = 1101;

    proc.loadGlobalDefaults();
    console(proc, 5, 1);
    MP_CHECK(proc.loadOrgan(a, 0, true).ok, "the organ loads");
    proc.saveEverythingPending();
    MP_CHECK(keyboardsIn(a) == 0, "an organ opened once has no channels of its own in its file");
    // Anything of its own saved: a stop learned.
    proc.editMidiMap([&stop](mp::MidiMap& map) { map.bind(stop); });
    MP_CHECK(proc.saveMidiMap(), "a learned stop is saved");
    MP_CHECK(proc.midiMapFileFor(a).loadFileAsString().contains("1101"), "in the organ's file");
    MP_CHECK(keyboardsIn(a) == 0, "its channels are still those of Settings");

    // The default channels change while it is open: it follows at once.
    console(proc, 6, 3);
    MP_CHECK(proc.channelForKeyboard(1) == 6 && proc.channelForKeyboard(2) == 3, "the open organ takes the change");
    // And at the next start.
    {
      mp::MasterpieceProcessor next;
      next.loadGlobalDefaults();
      console(next, 7, 4);
      MP_CHECK(next.loadOrgan(a, 0, true).ok, "the organ loads again");
      MP_CHECK(next.channelForKeyboard(1) == 7 && next.channelForKeyboard(2) == 4,
               "with the channels of Settings, not those of the day it was first opened");
      MP_CHECK(next.keyboardsFollowDefault(), "it has none of its own");
      MP_CHECK(!next.midiMap().bindingsFor(mp::MidiTargetKind::Switch, 1101).empty(), "the learned stop is there");
      console(next, 6, 3);
    }

    // A channel chosen for this organ stays, whatever the default does.
    proc.setKeyboardForChannel(11, 2);
    MP_CHECK(!proc.keyboardsFollowDefault(), "the organ has channels of its own now");
    MP_CHECK(proc.saveMidiMap() && keyboardsIn(a) == 2, "and keeps them in its file");
    console(proc, 1, 2);
    MP_CHECK(proc.channelForKeyboard(1) == 6 && proc.channelForKeyboard(2) == 11, "a change of the default leaves them");
    MP_CHECK(proc.loadOrgan(b, 0, true).ok && proc.channelForKeyboard(2) == 2, "another organ follows the default");
    MP_CHECK(proc.loadOrgan(a, 0, true).ok && proc.channelForKeyboard(2) == 11, "the first one is as it was left");
    // Put back on the default by the player.
    proc.followDefaultChannels();
    MP_CHECK(proc.keyboardsFollowDefault() && proc.channelForKeyboard(1) == 1 && proc.channelForKeyboard(2) == 2,
             "and returns to the default when asked");
    MP_CHECK(proc.saveMidiMap() && keyboardsIn(a) == 0, "its file holds no channels again");

    // A file from before, with a copy of the channels that are still the default.
    proc.setKeyboardForChannel(11, 2);
    MP_CHECK(proc.saveMidiMap(), "the organ's own channels are saved");
    console(proc, 6, 11);
    MP_CHECK(proc.loadOrgan(a, 0, true).ok && proc.channelForKeyboard(1) == 1, "its pedal is not on the default");
    console(proc, 1, 11);
    MP_CHECK(proc.loadOrgan(a, 0, true).ok && proc.keyboardsFollowDefault(),
             "a copy that says what the default says is no choice of its own");

    // Clear all mappings on the organ's page: its channels go with the rest.
    proc.setKeyboardForChannel(12, 2);
    proc.clearOrganMidi();
    MP_CHECK(proc.keyboardsFollowDefault() && proc.channelForKeyboard(2) == 11,
             "the organ's mapping cleared, its keyboards are on the default channels");

    for (const auto& f : {a, b}) {
      proc.settingsFileFor(f).deleteFile();
      proc.midiMapFileFor(f).deleteFile();
    }
    if (hadGlobal) global.replaceWithText(globalText);
    else global.deleteFile();
    dir.deleteRecursively();
  }
};
static FollowsDefaultChannelsTest g_followsDefaultChannels;

// The no-DSP tick in Organ settings did nothing: the audio block copied a
// host parameter over the organ's switch on every block, so the tick was
// undone within one block and the next save wrote it as off. The switch is
// the organ's own -- it holds while playing, is saved with the organ and
// comes back with it -- and a host moving the parameter still moves it.
class NoDspSwitchHoldsTest final : public mp::test::Test {
public:
  NoDspSwitchHoldsTest()
    : Test("functional.settings.no-dsp-switch-holds", Category::Functional) {}
  void run() override {
    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                               .getChildFile("mp-no-dsp-switch");
    dir.createDirectory();
    const juce::File odf = DefaultConsoleTest::organ(dir, "NoDspSwitch", 918273661);
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer none;
    const auto block = [&] {
      buf.clear();
      proc.processBlock(buf, none);
    };
    const auto set = [&](bool on) {
      auto sw = proc.engineSwitch();
      sw.simpleWavOnly = on;
      proc.setEngineSwitch(sw);
    };

    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the organ loads");
    set(true);
    block();
    block();
    MP_CHECK(proc.engineSwitch().simpleWavOnly, "the tick holds through the audio block");

    MP_CHECK(proc.saveSettings(), "saved for this organ");
    set(false);
    block();
    MP_CHECK(!proc.engineSwitch().simpleWavOnly, "and it can be turned off again");
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the organ loads again");
    block();
    MP_CHECK(proc.engineSwitch().simpleWavOnly, "what was saved comes back with the organ");

    // A host's handle on the same switch: it follows the organ, and moving it
    // moves the organ's switch.
    auto* param = proc.apvts().getParameter("simpleWavOnly");
    MP_CHECK(param != nullptr && param->getValue() > 0.5f,
             "the host parameter shows what the organ's file set");
    if (param != nullptr) {
      param->setValueNotifyingHost(0.0f);
      block();
      MP_CHECK(!proc.engineSwitch().simpleWavOnly, "a host turning the parameter off turns DSP on");
      param->setValueNotifyingHost(1.0f);
      block();
      MP_CHECK(proc.engineSwitch().simpleWavOnly, "and turning it on turns DSP off");
    }

    proc.settingsFileFor(odf).deleteFile();
    proc.midiMapFileFor(odf).deleteFile();
    dir.deleteRecursively();
  }
};
static NoDspSwitchHoldsTest g_noDspSwitchHolds;

// Issue #44: a pedal left on its default channel 1 after the player mapped a
// manual to channel 1 lit its drawn keys whenever the manual was played --
// the sound went to the manual, the picture to both. A drawn keyboard lights,
// and sends its clicks, only on a channel that actually reaches it.
//
// Issue #45: learning a manual's range is two presses, and the prompt has to
// be able to tell which one it is waiting for.
class DrawnKeyChannelTest final : public mp::test::Test {
public:
  DrawnKeyChannelTest() : Test("functional.midi.drawn-key-channels", Category::Functional) {}
  void run() override {
    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                               .getChildFile("mp-drawn-key-channels");
    dir.createDirectory();
    const juce::File odf = DefaultConsoleTest::organ(dir, "DrawnKeys", 918273651);
    mp::MasterpieceProcessor proc;
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the organ loads");

    // Pedal is keyboard 1 (default channel 1), the Great keyboard 2 (2).
    MP_CHECK(proc.litChannelForKeyboard(1) == 1 && proc.litChannelForKeyboard(2) == 2,
             "unmapped, each keyboard lights on its own default channel");

    proc.setKeyboardForChannel(1, 2);
    MP_CHECK(proc.litChannelForKeyboard(2) == 1, "the Great now lights on channel 1");
    MP_CHECK(proc.litChannelForKeyboard(1) == 0,
             "and the pedal no longer does: channel 1 plays the Great only");
    MP_CHECK(proc.clickChannelForKeyboard(1) == 0,
             "nor can a click on the pedal play the Great by the same channel");

    proc.setKeyboardForChannel(5, 1);
    MP_CHECK(proc.litChannelForKeyboard(1) == 5 && proc.clickChannelForKeyboard(1) == 5,
             "once the pedal has a channel of its own, it lights and plays on it");

    proc.beginKeyboardLearn(2);
    MP_CHECK(!proc.keyboardLearnHasLowKey(), "a learn starts by asking for the lowest key");
    juce::AudioBuffer<float> audio(2, 64);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 36, 0.8f), 0);
    proc.prepareToPlay(48000.0, 64);
    proc.processBlock(audio, midi);
    MP_CHECK(proc.keyboardLearnHasLowKey(), "and after one press, for the highest");
    proc.cancelKeyboardLearn();
    MP_CHECK(!proc.keyboardLearnHasLowKey(), "and cancelling leaves nothing half-learned");
    proc.releaseResources();

    proc.settingsFileFor(odf).deleteFile();
    proc.midiMapFileFor(odf).deleteFile();
    dir.deleteRecursively();
  }
};
static DrawnKeyChannelTest g_drawnKeyChannels;

// Learn from a key fills the row the player selected, and keeps that row's
// velocity settings; the manual's other rows stay (#565). It used to replace
// every row with the learned one.
class KeyboardLearnRowTest final : public mp::test::Test {
public:
  KeyboardLearnRowTest() : Test("functional.midi.keyboard-learn-row", Category::Functional) {}
  void run() override {
    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                               .getChildFile("mp-keyboard-learn-row");
    dir.createDirectory();
    const juce::File odf = DefaultConsoleTest::organ(dir, "LearnRow", 918273652);
    mp::MasterpieceProcessor proc;
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the organ loads");
    proc.prepareToPlay(48000.0, 64);

    mp::MidiMap::KeyboardBinding first;
    first.keyboardId = 2;
    first.channel = 3;
    mp::MidiMap::KeyboardBinding second = first;
    second.channel = 4;
    second.lowVelocity = 10;
    second.debounceMs = 7;
    proc.midiMap().removeKeyboardBindingsFor(2);
    proc.midiMap().addKeyboardBinding(first);
    proc.midiMap().addKeyboardBinding(second);
    MP_CHECK(proc.midiMap().keyboardBindingAt(2, 1) != nullptr &&
                 proc.midiMap().keyboardBindingAt(2, 1)->channel == 4 &&
                 proc.midiMap().keyboardBindingAt(2, 2) == nullptr &&
                 proc.midiMap().keyboardBindingAt(2, -1) == nullptr,
             "the rows are counted among this manual's");

    auto press = [&](int channel, int note) {
      juce::AudioBuffer<float> audio(2, 64);
      juce::MidiBuffer midi;
      midi.addEvent(juce::MidiMessage::noteOn(channel, note, 0.8f), 0);
      proc.processBlock(audio, midi);
    };
    proc.beginKeyboardLearn(2, 1);
    press(9, 48);
    press(9, 72);
    // Taken on the audio thread, written into the map on the message thread.
    proc.serviceMidiRequests();
    MP_CHECK(proc.keyboardLearning() == 0, "two presses finish the learn");
    const auto* a = proc.midiMap().keyboardBindingAt(2, 0);
    const auto* b = proc.midiMap().keyboardBindingAt(2, 1);
    MP_CHECK(a != nullptr && a->channel == 3, "the first row stays");
    MP_CHECK(b != nullptr && b->channel == 9 && b->lowKey == 48 && b->highKey == 72,
             "the selected row takes the learned channel and keys");
    MP_CHECK(b != nullptr && b->lowVelocity == 10 && b->debounceMs == 7,
             "and keeps its velocity and debounce");

    proc.beginKeyboardLearn(2);
    press(5, 36);
    press(5, 60);
    proc.serviceMidiRequests();
    MP_CHECK(proc.midiMap().keyboardBindingAt(2, 0) != nullptr &&
                 proc.midiMap().keyboardBindingAt(2, 0)->channel == 5 &&
                 proc.midiMap().keyboardBindingAt(2, 1) == nullptr,
             "with no row selected, the learned row is the manual's only");
    proc.releaseResources();

    proc.settingsFileFor(odf).deleteFile();
    proc.midiMapFileFor(odf).deleteFile();
    dir.deleteRecursively();
  }
};
static KeyboardLearnRowTest g_keyboardLearnRow;
#endif

#ifdef MP_TEST_HAS_AUDIO
// The player's own pistons through the processor, as the window and a console
// piston reach them: Set held and a general pressed stores what is drawn, the
// cancel pushes it in, the general brings it back -- and all of it is still
// there after the organ is loaded again.
class PlayerPistonsProcessorTest final : public mp::test::Test {
public:
  PlayerPistonsProcessorTest()
      : Test("functional.control.player-pistons-saved", Category::Functional) {}

  struct Keep {
    juce::File file;
    bool existed = false;
    juce::String content;
    explicit Keep(juce::File f) : file(std::move(f)) {
      existed = file.existsAsFile();
      if (existed) content = file.loadFileAsString();
    }
    ~Keep() {
      if (existed) file.replaceWithText(content);
      else file.deleteFile();
    }
  };

  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    Keep keepSettings(proc.settingsFileFor(odf));
    Keep keepCombinations(proc.combinationFileFor(odf));
    keepCombinations.file.deleteFile();

    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
    const auto& pc = proc.playerCombinations();
    MP_CHECK(pc.divisions().size() == 1 && pc.divisions()[0].divisionId == 801,
             "its one division gets divisionals");

    proc.pressGeneral(1);
    MP_CHECK(!proc.stopEngaged(901), "a general never set does nothing");

    proc.setStopEngaged(901, true);
    proc.setCaptureMode(true);
    proc.pressGeneral(1);
    proc.pressDivisional(801, 2);
    proc.setCaptureMode(false);
    MP_CHECK(pc.generalSet(1) && pc.divisionalSet(801, 2), "Set and a piston store");

    proc.pressGeneralCancel();
    MP_CHECK(!proc.stopEngaged(901), "the general cancel pushes the stop in");
    proc.pressGeneral(1);
    MP_CHECK(proc.stopEngaged(901) && pc.litGeneral() == 1,
             "the general draws it again, and lights");
    proc.setStopEngaged(901, false);
    MP_CHECK(pc.litGeneral() == 0, "a stop moved by hand puts the light out");
    proc.pressDivisional(801, 2);
    MP_CHECK(proc.stopEngaged(901) && pc.litDivisional(801) == 2, "so does the divisional");

    MP_CHECK(proc.combinationsNeedSaving() && proc.saveCombinationsIfDirty(),
             "a capture is saved from the message thread");
    MP_CHECK(proc.combinationFileFor(odf).loadFileAsString().contains("player general 1 s901"),
             "into the organ's combination file, beside its own pistons");

    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads again");
    MP_CHECK(proc.playerCombinations().generalSet(1) &&
                 proc.playerCombinations().divisionalSet(801, 2),
             "and the pistons are still set");
    proc.pressGeneralCancel();
    proc.pressGeneral(1);
    MP_CHECK(proc.stopEngaged(901), "holding the same registration");
  }
};
static PlayerPistonsProcessorTest g_playerPistonsProcessor;

// A momentary Set (#276): the piston or step chosen last is where Set
// stores, whatever is drawn after choosing it -- an empty general included.
class MomentarySetTest final : public mp::test::Test {
public:
  MomentarySetTest() : Test("functional.control.momentary-set", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    PlayerPistonsProcessorTest::Keep keepSettings(proc.settingsFileFor(odf));
    PlayerPistonsProcessorTest::Keep keepCombinations(proc.combinationFileFor(odf));
    keepCombinations.file.deleteFile();
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
    const auto& pc = proc.playerCombinations();

    MP_CHECK(!proc.storeIntoTarget() && proc.storeTargetName().empty(),
             "with nothing chosen, Set stores nothing");
    proc.pressGeneral(3);
    MP_CHECK(proc.storeTargetName() == "General 3", "an empty general is chosen: " + proc.storeTargetName());
    proc.setStopEngaged(901, true);
    MP_CHECK(proc.storeIntoTarget() && pc.generalSet(3) && pc.litGeneral() == 3,
             "drawn after choosing, stored by Set, and lit");
    proc.pressGeneralCancel();
    proc.pressGeneral(3);
    MP_CHECK(proc.stopEngaged(901), "the general brings it back");

    // An empty sequencer does not step on (a recital never runs into empty
    // steps); a step is chosen by going to it.
    proc.stepperGoto(1);
    MP_CHECK(proc.storeTargetName() == "Step 1", "a step is chosen by going to it: " + proc.storeTargetName());
    proc.setStopEngaged(901, false);
    MP_CHECK(proc.storeIntoTarget() && pc.frameSet(1), "Set stores into the step");
    MP_CHECK(!proc.captureMode(), "and leaves capture as it was");
  }
};
static MomentarySetTest g_momentarySet;

// The sequencer's longer moves (#298): to the first frame and the last, and
// ten either way, held at the ends as stepping is.
class SequencerJumpsTest final : public mp::test::Test {
public:
  SequencerJumpsTest() : Test("functional.control.sequencer-jumps", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    PlayerPistonsProcessorTest::Keep keepGlobal(proc.globalSettingsFile());
    PlayerPistonsProcessorTest::Keep keepSettings(proc.settingsFileFor(odf));
    PlayerPistonsProcessorTest::Keep keepCombinations(proc.combinationFileFor(odf));
    keepCombinations.file.deleteFile();
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
    const auto& pc = proc.playerCombinations();
    // The Advanced view, where ten on is ten frames; in the Simple view and
    // with levels it only chooses a level (functional.control.sequencer-levels).
    proc.setSimpleMode(false, false);
    proc.setStepperLevels(false);

    MP_CHECK(!proc.stepperLast() && pc.frame() == 0, "an empty sequence has no last frame");
    MP_CHECK(proc.stepperJump(10) && pc.frame() == 10, "but its frames are there: ten on from none is 009 (#1245)");
    MP_CHECK(proc.stepperFirst() && pc.frame() == 1, "and first is 000");

    // Twenty-five frames, the stop drawn in the odd ones.
    proc.setCaptureMode(true);
    for (int f = 1; f <= 25; ++f) {
      proc.setStopEngaged(901, f % 2 == 1);
      proc.stepperGoto(f);
    }
    proc.setCaptureMode(false);
    MP_CHECK(pc.lastUsedFrame() == 25 && pc.frame() == 25, "twenty-five frames are stored");

    MP_CHECK(proc.stepperFirst() && pc.frame() == 1 && proc.stopEngaged(901),
             "first goes to frame 1 and recalls it");
    proc.pressGeneralCancel();
    MP_CHECK(!proc.stopEngaged(901) && proc.stepperFirst() && pc.frame() == 1 && proc.stopEngaged(901),
             "and recalls it again after a cancel");
    MP_CHECK(proc.stepperJump(10) && pc.frame() == 11, "ten on from 1 is 11");
    MP_CHECK(proc.stepperJump(10) && pc.frame() == 21, "and 21");
    MP_CHECK(proc.stepperJump(10) && pc.frame() == 31 && proc.stopEngaged(901),
             "ten on from 21 is 31, past the last frame set: empty, the stop stays drawn");
    proc.stepperGoto(25);
    MP_CHECK(proc.stepperJump(-10) && pc.frame() == 15, "ten back from 25 is 15");
    MP_CHECK(proc.stepperJump(-10) && pc.frame() == 5, "and 5");
    MP_CHECK(proc.stepperJump(-10) && pc.frame() == 1, "ten back from 5 stops at frame 1");
    MP_CHECK(proc.stepperLast() && pc.frame() == 25 && proc.stopEngaged(901),
             "last goes to the last frame that holds anything");
    proc.stepperGoto(2);
    MP_CHECK(!proc.stopEngaged(901), "an even frame pushes the stop in");

    // With Set on, a jump stores into the frame it lands on.
    proc.stepperLast();
    proc.setCaptureMode(true);
    MP_CHECK(proc.stepperJump(10) && pc.frame() == 35 && pc.lastUsedFrame() == 35, "with Set on, ten on from 25 stores 35");
    proc.setCaptureMode(false);

    // The new targets keep their names in a map file.
    for (auto kind : {mp::MidiTargetKind::StepperFirst, mp::MidiTargetKind::StepperLast,
                      mp::MidiTargetKind::StepperForward10, mp::MidiTargetKind::StepperBack10})
      MP_CHECK(mp::MidiMap::isConsoleTarget(kind), "a sequencer target is kept for every organ");
  }
};
static SequencerJumpsTest g_sequencerJumps;

// The digit buttons (#298), 0 to 9 as on GrandOrgue's setter: a frame of the
// ten shown, set or not (#1245).
class SequencerDigitsTest final : public mp::test::Test {
public:
  SequencerDigitsTest() : Test("functional.control.sequencer-digits", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    PlayerPistonsProcessorTest::Keep keepSettings(proc.settingsFileFor(odf));
    PlayerPistonsProcessorTest::Keep keepCombinations(proc.combinationFileFor(odf));
    keepCombinations.file.deleteFile();
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
    const auto& pc = proc.playerCombinations();

    MP_CHECK(proc.stepperDigit(3) && pc.frame() == 4, "an empty sequence: digit 3 goes to 003, empty");

    proc.setCaptureMode(true);
    for (int f = 1; f <= 25; ++f) proc.stepperGoto(f);
    proc.setCaptureMode(false);
    MP_CHECK(pc.lastUsedFrame() == 25, "twenty-five frames are stored, shown as 000 to 024");

    // As GrandOrgue's setter: frames shown from 000, a digit picks one of the
    // ten the current frame is among.
    MP_CHECK(proc.stepperGoto(1) && proc.stepperDigit(4) && pc.frame() == 5, "on 000, digit 4 goes to 004");
    MP_CHECK(proc.stepperDigit(0) && pc.frame() == 1, "digit 0 goes to 000");
    MP_CHECK(proc.stepperDigit(0) && pc.frame() == 1, "a digit for the frame already shown fires it again");
    MP_CHECK(proc.stepperGoto(15) && proc.stepperDigit(7) && pc.frame() == 18, "on 014, digit 7 goes to 017");
    MP_CHECK(proc.stepperGoto(21) && proc.stepperDigit(9) && pc.frame() == 30 && pc.lastUsedFrame() == 25,
             "on 020, digit 9 goes to 029, past the last frame set, storing nothing");
    proc.setCaptureMode(true);
    MP_CHECK(proc.stepperDigit(9) && pc.frame() == 30 && pc.lastUsedFrame() == 30,
             "with Set on, it stores there, and the sequence grows");
    proc.setCaptureMode(false);
    MP_CHECK(!proc.stepperDigit(10) && !proc.stepperDigit(-1), "only 0 to 9 are digits");
  }
};
static SequencerDigitsTest g_sequencerDigits;

// Levels of generals (#1246): the frames read eight at a time. The digits
// pick a general of the level, the level buttons move eight, and the global
// file keeps the choice.
class SequencerLevelsTest final : public mp::test::Test {
public:
  SequencerLevelsTest() : Test("functional.control.sequencer-levels", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    PlayerPistonsProcessorTest::Keep keepGlobal(proc.globalSettingsFile());
    PlayerPistonsProcessorTest::Keep keepSettings(proc.settingsFileFor(odf));
    PlayerPistonsProcessorTest::Keep keepCombinations(proc.combinationFileFor(odf));
    keepCombinations.file.deleteFile();
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
    const auto& pc = proc.playerCombinations();

    MP_CHECK(proc.levelStep() == 10, "the sequencer reads ten frames to a level");
    // An empty general clears the stops here, so its recall shows (#1692).
    proc.setEmptyCombinationsClear(true);
    proc.setStepperLevels(true);
    proc.setLevelSize(8);
    MP_CHECK(proc.levelStep() == 8, "levels of eight generals");
    MP_CHECK(proc.stepperDigit(7) && pc.frame() == 8, "the eighth general of level 1 is frame 8");
    MP_CHECK(!proc.stepperDigit(8), "a level of eight has no ninth general");
    // A level button chooses the level and moves no stop (#1655), Set on or
    // off; the general pressed next recalls.
    proc.setStopEngaged(901, true);
    const int usedBefore = pc.lastUsedFrame();
    proc.setCaptureMode(true);
    MP_CHECK(proc.stepperJump(10) && pc.lastUsedFrame() == usedBefore, "with Set on, a level stores nothing");
    proc.setCaptureMode(false);
    MP_CHECK(proc.stopEngaged(901) && proc.lcdState().combination == "L2 -",
             "level 2 chosen, the stop still drawn: " + proc.lcdState().combination);
    MP_CHECK(!pc.frameRecalled(), "no general of it recalled");
    MP_CHECK(proc.stepperNext() && pc.frame() == 9 && proc.lcdState().combination == "L2 G1" && !proc.stopEngaged(901),
             "a step on recalls the level's first general");
    MP_CHECK(pc.frameRecalled(), "and is at it");
    MP_CHECK(proc.stepperDigit(7) && pc.frame() == 16, "general 8 of level 2");
    // The console's displays show the place as the main window does (#1246).
    MP_CHECK(proc.lcdState().combination == "L2 G8",
             "an LCD line shows the level and the general, short: " + proc.lcdState().combination);
    // One line each: the level on one, the general on the other.
    MP_CHECK(proc.lcdState().combinationLevel == "L2" && proc.lcdState().combinationGeneral == "G8",
             "the level and the general apart, for a line each");
    // Written out on a line of their own (#1656).
    MP_CHECK(mp::LcdPanels::renderLine({mp::LcdField::Level, ""}, proc.lcdState(), 16) == "Level 2         " &&
                 mp::LcdPanels::renderLine({mp::LcdField::General, ""}, proc.lcdState(), 16) == "General 8       ",
             "an LCD panel line for the level and one for the general");
    MP_CHECK(mp::LcdPanels::renderLine({mp::LcdField::Level, "Combination "}, proc.lcdState(), 16) ==
                 "Combination L2  ",
             "short again behind a label that leaves no room");
    MP_CHECK(proc.stepperDigit(0) && pc.frame() == 9, "its first general is frame 9");
    // A divisional leaves the general's place on the displays (#1655).
    MP_CHECK(proc.stepperJump(10) && pc.frame() == 17, "level 3");
    MP_CHECK(proc.stepperDigit(2) && proc.lcdState().combination == "L3 G3", "its third general");
    proc.pressDivisional(pc.divisions()[0].divisionId, 4);
    MP_CHECK(proc.lcdState().combination == "L3 G3" && proc.lcdState().combinationGeneral == "G3",
             "a divisional leaves the general shown: " + proc.lcdState().combination);
    MP_CHECK(proc.stepperDigit(1) && proc.lcdState().combination == "L3 G2",
             "a general brings the general's text back: " + proc.lcdState().combination);
    MP_CHECK(proc.stepperJump(-10) && proc.stepperJump(-10) && pc.frame() == 1, "back to level 1");
    MP_CHECK(proc.stepperJump(-10) == false, "the first level has none before it");
    MP_CHECK(proc.stepperFirst() && pc.frameRecalled() && proc.lcdState().combination == "L1 G1",
             "First recalls its first general");
    MP_CHECK(proc.stepperFirst() && pc.frame() == 1 && proc.lcdState().combination == "L1 G1", "and again there");
    proc.setLevelSize(40);
    MP_CHECK(proc.levelSize() == mp::MasterpieceProcessor::kMaxLevelSize, "at most ten generals to a level");

    proc.setLevelSize(6);
    MP_CHECK(proc.saveGlobalDefaults(), "the global file is written");
    mp::MasterpieceProcessor next;
    next.loadGlobalDefaults();
    MP_CHECK(next.stepperLevels() && next.levelSize() == 6, "levels of six come back");
  }
};
static SequencerLevelsTest g_sequencerLevels;

// The console's LCD panels (#1656): the place written out, notices over every
// panel while the organ loads or a quit button is held, the backlight colour,
// and blank text as the program's last message.
class LcdNoticesTest final : public mp::test::Test {
public:
  LcdNoticesTest() : Test("functional.midi.lcd-notices", Category::Functional) {}
  static std::string text(const mp::SysexMessage& m) {
    // The Hauptwerk message: F0 7D 01 id id colour <32> F7.
    return m.size() == 39 ? std::string(m.begin() + 6, m.end() - 1) : std::string();
  }
  void run() override {
    MP_CHECK(mp::LcdPanels::longPlace("L3") == "Level 3" && mp::LcdPanels::longPlace("G12") == "General 12" &&
                 mp::LcdPanels::longPlace("D4") == "Divisional 4" && mp::LcdPanels::longPlace("Frame 012") == "Frame 012" &&
                 mp::LcdPanels::longPlace("-") == "-",
             "the place written out, anything else as it is");

    mp::LcdPanels lcd;
    mp::LcdPanel panel;
    panel.hardwareId = 2;
    panel.lineWidth = 16;
    panel.colour = 3;
    panel.lines = {{mp::LcdField::OrganName, ""}, {mp::LcdField::Temperament, ""}};
    lcd.addPanel(panel);
    mp::LcdState st;
    st.organName = "Friesach";
    st.temperament = "Werckmeister III";
    auto out = lcd.update(st);
    MP_CHECK(out.size() == 1 && out[0][5] == 3, "the colour byte goes out as set");
    MP_CHECK(out.size() == 1 && text(out[0]) == "Friesach        Werckmeister III", "the panel's own lines");
    st.notice = "Loading 45%";
    st.noticeDetail = "Sherborne";
    out = lcd.update(st);
    MP_CHECK(out.size() == 1 && text(out[0]) == "Loading 45%     Sherborne       ",
             "a notice takes the panel over: " + (out.empty() ? std::string() : text(out[0])));
    MP_CHECK(lcd.update(st).empty(), "a steady notice sends nothing more");
    st.notice.clear();
    out = lcd.update(st);
    MP_CHECK(out.size() == 1 && text(out[0]) == "Friesach        Werckmeister III", "the panel comes back after it");
    out = lcd.blankAll();
    MP_CHECK(out.size() == 1 && text(out[0]) == std::string(32, ' '), "blank text for the way out");

    // The processor: the colour is kept, and the way out blanks the panels.
    mp::MasterpieceProcessor proc;
    PlayerPistonsProcessorTest::Keep keepGlobal(proc.globalSettingsFile());
    auto setup = proc.lcdSetup();
    setup.on = true;
    setup.colour = 4;
    proc.setLcdSetup(setup);
    const auto& lit = proc.lcdPanels().panels();
    MP_CHECK(!lit.empty() && std::all_of(lit.begin(), lit.end(), [](const auto& p) { return p.colour == 4; }),
             "every panel lights yellow");
    std::vector<std::vector<uint8_t>> sent;
    proc.outgoingProbe = [&sent](const juce::MidiBuffer& b) {
      for (const auto m : b) sent.emplace_back(m.data, m.data + m.numBytes);
    };
    proc.clearLcdPanels();
    proc.outgoingProbe = nullptr;
    MP_CHECK(sent.size() == lit.size() &&
                 std::all_of(sent.begin(), sent.end(),
                             [&](const auto& m) { return text(m) == std::string(32, ' ') && m[5] == 4; }),
             "the last messages blank every panel");
    MP_CHECK(proc.saveGlobalDefaults(), "the global file is written");
    mp::MasterpieceProcessor next;
    next.loadGlobalDefaults();
    MP_CHECK(next.lcdSetup().colour == 4 && next.lcdSetup().on, "the colour comes back");
    MP_CHECK(next.lcdState().notice.empty(), "no notice on an idle program");
  }
};
static LcdNoticesTest g_lcdNotices;

// A frame is stored into after Insert (a player's report): with Set on, the
// digit of the frame shown stores into it, and so does the top bar's Set. The
// digits are learnable, as the other stepper buttons are.
class SequencerFrameStoreTest final : public mp::test::Test {
public:
  SequencerFrameStoreTest() : Test("functional.control.sequencer-frame-store", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    PlayerPistonsProcessorTest::Keep keepSettings(proc.settingsFileFor(odf));
    PlayerPistonsProcessorTest::Keep keepCombinations(proc.combinationFileFor(odf));
    keepCombinations.file.deleteFile();
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
    const auto& pc = proc.playerCombinations();

    MP_CHECK(!proc.stepperInsertFrame(), "with no frame shown there is nothing to copy");
    proc.setStopEngaged(901, true);
    proc.setCaptureMode(true);
    MP_CHECK(proc.stepperDigit(0) && pc.frame() == 1 && pc.frameSet(1), "with Set on, digit 0 stores frame 000");
    MP_CHECK(proc.stepperDigit(0) && pc.frame() == 1, "and stores into the frame shown again");
    proc.setCaptureMode(false);
    // General Cancel, then the digit of the frame shown (#692): the frame
    // comes back, as on GrandOrgue's setter and as any piston pressed again.
    proc.pressGeneralCancel();
    MP_CHECK(!proc.stopEngaged(901), "General Cancel pushes the stop in");
    MP_CHECK(proc.stepperDigit(0) && pc.frame() == 1 && proc.stopEngaged(901),
             "with Set off, the digit of the frame shown recalls it after General Cancel");

    // Insert copies the frame shown into a new one after it, as GrandOrgue does.
    MP_CHECK(proc.stepperInsertFrame() && pc.frame() == 1 && pc.lastUsedFrame() == 2,
             "Insert copies 000 into a new 001 and stays on 000");
    proc.setStopEngaged(901, false);
    MP_CHECK(proc.stepperDigit(1) && pc.frame() == 2 && proc.stopEngaged(901), "001 recalls the copy");
    proc.setStopEngaged(901, false);
    proc.setCaptureMode(true);
    MP_CHECK(proc.stepperDigit(1), "with Set on, digit 1 stores into the copy shown");
    proc.setCaptureMode(false);
    MP_CHECK(proc.stepperDigit(0) && proc.stopEngaged(901), "000 still draws the stop");
    MP_CHECK(proc.stepperDigit(1) && !proc.stopEngaged(901), "001 holds what was drawn when it was stored");

    // The top bar's Set stores into the frame shown after Insert and after Delete.
    MP_CHECK(proc.stepperInsertFrame() && pc.frame() == 2 && pc.lastUsedFrame() == 3, "Insert on 001");
    proc.setStopEngaged(901, true);
    MP_CHECK(proc.storeIntoTarget() && pc.frame() == 2, "Set stores into 001");
    MP_CHECK(proc.stepperDigit(2) && !proc.stopEngaged(901), "002 is the copy made before it");
    MP_CHECK(proc.stepperDigit(1) && proc.stopEngaged(901), "001 holds the stop now");
    MP_CHECK(proc.stepperDeleteFrame() && pc.frame() == 2 && pc.lastUsedFrame() == 2, "Delete takes 001 out");
    MP_CHECK(proc.storeIntoTarget() && pc.lastUsedFrame() == 2, "Set after Delete stores into the frame shown");

    // A digit learned for a note on the console.
    MP_CHECK(mp::MidiMap::isConsoleTarget(mp::MidiTargetKind::StepperDigit), "a digit is kept for every organ");
    proc.stepperDigit(0);
    mp::MidiBinding b;
    b.source.kind = mp::MidiSourceKind::Note;
    b.source.channel = 1;
    b.source.number = 62;
    b.targetKind = mp::MidiTargetKind::StepperDigit;
    b.targetId = 1;
    proc.midiMap().bind(b);
    juce::AudioBuffer<float> buf(2, 256);
    const auto send = [&](const juce::MidiMessage& msg) {
      juce::MidiBuffer m;
      m.addEvent(msg, 0);
      buf.clear();
      proc.processBlock(buf, m);
    };
    send(juce::MidiMessage::noteOn(1, 62, (juce::uint8)100));
    MP_CHECK(pc.frame() == 2, "the note learned for digit 1 goes to 001, now " + std::to_string(pc.frame()));
    send(juce::MidiMessage::noteOff(1, 62));
    MP_CHECK(pc.frame() == 2, "and its release goes nowhere");

    // The digit keeps its word and its number in a map file.
    mp::MidiMap copy;
    MP_CHECK(copy.fromText(proc.midiMap().toText()), "the map reads back");
    MP_CHECK(copy.bindingsFor(mp::MidiTargetKind::StepperDigit, 1).size() == 1, "with the digit 1 learned");
    proc.midiMap().unbindTarget(mp::MidiTargetKind::StepperDigit, 1);
  }
};
static SequencerFrameStoreTest g_sequencerFrameStore;

// The noise filter for learning: a failing pedalboard's stray notes of a few
// milliseconds were learned in place of the key the player pressed. With the
// filter on, a key counts once held a quarter second; a controller has no
// length and is taken at once; with it off, the first press is taken as
// before.
class LearnNoiseFilterTest final : public mp::test::Test {
public:
  LearnNoiseFilterTest() : Test("functional.midi.learn-noise-filter", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    PlayerPistonsProcessorTest::Keep keepSettings(proc.settingsFileFor(odf));
    PlayerPistonsProcessorTest::Keep keepGlobal(proc.globalSettingsFile());
    // The block size as a host reports it: the MIDI clock counts in blocks.
    proc.setRateAndBufferSizeDetails(48000.0, 256);
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
    juce::AudioBuffer<float> buf(2, 256);
    // 256 frames at 48 kHz: a block is 5.3 ms, a quarter second 47 blocks.
    auto blocks = [&](int n) {
      for (int i = 0; i < n; ++i) {
        juce::MidiBuffer none;
        buf.clear();
        proc.processBlock(buf, none);
      }
    };
    mp::MidiSource heard;
    int value = 0;

    proc.setLearnNoiseFilter(true);
    proc.beginMidiListen();
    proc.pushMidi(3, juce::MidiMessage::noteOn(1, 60, 0.8f));
    blocks(1);
    proc.pushMidi(3, juce::MidiMessage::noteOff(1, 60));
    blocks(60);
    MP_CHECK(!proc.takeHeardMidi(heard, value) && proc.midiListening(), "a note of a few milliseconds is not learned");

    proc.pushMidi(3, juce::MidiMessage::noteOn(1, 62, 0.8f));
    blocks(30);
    MP_CHECK(!proc.takeHeardMidi(heard, value), "a key held less than a quarter second is not learned yet");
    blocks(30);
    MP_CHECK(proc.takeHeardMidi(heard, value) && heard.kind == mp::MidiSourceKind::Note && heard.number == 62 &&
                 heard.deviceId == 3,
             "a key held a quarter second is");
    proc.pushMidi(3, juce::MidiMessage::noteOff(1, 62));
    blocks(1);

    proc.beginMidiListen();
    proc.pushMidi(3, juce::MidiMessage::controllerEvent(1, 7, 100));
    blocks(1);
    MP_CHECK(proc.takeHeardMidi(heard, value) && heard.kind == mp::MidiSourceKind::ControlChange && heard.number == 7,
             "a controller is learned at once");

    proc.setLearnNoiseFilter(false);
    proc.beginMidiListen();
    proc.pushMidi(3, juce::MidiMessage::noteOn(1, 64, 0.8f));
    proc.pushMidi(3, juce::MidiMessage::noteOff(1, 64));
    blocks(1);
    MP_CHECK(proc.takeHeardMidi(heard, value) && heard.number == 64, "filter off: the first press, however short");
  }
};
static LearnNoiseFilterTest g_learnNoiseFilter;

// Listen in the MIDI window (#565): a controller at 0 is a message, the one a
// console sends for off; a Bank Select ahead of a program change is passed
// over for the program change. A note let go is still no press.
class MidiListenValuesTest final : public mp::test::Test {
public:
  MidiListenValuesTest() : Test("functional.midi.listen-zero-and-bank", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    PlayerPistonsProcessorTest::Keep keepSettings(proc.settingsFileFor(odf));
    PlayerPistonsProcessorTest::Keep keepGlobal(proc.globalSettingsFile());
    proc.setRateAndBufferSizeDetails(48000.0, 256);
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
    proc.setLearnNoiseFilter(false);
    juce::AudioBuffer<float> buf(2, 256);
    auto block = [&] {
      juce::MidiBuffer none;
      buf.clear();
      proc.processBlock(buf, none);
    };
    mp::MidiSource heard;
    int value = 0;

    proc.beginMidiListen();
    proc.pushMidi(1, juce::MidiMessage::controllerEvent(1, 20, 0));
    block();
    MP_CHECK(proc.takeHeardMidi(heard, value) && heard.kind == mp::MidiSourceKind::ControlChange &&
                 heard.number == 20 && value == 0,
             "a controller at 0 is heard");

    proc.beginMidiListen();
    proc.pushMidi(1, juce::MidiMessage::controllerEvent(1, 0, 1));
    proc.pushMidi(1, juce::MidiMessage::controllerEvent(1, 32, 0));
    proc.pushMidi(1, juce::MidiMessage::programChange(1, 5));
    block();
    // Heard with its bank (#1012): bank 1:0, program 5.
    MP_CHECK(proc.takeHeardMidi(heard, value) && heard.kind == mp::MidiSourceKind::ProgramChange &&
                 heard.number == mp::bankedProgram(1, 0, 5),
             "the program change is heard with its bank, past the Bank Select ahead of it, got " +
                 std::to_string(heard.number));

    proc.beginMidiListen();
    proc.pushMidi(1, juce::MidiMessage::noteOff(1, 60));
    block();
    MP_CHECK(!proc.takeHeardMidi(heard, value) && proc.midiListening(), "a note let go is not heard");
    proc.cancelMidiListen();
  }
};
static MidiListenValuesTest g_midiListenValues;

// RPN and NRPN received (#921): a console that chooses a parameter with
// controllers 99/98 and sends its data with controller 6 works a stop by that
// parameter, Listen takes the parameter, and the binding is saved.
class MidiParameterReceiveTest final : public mp::test::Test {
public:
  MidiParameterReceiveTest() : Test("functional.midi.rpn-nrpn-received", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    PlayerPistonsProcessorTest::Keep keepSettings(proc.settingsFileFor(odf));
    PlayerPistonsProcessorTest::Keep keepGlobal(proc.globalSettingsFile());
    proc.setRateAndBufferSizeDetails(48000.0, 256);
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
    proc.setLearnNoiseFilter(false);
    juce::AudioBuffer<float> buf(2, 256);
    auto nrpn = [&](int channel, int parameter, int data) {
      juce::MidiBuffer m;
      m.addEvent(juce::MidiMessage::controllerEvent(channel, 99, parameter >> 7), 0);
      m.addEvent(juce::MidiMessage::controllerEvent(channel, 98, parameter & 127), 1);
      m.addEvent(juce::MidiMessage::controllerEvent(channel, 6, data), 2);
      buf.clear();
      proc.processBlock(buf, m);
    };

    mp::MidiBinding tab;
    tab.source.kind = mp::MidiSourceKind::Nrpn;
    tab.source.channel = 4;
    tab.source.number = 1000;
    tab.targetKind = mp::MidiTargetKind::Switch;
    tab.targetId = 1101;
    tab.trigger = mp::MidiTrigger::Momentary;
    proc.midiMap().bind(tab);
    MP_CHECK(!proc.switchEngaged(1101), "the stop starts in");
    nrpn(4, 1000, 127);
    MP_CHECK(proc.switchEngaged(1101), "NRPN 1000 at 127 draws it");
    nrpn(4, 1000, 0);
    MP_CHECK(!proc.switchEngaged(1101), "and at 0 retires it");
    nrpn(4, 1001, 127);
    MP_CHECK(!proc.switchEngaged(1101), "another parameter leaves it");
    nrpn(5, 1000, 127);
    MP_CHECK(!proc.switchEngaged(1101), "so does the same parameter on another channel");

    mp::MidiSource heard;
    int value = 0;
    proc.beginMidiListen();
    nrpn(2, 300, 90);
    MP_CHECK(proc.takeHeardMidi(heard, value) && heard.kind == mp::MidiSourceKind::Nrpn && heard.number == 300 &&
                 heard.channel == 2 && value == 90,
             "Listen takes the parameter, past the controllers that choose it");

    // An RPN moves a shoe across its values, and both are saved.
    mp::MidiMap map;
    mp::MidiBinding shoe;
    shoe.source.kind = mp::MidiSourceKind::Rpn;
    shoe.source.channel = 1;
    shoe.source.number = 5;
    shoe.targetKind = mp::MidiTargetKind::ContinuousControl;
    shoe.targetId = 998;
    map.bind(shoe);
    map.bind(tab);
    mp::MidiMap reread;
    MP_CHECK(reread.fromText(map.toText()), "the map reads back");
    MP_CHECK(reread.actionFor(shoe.source, 64).value == 64 && reread.actionFor(tab.source, 127).engage,
             "with the RPN shoe and the NRPN tab");
    mp::MidiSource cc = shoe.source;
    cc.kind = mp::MidiSourceKind::ControlChange;
    MP_CHECK(!reread.actionFor(cc, 64).valid(), "controller 5 is a controller of its own");
  }
};
static MidiParameterReceiveTest g_midiParameterReceive;

// Virtual LCD panels (#1649): the window reads the Hauptwerk LCD messages
// Masterpiece sends, with no console wired.
class VirtualDisplaysTest final : public mp::test::Test {
public:
  VirtualDisplaysTest() : Test("functional.midi.virtual-displays", Category::Functional) {}
  void run() override {
    auto lcd = [](int id, int colour, const std::string& text, std::vector<uint8_t> prefix = {0x7D}) {
      std::vector<uint8_t> m{0xF0};
      m.insert(m.end(), prefix.begin(), prefix.end());
      m.insert(m.end(), {0x01, static_cast<uint8_t>(id & 127), static_cast<uint8_t>(id >> 7), static_cast<uint8_t>(colour)});
      std::string t = text;
      t.resize(32, ' ');
      for (char c : t) m.push_back(static_cast<uint8_t>(c));
      m.push_back(0xF7);
      return m;
    };
    mp::MasterpieceProcessor::DisplayLine line;
    auto m = lcd(300, 3, "Organ name      L3 G2");
    MP_CHECK(mp::MasterpieceProcessor::readLcdMessage(m.data(), static_cast<int>(m.size()), line), "an LCD message reads");
    MP_CHECK(line.id == 300 && line.colour == 3 && line.text.substr(16, 5) == "L3 G2", "its id, colour and text");
    auto other = lcd(5, 1, "x", {0x00, 0x21, 0x09});
    MP_CHECK(mp::MasterpieceProcessor::readLcdMessage(other.data(), static_cast<int>(other.size()), line) && line.id == 5,
             "a longer prefix reads");
    std::vector<uint8_t> note{0x90, 60, 100};
    MP_CHECK(!mp::MasterpieceProcessor::readLcdMessage(note.data(), 3, line), "a note is no display message");
    auto bad = m;
    bad[bad.size() - 37] = 0x02;
    MP_CHECK(!mp::MasterpieceProcessor::readLcdMessage(bad.data(), static_cast<int>(bad.size()), line),
             "another message of the same length is no LCD message");
    const auto [top, bottom] = mp::ui::VirtualDisplaysPanel::lines("Organ name      L3 G2");
    MP_CHECK(top.trimEnd() == "Organ name" && bottom.trimEnd() == "L3 G2", "two lines of 16");

    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    PlayerPistonsProcessorTest::Keep keepSettings(proc.settingsFileFor(odf));
    PlayerPistonsProcessorTest::Keep keepGlobal(proc.globalSettingsFile());
    proc.setRateAndBufferSizeDetails(48000.0, 256);
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer none;
    auto block = [&] {
      buf.clear();
      none.clear();
      proc.processBlock(buf, none);
    };
    proc.sendSysexOut(m);
    block();
    MP_CHECK(proc.takeDisplayLines().empty(), "with the window closed nothing is caught");
    proc.setVirtualDisplays(true);
    block();
    proc.takeDisplayLines();
    proc.sendSysexOut(m);
    block();
    const auto caught = proc.takeDisplayLines();
    MP_CHECK(caught.size() == 1 && caught[0].id == 300 && caught[0].colour == 3,
             "with no output the window gets the message, got " + std::to_string(caught.size()));
    MP_CHECK(proc.takeDisplayLines().empty(), "each message once");
    proc.setVirtualDisplays(false);

    proc.setVirtualPanels({300, 2, 99999});
    MP_CHECK(proc.saveSettings(), "saved");
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "loads again");
    const std::vector<int> want{300, 2, 16383};
    MP_CHECK(proc.virtualPanels() == want, "the panels come back with the organ");
  }
};
static VirtualDisplaysTest g_virtualDisplays;

// Device profiles (#1652): the file form, the built-in grids, and a pad
// assigned to a stop as a receive binding plus a lamp send.
class DeviceProfileTest final : public mp::test::Test {
public:
  DeviceProfileTest() : Test("functional.midi.device-profiles", Category::Functional) {}
  void run() override {
    const auto& built = mp::DeviceProfile::builtIn();
    MP_CHECK(built.size() == 1 && built[0].padAt(7, 0)->number == 0, "APC mini, note 0 bottom left");
    MP_CHECK(mp::DeviceProfile::forPort(built, "APC MINI") == 0, "port names match in any case");

    // The device files that come with the program (D#1653).
    const auto all = mp::MasterpieceProcessor::standardDeviceProfiles();
    MP_CHECK(all.size() == 11, "eight Launchpads, two APC minis and a nanoKEY2, each once");
    auto named = [&](const std::string& n) -> const mp::DeviceProfile* {
      for (const auto& d : all)
        if (d.name == n) return &d;
      return nullptr;
    };
    for (const auto& d : all)
      MP_CHECK(d.pads.size() >= (d.ownDevice ? 25u : 64u), "every device file has its pads: " + d.name);
    const int lp = mp::DeviceProfile::forPort(all, "MIDIIN2 (LPMiniMK3 MIDI) Launchpad Mini MK3 LPMiniMK3 MIDI");
    MP_CHECK(lp >= 0 && all[static_cast<size_t>(lp)].name == "Launchpad Mini MK3",
             "the longest matching piece names the model");
    MP_CHECK(mp::DeviceProfile::forPort(all, "Roland A-49") == -1, "a keyboard matches none");
    const auto* mini = named("Launchpad Mini MK3");
    MP_CHECK(mini != nullptr && mini->padAt(1, 0)->number == 81 && mini->padAt(8, 0)->number == 11 && mini->padAt(8, 7)->number == 18,
             "programmer layout, 81 top left under the round top row");
    MP_CHECK(mini->padAt(0, 0)->shape == mp::PadShape::Round && mini->padAt(0, 8)->shape == mp::PadShape::Logo,
             "round top buttons and the logo");
    MP_CHECK(!mini->init.empty() && mini->init.front() == 0xF0 && !mini->release.empty(),
             "programmer mode by system exclusive, and back");
    MP_CHECK(mini->palette.size() == 128 && mini->paletteColour(5) == 0xff0a00, "the 128 colours, 5 red");
    MP_CHECK(mini->faders.size() == 8 && mini->faders[0].number == 21 && mini->faders[0].channel == 5,
             "eight faders, controller 21 up, channel 5");
    const auto* mk1 = named("Launchpad");
    MP_CHECK(mk1 != nullptr && mk1->palette.size() == 128 && mk1->faders.empty(), "the first Launchpad: red and green");
    const auto* apc = named("APC mini");
    MP_CHECK(apc != nullptr && apc->faders.size() == 9 && apc->faders[8].row == 9 && apc->faders[8].number == 56 &&
                 apc->faders[0].shape == mp::ControlShape::Fader,
             "the APC mini file, nine linear faders under the pads, in place of the built-in profile");
    const auto* apc2 = named("APC mini mk2");
    MP_CHECK(apc2 != nullptr && mp::DeviceProfile::forPort(all, "APC mini mk2 Control") ==
                                    static_cast<int>(apc2 - all.data()) &&
                 apc2->padAt(0, 0)->number == 56 && apc2->padAt(0, 0)->lampChannelOr() == 7 &&
                 apc2->padAt(8, 0)->lampChannelOr() == 1 && !apc2->faders[0].feedback,
             "APC mini mk2: pads lit on channel 7, buttons on their own, faders without lights");
    mp::MidiMap am;
    apc2->assign(am, *apc2->padAt(0, 0), 77, "APC mini mk2 Control", 5);
    MP_CHECK(am.sendsFor(mp::MidiTargetKind::Switch, 77)[0].channel == 7 && apc2->switchOf(am, *apc2->padAt(0, 0)) == 77,
             "its pad answers on its own channel and lights on channel 7");
    apc2->assignFader(am, apc2->faders[0], 900, "APC mini mk2 Control");
    MP_CHECK(am.sendsFor(mp::MidiTargetKind::ContinuousControl, 900).empty(), "nothing goes back to a plain fader");
    MP_CHECK(mini->faders[0].row == 1 && mini->faders[0].length == 8 && named("Launchpad Pro MK3")->faders[0].column == 1,
             "pad-grid faders run down the columns of square pads");

    // A small keyboard (D#1726): 25 keys in two rows, no lamps, its keys
    // working stops only from itself.
    const auto* nano = named("nanoKEY2");
    MP_CHECK(nano != nullptr && nano->ownDevice && !nano->lights && nano->pads.size() == 25 && nano->rows == 2 &&
                 nano->cols == 15,
             "nanoKEY2: a keyboard of 25 keys without lamps");
    MP_CHECK(nano->padAt(1, 0)->number == 48 && nano->padAt(1, 0)->shape == mp::PadShape::WhiteKey &&
                 nano->padAt(1, 14)->number == 72 && nano->padAt(0, 0)->number == 49 &&
                 nano->padAt(0, 0)->shape == mp::PadShape::BlackKey && nano->padAt(0, 2) == nullptr &&
                 nano->padAt(0, 12)->number == 70,
             "white keys below from C 48 to C 72, black keys above between them");
    MP_CHECK(mp::DeviceProfile::forPort(all, "nanoKEY2") == static_cast<int>(nano - all.data()) &&
                 mp::DeviceProfile::forPort(all, "nanoKEY2 nanoKEY2 _ CTRL") == static_cast<int>(nano - all.data()),
             "the nanoKEY2 by its port, on Windows and Linux");
    mp::DeviceProfile keys = *nano;
    keys.bindTo(3);
    mp::MidiMap km;
    const mp::DevicePad& c4 = *keys.padFor(mp::MidiSourceKind::Note, 1, 60);
    keys.assign(km, c4, 1401, "nanoKEY2");
    MP_CHECK(keys.switchOf(km, c4) == 1401 && km.sends().empty(), "a key works the stop and lights nothing");
    MP_CHECK(km.actionFor({mp::MidiSourceKind::Note, 1, 60, 3}, 100).targetId == 1401,
             "the key's note from the nanoKEY2 reaches the stop");
    MP_CHECK(!km.actionFor({mp::MidiSourceKind::Note, 1, 60, 4}, 100).valid() &&
                 !km.actionFor({mp::MidiSourceKind::Note, 1, 60, 0}, 100).valid(),
             "the same note from a manual plays on");
    MP_CHECK(!keys.addLamp(km, c4, 1401, "nanoKEY2") && km.sends().empty(), "a learned key gets no lamp");
    keys.clear(km, c4);
    MP_CHECK(km.bindings().empty(), "a cleared key is free");
    const auto keyPlan = keys.autoLayout({{1, 2}, {3}});
    MP_CHECK(keyPlan.size() == 3 && keys.pads[keyPlan[0].first].number == 49 &&
                 keys.pads[keyPlan[1].first].number == 51 && keys.pads[keyPlan[2].first].number == 48,
             "an automatic layout fills the black keys, then the white keys, left to right");
    mp::DeviceProfile grid = *mini;
    grid.bindTo(3);
    MP_CHECK(grid.pads[0].deviceId == 0, "a pad grid keeps answering to any console");

    // One device of two ports, and two of a model (the second unit "2-").
    const auto units = mp::DeviceProfile::units(
        all, {"LPMiniMK3 MIDI", "LPMiniMK3 DAW", "2- LPMiniMK3 MIDI", "2- LPMiniMK3 DAW", "Roland A-49",
              "Launchpad Mini MK3 LPMiniMK3 DAW"});
    MP_CHECK(units.size() == 2, "two Launchpads, each one device");
    MP_CHECK(units[0].padPort == "LPMiniMK3 MIDI" && units[0].faderPort == "LPMiniMK3 DAW",
             "the DAW port joins its pads");
    MP_CHECK(units[1].padPort == "2- LPMiniMK3 MIDI" && units[1].faderPort == "2- LPMiniMK3 DAW",
             "the second unit keeps its own ports");
    const auto linuxNames = mp::DeviceProfile::units(
        all, {"Launchpad Mini MK3 LPMiniMK3 MIDI", "Launchpad Mini MK3 LPMiniMK3 DAW"});
    MP_CHECK(linuxNames.size() == 1 && linuxNames[0].faderPort == "Launchpad Mini MK3 LPMiniMK3 DAW",
             "a DAW port that names the model is no second device");

    // Automatic layout: one division per row.
    const auto placed = mini->autoLayout({{1, 2, 3}, {4}});
    MP_CHECK(placed.size() == 4 && mini->pads[placed[0].first].row == 1 && mini->pads[placed[3].first].row == 2 &&
                 mini->pads[placed[3].first].col == 0,
             "each division starts a row of square pads");

    // A fader works a continuous control both ways.
    mp::MidiMap fm;
    mini->assignFader(fm, mini->faders[0], 900, "LPMiniMK3 DAW");
    MP_CHECK(mini->controlOf(fm, mini->faders[0]) == 900, "the fader works the control");
    const auto fs = fm.sendsFor(mp::MidiTargetKind::ContinuousControl, 900);
    MP_CHECK(fs.size() == 1 && fs[0].number == 21 && fs[0].device == "LPMiniMK3 DAW", "the control moves the fader");

    // An endless encoder turns its control by steps.
    mp::DeviceFader enc;
    enc.shape = mp::ControlShape::Encoder;
    enc.number = 48;
    mp::MidiMap em;
    mini->assignFader(em, enc, 901, "x");
    const auto up = em.actionFor({mp::MidiSourceKind::ControlChange, 1, 48, 0}, 3);
    const auto down = em.actionFor({mp::MidiSourceKind::ControlChange, 1, 48, 0}, 126);
    MP_CHECK(up.relative && up.delta == 3 && down.relative && down.delta == -2 && up.targetId == 901,
             "an encoder turns up by 3 and down by 2");

    MP_CHECK(mp::padFamily("Trompette 8") == mp::PadFamily::Reed &&
                 mp::padFamily("Ped. Open Wood 16") == mp::PadFamily::Principal &&
                 mp::padFamily("Rohrflöte 4") == mp::PadFamily::Flute &&
                 mp::padFamily("Viola da Gamba 8") == mp::PadFamily::String &&
                 mp::padFamily("Mixtur IV") == mp::PadFamily::Mixture &&
                 mp::padFamily("Nachthorn 4") == mp::PadFamily::Flute &&
                 mp::padFamily("Basson-hautbois 8") == mp::PadFamily::Woodwind &&
                 mp::padFamily("Cor anglais 8") == mp::PadFamily::Woodwind &&
                 mp::padFamily("Trompette en chamade 8") == mp::PadFamily::Reed &&
                 mp::padFamily("Nasard 2 2/3") == mp::PadFamily::Mutation &&
                 mp::padFamily("Quint 10 2/3") == mp::PadFamily::Mutation &&
                 mp::padFamily("Quintade 8") == mp::PadFamily::Flute &&
                 mp::padFamily("Sesquialtera II") == mp::PadFamily::Mixture &&
                 std::string(mp::familyColourName(mp::PadFamily::Woodwind)) == "Orange",
             "stop families by name");

    mp::DeviceProfile p;
    std::string why;
    MP_CHECK(mp::DeviceProfile::parse("name Pads\nport my pads\ngrid 2 2\npads note 2 36 2 1\n"
                                      "pad 2 0 cc 2 100\nlamp 64 1\ncolours red 5 green 64\n# a comment\n",
                                      p, &why),
             "a profile reads");
    MP_CHECK(p.rows == 3 && p.cols == 2 && p.pads.size() == 5, "a pad outside the grid grows it");
    MP_CHECK(p.padFor(mp::MidiSourceKind::Note, 2, 39) != nullptr, "row step and column step");
    MP_CHECK(p.padFor(mp::MidiSourceKind::ControlChange, 2, 100) != nullptr, "a controller pad");
    mp::DeviceProfile again;
    MP_CHECK(mp::DeviceProfile::parse(p.toText(), again) && again.toText() == p.toText(), "text round trip");
    MP_CHECK(!mp::DeviceProfile::parse("grid 2 2\npads note 1 120 10 1\n", again, &why) &&
                 why.find("line 2") == 0,
             "a pad beyond 127 names its line");
    MP_CHECK(!mp::DeviceProfile::parse("name Empty\n", again, &why), "a profile without pads is refused");
    MP_CHECK(!mp::DeviceProfile::parse("grid 2 2\nflash 3\n", again, &why), "an unknown setting is refused");

    mp::MidiMap map;
    const mp::DevicePad& pad = *p.padAt(0, 0);
    p.assign(map, pad, 1101, "My pads", 5);
    MP_CHECK(p.switchOf(map, pad) == 1101, "the pad works the stop");
    auto act = map.actionFor({mp::MidiSourceKind::Note, 2, 36, 0}, 127);
    MP_CHECK(act.kind == mp::MidiTargetKind::Switch && act.targetId == 1101, "the pad's note reaches the stop");
    auto sends = map.sendsFor(mp::MidiTargetKind::Switch, 1101);
    MP_CHECK(sends.size() == 1 && sends[0].number == 36 && sends[0].high == 5 && sends[0].low == 1 &&
                 sends[0].device == "My pads",
             "the stop lights the pad in red on its output");
    p.assign(map, pad, 1202, "My pads");
    MP_CHECK(map.sendsFor(mp::MidiTargetKind::Switch, 1101).empty() && map.bindingsFor(mp::MidiTargetKind::Switch, 1101).empty(),
             "a pad given to another stop leaves the first");
    MP_CHECK(map.sendsFor(mp::MidiTargetKind::Switch, 1202)[0].high == 64, "the profile's lamp value by default");
    p.clear(map, pad);
    MP_CHECK(p.switchOf(map, pad) == 0 && map.sends().empty() && map.bindings().empty(), "a cleared pad is free");

    // #1763: a pad bound in another window shows what it works, a general
    // takes a pad and lights it, a sequencer step takes one without a lamp,
    // and a clear takes the other window's binding along.
    {
      using K = mp::MidiTargetKind;
      mp::MidiMap m;
      const int dev = m.devices().idFor("My Pads MIDI");
      const int other = m.devices().idFor("Keyboard");
      mp::MidiBinding learned;
      learned.source = {mp::MidiSourceKind::Note, 2, 36, dev};
      learned.targetKind = K::PlayerGeneral;
      learned.targetId = 3;
      learned.trigger = mp::MidiTrigger::Momentary;
      learned.latching = false;
      m.bind(learned);
      mp::MidiBinding elsewhere = learned;
      elsewhere.source = {mp::MidiSourceKind::Note, 2, 37, other};
      elsewhere.targetKind = K::Switch;
      elsewhere.targetId = 999;
      m.bind(elsewhere);
      const mp::DevicePad& next = *p.padAt(0, 1);
      MP_CHECK(p.targetOf(m, pad) == (mp::PadTarget{K::PlayerGeneral, 3}),
               "a pad learned in the combinations window shows its general");
      MP_CHECK(!p.targetOf(m, next).valid(), "another device's note is not the pad's");
      p.assign(m, pad, mp::PadTarget{K::PlayerGeneral, 5}, "My pads", 13);
      MP_CHECK(p.targetOf(m, pad) == (mp::PadTarget{K::PlayerGeneral, 5}), "the pad now works general 5");
      const auto fired = m.actionFor({mp::MidiSourceKind::Note, 2, 36, dev}, 127);
      MP_CHECK(fired.kind == K::PlayerGeneral && fired.targetId == 5,
               "the device's note fires general 5, the learned binding gone");
      const auto lamps = m.sendsFor(K::PlayerGeneral, 5);
      MP_CHECK(lamps.size() == 1 && lamps[0].number == 36 && lamps[0].high == 13 && lamps[0].low == 1 &&
                   p.lampOf(m, pad) == 13,
               "general 5 lights the pad");
      p.assign(m, next, mp::PadTarget{K::StepperNext, 0}, "My pads");
      MP_CHECK(p.targetOf(m, next).kind == K::StepperNext && m.sendsFor(K::StepperNext, 0).empty(),
               "a sequencer step takes a pad without a lamp");
      MP_CHECK(m.bindingsFor(K::Switch, 999).size() == 1, "the other device's binding stays");
      p.assign(m, pad, mp::PadTarget{K::Setter, mp::kSetterTarget}, "My pads");
      MP_CHECK(m.sendsFor(K::PlayerGeneral, 5).empty() && m.sendsFor(K::Setter, mp::kSetterTarget).size() == 1,
               "Set takes the pad and its lamp from the general");
      p.clear(m, pad);
      MP_CHECK(!p.targetOf(m, pad).valid() && m.sendsFor(K::Setter, mp::kSetterTarget).empty(), "a cleared pad is free");
    }

    // A stop learned from a pad (D#1653): only the lamp joins, once, beside
    // the stop's own sends.
    mp::MidiSend own;
    own.targetKind = mp::MidiTargetKind::Switch;
    own.targetId = 1303;
    own.kind = mp::MidiSourceKind::Note;
    own.channel = 9;
    own.number = 70;
    map.setSendsFor(mp::MidiTargetKind::Switch, 1303, {own});
    MP_CHECK(p.addLamp(map, pad, 1303, "My pads"), "the learned pad gets its lamp");
    sends = map.sendsFor(mp::MidiTargetKind::Switch, 1303);
    MP_CHECK(sends.size() == 2 && sends[0].number == 70 && sends[1].number == 36 && sends[1].high == 64 &&
                 sends[1].device == "My pads",
             "the lamp joins the stop's own send");
    MP_CHECK(!p.addLamp(map, pad, 1303, "My pads") && map.sendsFor(mp::MidiTargetKind::Switch, 1303).size() == 2,
             "a pad lit already gets no second lamp");
    MP_CHECK(map.bindingsFor(mp::MidiTargetKind::Switch, 1303).empty(), "the lamp adds no receive event");
  }
};
static DeviceProfileTest g_deviceProfiles;

// Keep both (#1654): one console button works controls of different kinds,
// a stop and a transposer button; Move here takes the message as before.
class MidiKeepBothTest final : public mp::test::Test {
public:
  MidiKeepBothTest() : Test("functional.midi.keep-both", Category::Functional) {}
  void run() override {
    mp::MidiBinding stop;
    stop.source.kind = mp::MidiSourceKind::Note;
    stop.source.channel = 3;
    stop.source.number = 60;
    stop.targetKind = mp::MidiTargetKind::Switch;
    stop.targetId = 1101;
    stop.trigger = mp::MidiTrigger::Toggle;
    mp::MidiBinding up = stop;
    up.targetKind = mp::MidiTargetKind::TransposeUp;
    up.targetId = 0;
    mp::MidiBinding next = stop;
    next.targetKind = mp::MidiTargetKind::StepperNext;
    next.targetId = 0;

    mp::MidiMap map;
    map.bind(stop);
    MP_CHECK(map.displacedBy(up).size() == 1, "a transposer button on the stop's note would take it");
    map.bindAlongside(up);
    map.bindAlongside(next);
    mp::MidiAction cross[mp::MidiMap::kMaxCross];
    auto first = map.actionFor(stop.source, 127);
    int n = map.crossActions(stop.source, 127, cross, mp::MidiMap::kMaxCross);
    MP_CHECK(first.kind == mp::MidiTargetKind::Switch && first.targetId == 1101, "the stop still answers");
    MP_CHECK(n == 2 && cross[0].kind == mp::MidiTargetKind::TransposeUp && cross[1].kind == mp::MidiTargetKind::StepperNext,
             "and the two buttons beside it, got " + std::to_string(n));
    MP_CHECK(map.crossActions(stop.source, 0, cross, mp::MidiMap::kMaxCross) == 0,
             "the release fires neither button");
    MP_CHECK(map.bindings().size() == 3, "three bindings listed");
    MP_CHECK(map.displacedBy(up).empty(), "a button already beside the stop is no conflict");

    const std::string text = map.toText();
    MP_CHECK(text.find(" also") != std::string::npos, "saved with the option also");
    mp::MidiMap copy;
    MP_CHECK(copy.fromText(text), "read back");
    MP_CHECK(copy.actionFor(stop.source, 127).targetId == 1101 &&
                 copy.crossActions(stop.source, 127, cross, mp::MidiMap::kMaxCross) == 2,
             "all three after a restart");

    // Clearing the stop leaves the buttons on the message.
    copy.unbindTarget(mp::MidiTargetKind::Switch, 1101);
    first = copy.actionFor(stop.source, 127);
    n = copy.crossActions(stop.source, 127, cross, mp::MidiMap::kMaxCross);
    // Which button comes first after a restart follows the file's order.
    const bool upFirst = first.kind == mp::MidiTargetKind::TransposeUp;
    MP_CHECK((upFirst || first.kind == mp::MidiTargetKind::StepperNext) && n == 1 &&
                 cross[0].kind == (upFirst ? mp::MidiTargetKind::StepperNext : mp::MidiTargetKind::TransposeUp),
             "a button takes the stop's place and the other rides beside it");
    MP_CHECK(copy.toText().find((upFirst ? std::string("transpose-up") : std::string("stepper-next")) +
                                " 0 1 0 toggle 0 127 any\n") != std::string::npos,
             "the button in the stop's place is saved without also");
    copy.unbindOne(stop.source, upFirst ? mp::MidiTargetKind::StepperNext : mp::MidiTargetKind::TransposeUp, 0);
    MP_CHECK(copy.crossActions(stop.source, 127, cross, mp::MidiMap::kMaxCross) == 0 && copy.bindings().size() == 1,
             "clearing one button leaves the other");

    // Move here: bind() takes the message from all of them.
    mp::MidiBinding setter = stop;
    setter.targetKind = mp::MidiTargetKind::Setter;
    setter.targetId = 0;
    MP_CHECK(map.displacedBy(setter).size() == 3, "the setter would take all three");
    map.bind(setter);
    MP_CHECK(map.actionFor(stop.source, 127).kind == mp::MidiTargetKind::Setter &&
                 map.crossActions(stop.source, 127, cross, mp::MidiMap::kMaxCross) == 0 && map.bindings().size() == 1,
             "moved here, the setter alone answers");

    // The MIDI window asks for rows new to a message, and not for rows marked
    // to keep the others.
    mp::MidiMap win;
    win.bind(stop);
    mp::MidiBinding row = up;
    MP_CHECK(win.conflictsFor(mp::MidiTargetKind::TransposeUp, 0, {row}).size() == 1, "the window sees the stop");
    row.alongside = true;
    MP_CHECK(win.conflictsFor(mp::MidiTargetKind::TransposeUp, 0, {row}).empty(), "a row kept beside it asks nothing");
    win.setBindingsFor(mp::MidiTargetKind::TransposeUp, 0, {row});
    MP_CHECK(win.actionFor(stop.source, 127).targetId == 1101 &&
                 win.crossActions(stop.source, 127, cross, mp::MidiMap::kMaxCross) == 1,
             "the window's Keep both keeps the stop");

    // Right-click Learn: the learn sees what it would take, and learns beside it.
    mp::MidiMap learn;
    learn.bind(stop);
    learn.beginLearn(mp::MidiTargetKind::StepperNext, 0, false);
    MP_CHECK(learn.learnDisplaces(stop.source).size() == 1, "the learn names the stop");
    MP_CHECK(learn.learnFrom(stop.source, true), "learned with Keep both");
    MP_CHECK(learn.actionFor(stop.source, 127).targetId == 1101 &&
                 learn.crossActions(stop.source, 127, cross, mp::MidiMap::kMaxCross) == 1,
             "the stop and the frame button both answer");

    // In the engine: one press draws the stop and asks for the transposer.
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    PlayerPistonsProcessorTest::Keep keepSettings(proc.settingsFileFor(odf));
    PlayerPistonsProcessorTest::Keep keepGlobal(proc.globalSettingsFile());
    proc.setRateAndBufferSizeDetails(48000.0, 256);
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
    proc.setLearnNoiseFilter(false);
    proc.midiMap().bind(stop);
    proc.midiMap().bindAlongside(up);
    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer press;
    press.addEvent(juce::MidiMessage::noteOn(3, 60, 0.8f), 0);
    buf.clear();
    proc.processBlock(buf, press);
    MP_CHECK(proc.switchEngaged(1101), "the press draws the stop");
    MP_CHECK(proc.takeConsoleAction() == mp::MidiTargetKind::TransposeUp, "and works the transposer button");

    // A learn onto the stop's note waits for the player while an editor asks.
    proc.setAskOnLearnConflict(true);
    proc.beginLearn(mp::MidiTargetKind::StepperNext, 0, false);
    juce::MidiBuffer learnPress;
    learnPress.addEvent(juce::MidiMessage::noteOn(3, 60, 0.8f), 0);
    buf.clear();
    proc.processBlock(buf, learnPress);
    proc.serviceMidiRequests();
    MP_CHECK(proc.learnConflict() != nullptr && proc.learnConflict()->others.size() == 2,
             "the learn waits, naming the stop and the transposer button");
    proc.resolveLearnConflict(mp::MasterpieceProcessor::LearnChoice::KeepBoth);
    MP_CHECK(proc.learnConflict() == nullptr && proc.midiMap().bindings().size() == 3, "Keep both keeps all three");
    proc.setAskOnLearnConflict(false);
  }
};
static MidiKeepBothTest g_midiKeepBoth;

// Learn on and off in the MIDI window (#927): a tab moved on and then off is
// heard as two messages, and they become the rows that work the stop. One
// controller at two values is one row that follows the tab; a note pressed
// and let go is one held row; two messages are a draw row and a cancel row.
class MidiListenPairTest final : public mp::test::Test {
public:
  MidiListenPairTest() : Test("functional.midi.listen-on-and-off", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    PlayerPistonsProcessorTest::Keep keepSettings(proc.settingsFileFor(odf));
    PlayerPistonsProcessorTest::Keep keepGlobal(proc.globalSettingsFile());
    proc.setRateAndBufferSizeDetails(48000.0, 256);
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
    proc.setLearnNoiseFilter(true);
    juce::AudioBuffer<float> buf(2, 256);
    auto blocks = [&](int n) {
      for (int i = 0; i < n; ++i) {
        juce::MidiBuffer none;
        buf.clear();
        proc.processBlock(buf, none);
      }
    };
    mp::MidiSource on, off;
    int onValue = 0, offValue = 0;

    // A controller at 65 for on, sent twice, then 64 for off.
    proc.beginMidiListenPair();
    proc.pushMidi(2, juce::MidiMessage::controllerEvent(3, 21, 65));
    blocks(1);
    MP_CHECK(proc.midiListenPairStep() == 1 && !proc.takeHeardMidiPair(on, onValue, off, offValue),
             "the on is heard, and the window waits for the off");
    proc.pushMidi(2, juce::MidiMessage::controllerEvent(3, 21, 65));
    proc.pushMidi(2, juce::MidiMessage::controllerEvent(3, 21, 64));
    blocks(1);
    MP_CHECK(proc.takeHeardMidiPair(on, onValue, off, offValue) && on == off && onValue == 65 &&
                 offValue == 64 && !proc.midiListening(),
             "the on sent again is passed over, and the off is heard");
    mp::MidiBinding base;
    base.targetKind = mp::MidiTargetKind::Switch;
    base.targetId = 1;
    auto rows = mp::MidiMap::bindingsForOnOff(base, on, onValue, off, offValue);
    MP_CHECK(rows.size() == 1 && rows[0].trigger == mp::MidiTrigger::Momentary && rows[0].highValue == 65 &&
                 rows[0].lowValue == 64,
             "one controller at two values is one row, on at 65 and off at 64");
    mp::MidiMap map;
    map.bind(rows[0]);
    MP_CHECK(map.actionFor(on, 65).engage && map.actionFor(on, 65).valid() && !map.actionFor(on, 64).engage,
             "65 draws the stop and 64 retires it");

    // A key held through the noise filter, then let go.
    proc.beginMidiListenPair();
    proc.pushMidi(2, juce::MidiMessage::noteOn(1, 40, 0.8f));
    blocks(60);
    MP_CHECK(proc.midiListenPairStep() == 1, "the key is heard once held a quarter second");
    proc.pushMidi(2, juce::MidiMessage::noteOff(1, 40));
    blocks(1);
    MP_CHECK(proc.takeHeardMidiPair(on, onValue, off, offValue) && on == off && on.number == 40 &&
                 offValue == 0,
             "and letting it go is the off");
    rows = mp::MidiMap::bindingsForOnOff(base, on, onValue, off, offValue);
    MP_CHECK(rows.size() == 1 && rows[0].trigger == mp::MidiTrigger::Momentary, "a key is one held row");

    // The same key learned as a button (#1640): a lit tab that springs back.
    // Each press flips the stop, the release does nothing, and the lamp
    // follows on the press's note.
    rows = mp::MidiMap::bindingsForButton(base, on);
    MP_CHECK(rows.size() == 1 && rows[0].trigger == mp::MidiTrigger::Toggle && rows[0].latching &&
                 rows[0].source == on,
             "a button is one row that toggles on the press");
    if (rows.size() == 1) {
      mp::MidiMap button;
      button.bind(rows[0]);
      const auto press = button.actionFor(on, onValue);
      MP_CHECK(press.valid() && press.toggled, "the press flips the stop");
      MP_CHECK(!button.actionFor(on, 0).valid(), "letting it go leaves the stop as it is");
      const auto lamp = mp::MidiMap::sendForOnOff(mp::MidiTargetKind::Switch, 1, on, onValue, on, 0);
      MP_CHECK(lamp.kind == mp::MidiSourceKind::Note && lamp.number == 40 && lamp.high == onValue && lamp.low == 0,
               "its lamp lights on the press's note and goes dark at 0");
    }

    // Two notes: one draws, the other cancels.
    proc.setLearnNoiseFilter(false);
    proc.beginMidiListenPair();
    proc.pushMidi(2, juce::MidiMessage::noteOn(1, 50, 0.8f));
    proc.pushMidi(2, juce::MidiMessage::noteOff(1, 50));
    blocks(1);
    MP_CHECK(proc.takeHeardMidiPair(on, onValue, off, offValue) && on == off,
             "a button pressed and let go is a pair of one message");
    proc.beginMidiListenPair();
    proc.pushMidi(2, juce::MidiMessage::noteOn(1, 50, 0.8f));
    blocks(1);
    proc.pushMidi(2, juce::MidiMessage::noteOn(1, 51, 0.8f));
    blocks(1);
    MP_CHECK(proc.takeHeardMidiPair(on, onValue, off, offValue) && on.number == 50 && off.number == 51,
             "two notes are heard as the on and the off");
    rows = mp::MidiMap::bindingsForOnOff(base, on, onValue, off, offValue);
    MP_CHECK(rows.size() == 2 && rows[0].trigger == mp::MidiTrigger::EngageOnly &&
                 rows[1].trigger == mp::MidiTrigger::DisengageOnly && rows[1].source.number == 51,
             "two messages are a row that draws and a row that cancels");

    // A controller that cancels with 0 on another number.
    mp::MidiSource draw, cancel;
    draw.kind = cancel.kind = mp::MidiSourceKind::ControlChange;
    draw.channel = cancel.channel = 1;
    draw.number = 30;
    cancel.number = 31;
    rows = mp::MidiMap::bindingsForOnOff(base, draw, 127, cancel, 0);
    mp::MidiMap two;
    for (const auto& r : rows) two.bind(r);
    const auto a = two.actionFor(cancel, 0);
    MP_CHECK(a.valid() && !a.engage, "a cancel sent as 0 still cancels");
    MP_CHECK(two.actionFor(draw, 127).valid() && two.actionFor(draw, 127).engage, "and the draw draws");

    // The lamp sent back (#1245): the same messages the tab sent. Two
    // controllers go out whole, as a hex send; one note at two velocities is a
    // note send at those velocities.
    const auto both = mp::MidiMap::sendForOnOff(mp::MidiTargetKind::Switch, 7, draw, 127, cancel, 0);
    MP_CHECK(both.kind == mp::MidiSourceKind::SysEx && both.targetId == 7 &&
                 both.sysExOn == std::vector<uint8_t>({0xB0, 30, 127}) &&
                 both.sysExOff == std::vector<uint8_t>({0xB0, 31, 0}),
             "two controllers are sent back as they came, each whole");
    MP_CHECK(mp::MidiMap::sendBytes(both, 1) == both.sysExOn && mp::MidiMap::sendBytes(both, 0) == both.sysExOff,
             "the draw's message when the stop comes on, the cancel's when it goes off");
    mp::MidiSource key;
    key.kind = mp::MidiSourceKind::Note;
    key.channel = 0;  // heard on any channel
    key.number = 40;
    const auto one = mp::MidiMap::sendForOnOff(mp::MidiTargetKind::Switch, 7, key, 100, key, 0);
    MP_CHECK(one.kind == mp::MidiSourceKind::Note && one.number == 40 && one.channel == 1 && one.high == 100 &&
                 one.low == 0,
             "one note is sent back at its two velocities, on channel 1 when heard on any");
  }
};
static MidiListenPairTest g_midiListenPair;
// Save state (toolbar): the stops as the player left them are the organ's
// starting state, and a new session brings them back.
class SavedStateTest final : public mp::test::Test {
public:
  SavedStateTest() : Test("functional.organ.saved-state", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor probe;
    PlayerPistonsProcessorTest::Keep keepSettings(probe.settingsFileFor(odf));
    keepSettings.file.deleteFile();
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
      MP_CHECK(!proc.stopEngaged(901), "stop 901 starts off");
      proc.setStopEngaged(901, true);
      MP_CHECK(proc.saveCurrentState(), "the state saves");
    }
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads again");
      MP_CHECK(proc.stopEngaged(901), "the saved stop is on again after a new session");
      MP_CHECK(proc.switchEngaged(1101), "with its knob in");
      // A saved state from an organ whose stops are drawn by switches
      // (#1491): the stop line alone must not sound the stop with its knob
      // out, where no cancel can take it off.
      proc.setStopEngaged(901, false);
      MP_CHECK(proc.saveCurrentState(), "the state saves with nothing drawn");
    }
    keepSettings.file.appendText("stopon 901\n");
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads a third time");
      MP_CHECK(!proc.switchEngaged(1101), "the knob is out");
      MP_CHECK(!proc.stopEngaged(901), "and its stop is silent, whatever the stop line says");
    }
  }
};
static SavedStateTest g_savedState;

// The load dialog's stages are timed, so a slow load can say which stage was
// slow, and the stage before the samples has a name of its own (#133).
class LoadStageTimesTest final : public mp::test::Test {
public:
  LoadStageTimesTest() : Test("functional.load.stage-times", Category::Functional) {}
  void run() override {
    using Phase = mp::LoadProgress::Phase;
    mp::LoadProgress progress;
    progress.beginPhase(Phase::WiringConsole);
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    progress.beginPhase(Phase::FindingSamples);
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    progress.beginPhase(Phase::LoadingSamples, 10);
    const auto wiring = progress.timeIn(Phase::WiringConsole);
    const auto finding = progress.timeIn(Phase::FindingSamples);
    // Lower bounds only: a busy machine sleeps longer than it is asked to.
    MP_CHECK(wiring >= 30, "the stage left is charged its own time: " + std::to_string(wiring));
    MP_CHECK(finding >= 70, "and the next stage its own: " + std::to_string(finding));
    MP_CHECK(progress.timeIn(Phase::LoadingSamples) == 0, "a stage still running has nothing yet");
    MP_CHECK(std::string(mp::LoadProgress::phaseName(Phase::FindingSamples)) == "Finding the samples",
             "the stage before the samples is named");
    MP_CHECK(static_cast<size_t>(Phase::Failed) < mp::LoadProgress::kPhases, "every stage has a slot");
  }
};
static LoadStageTimesTest g_loadStageTimes;

// The organ's own start signal (#263). Sets built on one template (Nancy,
// Friesach, Oloron) start themselves with a hidden pair: "Hidden OffToOn"
// moves 0 to 127 at load, a delay follows it, and the delay's top step
// engages an init switch whose pulse starts the blower when "Start blower on
// organ load" is set, through a 1/7 link gated by the pulse.
class StartSignalTest final : public mp::test::Test {
public:
  StartSignalTest() : Test("functional.control.start-signal", Category::Functional) {}
  void run() override {
    const juce::File fixture(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    juce::String xml = fixture.loadFileAsString();
    juce::String sw;
    for (const auto& [id, name, def] : {std::tuple<int, const char*, bool>{141, "Start blower on organ load", true},
                                        {108, "Blower init 1", false}, {100, "Blower internal", false}})
      sw << "<Switch><SwitchID>" << id << "</SwitchID><Name>" << name << "</Name><Latching>Y</Latching>"
         << "<DefaultToEngaged>" << (def ? "Y" : "N") << "</DefaultToEngaged></Switch>";
    xml = xml.replaceFirstOccurrenceOf("<ObjectList ObjectType=\"Switch\">", "<ObjectList ObjectType=\"Switch\">" + sw);
    const juce::String extra =
        "<ObjectList ObjectType=\"SwitchLinkage\"><SwitchLinkage><SourceSwitchID>141</SourceSwitchID>"
        "<DestSwitchID>100</DestSwitchID><ConditionSwitchID>108</ConditionSwitchID>"
        "<SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged><ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged>"
        "<EngageLinkActionCode>1</EngageLinkActionCode><DisengageLinkActionCode>7</DisengageLinkActionCode>"
        "</SwitchLinkage></ObjectList>"
        "<ObjectList ObjectType=\"ContinuousControl\">"
        "<ContinuousControl><ControlID>24</ControlID><Name>Hidden OffToOn</Name><DefaultValue>0</DefaultValue></ContinuousControl>"
        "<ContinuousControl><ControlID>9003</ControlID><Name>__DelayInit50ms NoiseSwitch</Name></ContinuousControl>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"ContinuousControlLinkage\"><ContinuousControlLinkage>"
        "<SourceControlID>24</SourceControlID><DestControlID>9003</DestControlID>"
        "</ContinuousControlLinkage></ObjectList>"
        "<ObjectList ObjectType=\"ContinuousControlStageSwitch\">"
        "<ContinuousControlStageSwitch><ContinuousControlID>9003</ContinuousControlID>"
        "<ContinuousControlValue>127</ContinuousControlValue><ControlledSwitchID>108</ControlledSwitchID>"
        "<EngageWhenValueIncreasing>Y</EngageWhenValueIncreasing></ContinuousControlStageSwitch>"
        "<ContinuousControlStageSwitch><ContinuousControlID>9003</ContinuousControlID>"
        "<ContinuousControlValue>126</ContinuousControlValue><ControlledSwitchID>108</ControlledSwitchID>"
        "<DisengageWhenValueDecreasing>Y</DisengageWhenValueDecreasing></ContinuousControlStageSwitch>"
        "</ObjectList></Hauptwerk>";
    xml = xml.replaceFirstOccurrenceOf("</Hauptwerk>", extra);

    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-start-signal");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto odf = dir.getChildFile("start.Organ_Hauptwerk_xml");
    odf.replaceWithText(xml);
    mp::MasterpieceProcessor proc;
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the organ loads");
    MP_CHECK(proc.continuousControlValue(24) == 127, "the start signal has moved");
    MP_CHECK(proc.switchEngaged(108), "the delay at the top of its ramp fires the init pulse");
    MP_CHECK(proc.switchEngaged(100), "and the pulse starts the blower, as the option asks");
    proc.setSwitchEngaged(108, false);
    MP_CHECK(proc.switchEngaged(100), "the pulse ending leaves the blower running");
    proc.settingsFileFor(odf).deleteFile();
    dir.deleteRecursively();
  }
};
static StartSignalTest g_startSignal;

// A celeste's fixed detune, PitchLvl_DetuningPercentSemitones on the layer
// (#261): read in both forms of the format, and heard. Without it every
// celeste played at unison with its partner rank.
class CelesteDetuneTest final : public mp::test::Test {
public:
  CelesteDetuneTest() : Test("functional.audio.celeste-detune", Category::Functional) {}

  static double hzOf(const juce::File& root, double cents) {
    const juce::File fixture(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    juce::String xml = fixture.loadFileAsString().replaceFirstOccurrenceOf(
        "<AmpLvl_LevelAdjustDecibels>0</AmpLvl_LevelAdjustDecibels>",
        "<AmpLvl_LevelAdjustDecibels>0</AmpLvl_LevelAdjustDecibels><PitchLvl_DetuningPercentSemitones>" +
            juce::String(cents) + "</PitchLvl_DetuningPercentSemitones>");
    const auto odf = root.getChildFile("OrganDefinitions").getChildFile(
        "celeste" + juce::String(static_cast<int>(cents)) + ".Organ_Hauptwerk_xml");
    odf.replaceWithText(xml);
    mp::MasterpieceProcessor proc;
    // Settings another test left for this organ would change what is heard.
    proc.settingsFileFor(odf).deleteFile();
    proc.prepareToPlay(48000.0, 256);
    if (!proc.loadOrgan(odf, 0, false).ok) return 0.0;
    proc.engageAllStops();
    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer on;
    on.addEvent(juce::MidiMessage::noteOn(1, 36, 0.8f), 0);
    proc.processBlock(buf, on);
    int crossings = 0, blocks = 0;
    float last = 0.0f;
    for (int b = 0; b < 120; ++b) {
      juce::MidiBuffer none;
      proc.processBlock(buf, none);
      if (b < 40) continue;  // past the attack
      ++blocks;
      for (int i = 0; i < 256; ++i) {
        const float v = buf.getSample(0, i);
        if ((last < 0.0f) != (v < 0.0f)) ++crossings;
        last = v;
      }
    }
    proc.releaseResources();
    proc.settingsFileFor(odf).deleteFile();
    return crossings / 2.0 / (blocks * 256.0 / 48000.0);
  }

  void run() override {
    {
      mp::OdfLoader l;
      mp::OrganModel m;
      mp::OdfDiagnostics d;
      mp::OdfLoader::Options o;
      const std::string compact =
          "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
          "<ObjectList ObjectType=\"_General\"><o><a>1</a></o></ObjectList>"
          "<ObjectList ObjectType=\"Rank\"><o><a>1</a><b>Vox Coelestis</b></o></ObjectList>"
          "<ObjectList ObjectType=\"Pipe_SoundEngine01\"><o><a>10</a><b>1</b><c>60</c></o></ObjectList>"
          "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\"><o><a>20</a><b>10</b><t>1.3e+1</t></o>"
          "</ObjectList></Hauptwerk>";
      MP_CHECK(l.loadFromXmlString(compact, "c.Organ_Hauptwerk_xml", o, m, d), "the compact rows load");
      const auto& pipes = m.ranks[1].pipes;
      MP_CHECK(!pipes.empty() && !pipes[0].layers.empty() && pipes[0].layers[0].detuneCents == 13.0,
               "the compact form's detune is read, as Klais Szikszo writes its Vox Coelestis");
    }

    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-celeste");
    root.deleteRecursively();
    root.getChildFile("OrganDefinitions").createDirectory();
    const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    pkg.createDirectory();
    juce::WavAudioFormat wav;
    for (const char* name : {"001-C.wav", "001-C_Trem.wav"}) {
      juce::StringPairArray meta;
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", "0");
      meta.set("Loop0End", "47999");
      std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile(name).createOutputStream());
      std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
      juce::AudioBuffer<float> tone(1, 48000);
      for (int i = 0; i < 48000; ++i)
        tone.setSample(0, i, 0.3f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 130.81 * i / 48000.0)));
      w->writeFromAudioSampleBuffer(tone, 0, 48000);
    }
    const double plain = hzOf(root, 0.0);
    const double octave = hzOf(root, 1200.0);
    MP_CHECK(plain > 10.0, "the plain pipe sounds, at " + std::to_string(plain) + " Hz");
    MP_CHECK(std::abs(octave / plain - 2.0) < 0.05,
             "a 1200-cent detune sounds an octave up, got " + std::to_string(octave) + " Hz against " + std::to_string(plain) + " Hz");
    root.deleteRecursively();
  }
};
static CelesteDetuneTest g_celesteDetune;

// A button that chooses between two attacks and two releases of a pipe, wired
// as St. Maximin wires its tuning selector: one constant reaches the selector
// through two conditional linkages, inverted while the button is in and plain
// while it is out. The default rows come first, so only the ceilings reach the
// others. A sounding note keeps its attack, and the release is read as the key
// comes up.
class AttackByControlTest final : public mp::test::Test {
public:
  AttackByControlTest() : Test("functional.audio.attack-by-control", Category::Functional) {}

  void run() override {
    const auto root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-attack-control");
    root.deleteRecursively();
    root.getChildFile("OrganDefinitions").createDirectory();
    const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    pkg.createDirectory();
    juce::WavAudioFormat wav;
    const auto tone = [&](const char* name, double hz) {
      juce::StringPairArray meta;
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", "0");
      meta.set("Loop0End", "47999");
      std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile(name).createOutputStream());
      std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
      juce::AudioBuffer<float> b(1, 48000);
      for (int i = 0; i < 48000; ++i)
        b.setSample(0, i, 0.3f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * hz * i / 48000.0)));
      w->writeFromAudioSampleBuffer(b, 0, 48000);
    };
    tone("001-C.wav", 120.0);
    tone("001-C_Trem.wav", 120.0);
    tone("002-C.wav", 180.0);
    tone("002-C_Rel.wav", 240.0);

    const auto sample = [](int id, const char* file) {
      return juce::String("<Sample><SampleID>") + juce::String(id) +
             "</SampleID><InstallationPackageID>1</InstallationPackageID><SampleFilename>" + file +
             "</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
             "<Pitch_ExactSamplePitch>130.81</Pitch_ExactSamplePitch></Sample>";
    };
    const juce::String closeAttack = "</Pipe_SoundEngine01_AttackSample>";
    const juce::String closeRelease = "</Pipe_SoundEngine01_ReleaseSample>";
    const juce::File fixture(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    const juce::String xml =
        fixture.loadFileAsString()
            .replaceFirstOccurrenceOf("<Sample>", sample(103, "002-C.wav") + sample(104, "002-C_Rel.wav") + "<Sample>")
            .replaceFirstOccurrenceOf(
                "<AmpLvl_LevelAdjustDecibels>0</AmpLvl_LevelAdjustDecibels>",
                "<AmpLvl_LevelAdjustDecibels>0</AmpLvl_LevelAdjustDecibels>"
                "<Main_AttackSelCriteria_ContinuousControlID>14</Main_AttackSelCriteria_ContinuousControlID>"
                "<Main_ReleaseSelCriteria_ContinuousControlID>14</Main_ReleaseSelCriteria_ContinuousControlID>")
            .replaceFirstOccurrenceOf(
                closeAttack,
                closeAttack + "<Pipe_SoundEngine01_AttackSample><UniqueID>502</UniqueID><LayerID>401</LayerID>"
                              "<SampleID>103</SampleID><AttackSelCriteria_HighestCtsCtrlValue>50"
                              "</AttackSelCriteria_HighestCtsCtrlValue>" + closeAttack)
            .replaceFirstOccurrenceOf(
                closeRelease,
                closeRelease + "<Pipe_SoundEngine01_ReleaseSample><UniqueID>602</UniqueID><LayerID>401</LayerID>"
                               "<SampleID>104</SampleID><ReleaseSelCriteria_HighestCtsCtrlValue>50"
                               "</ReleaseSelCriteria_HighestCtsCtrlValue>"
                               "<ReleaseCrossfadeLengthMs>10</ReleaseCrossfadeLengthMs>" + closeRelease)
            .replaceFirstOccurrenceOf(
                "<Switch>",
                "<Switch><SwitchID>12997</SwitchID><Name>Tuning Selection</Name><Latching>Y</Latching>"
                "<DefaultToEngaged>Y</DefaultToEngaged></Switch><Switch>")
            .replaceFirstOccurrenceOf(
                "<ObjectList ObjectType=\"DisplayPage\">",
                "<ObjectList ObjectType=\"ContinuousControl\">"
                "<ContinuousControl><ControlID>10</ControlID><Name>Constant</Name><DefaultValue>1</DefaultValue>"
                "</ContinuousControl>"
                "<ContinuousControl><ControlID>14</ControlID><Name>Selector</Name><DefaultValue>127</DefaultValue>"
                "</ContinuousControl></ObjectList>"
                "<ObjectList ObjectType=\"ContinuousControlLinkage\">"
                "<ContinuousControlLinkage><SourceControlID>10</SourceControlID><DestControlID>14</DestControlID>"
                "<Name>In</Name><ConditionSwitchID>12997</ConditionSwitchID>"
                "<ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged>"
                "<InvertSourceControlValue>Y</InvertSourceControlValue></ContinuousControlLinkage>"
                "<ContinuousControlLinkage><SourceControlID>10</SourceControlID><DestControlID>14</DestControlID>"
                "<Name>Out</Name><ConditionSwitchID>12997</ConditionSwitchID>"
                "<ConditionSwitchLinkIfEngaged>N</ConditionSwitchLinkIfEngaged></ContinuousControlLinkage>"
                "</ObjectList><ObjectList ObjectType=\"DisplayPage\">");
    const auto odf = root.getChildFile("OrganDefinitions").getChildFile("selector.Organ_Hauptwerk_xml");
    odf.replaceWithText(xml);

    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
    proc.engageAllStops();
    juce::AudioBuffer<float> buf(2, 256);
    const auto idle = [&](int blocks) {
      for (int b = 0; b < blocks; ++b) {
        juce::MidiBuffer none;
        proc.processBlock(buf, none);
      }
    };
    const auto key = [&](bool down) {
      juce::MidiBuffer m;
      m.addEvent(down ? juce::MidiMessage::noteOn(1, 36, 0.8f) : juce::MidiMessage::noteOff(1, 36), 0);
      proc.processBlock(buf, m);
    };
    const auto hz = [&] {
      idle(8);  // past the attack, or the crossfade into a release
      const int blocks = 80;
      int crossings = 0;
      float last = 0.0f;
      for (int b = 0; b < blocks; ++b) {
        idle(1);
        for (int i = 0; i < 256; ++i) {
          const float v = buf.getSample(0, i);
          if ((last < 0.0f) != (v < 0.0f)) ++crossings;
          last = v;
        }
      }
      return crossings / 2.0 / (blocks * 256.0 / 48000.0);
    };

    idle(2);
    MP_CHECK(proc.continuousControlValue(14) == 126,
             "the button in gives the inverted constant, got " +
                 std::to_string(proc.continuousControlValue(14)));
    key(true);
    const double in = hz();
    MP_CHECK(in > 10.0, "the default attack sounds, at " + std::to_string(in) + " Hz");
    proc.setSwitchEngaged(12997, false);
    idle(2);
    MP_CHECK(proc.continuousControlValue(14) == 1,
             "the button out gives the constant itself, got " +
                 std::to_string(proc.continuousControlValue(14)));
    const double heldIn = hz();
    MP_CHECK(std::abs(heldIn / in - 1.0) < 0.05,
             "a sounding note keeps its attack, got " + std::to_string(heldIn) + " Hz");
    key(false);
    const double releaseLow = hz();
    MP_CHECK(std::abs(releaseLow / in - 2.0) < 0.15,
             "the key coming up reads the button, got " + std::to_string(releaseLow) + " Hz");
    idle(800);  // the release plays out: a second at a quarter of the speed

    key(true);
    const double out = hz();
    MP_CHECK(std::abs(out / in - 1.5) < 0.05,
             "the button out sounds the other attack, got " + std::to_string(out) + " Hz against " +
                 std::to_string(in) + " Hz");
    proc.setSwitchEngaged(12997, true);
    idle(2);
    const double heldOut = hz();
    MP_CHECK(std::abs(heldOut / out - 1.0) < 0.05,
             "and that note keeps it, got " + std::to_string(heldOut) + " Hz");
    key(false);
    const double releaseTop = hz();
    MP_CHECK(std::abs(releaseTop / in - 1.0) < 0.1,
             "the button back in gives the default release, got " + std::to_string(releaseTop) + " Hz");

    proc.releaseResources();
    proc.settingsFileFor(odf).deleteFile();
    root.deleteRecursively();
  }
};
static AttackByControlTest g_attackByControl;
// A setter and pistons drawn on the console and wired to the organ's own, as
// Klais Szikszo does it (#248): its drawn Set (10068) and the Set the
// combinations answer to (12) follow each other, and its drawn GC (10069)
// drives the General cancel piston (100). Pressing the drawn ones has to work
// as pressing the real ones.
class WiredSetterTest final : public mp::test::Test {
public:
  WiredSetterTest() : Test("functional.control.wired-setter", Category::Functional) {}

  static void sw(juce::String& x, int id, const char* name, bool latching, int code) {
    x << "<Switch><SwitchID>" << id << "</SwitchID><Name>" << name << "</Name><Latching>"
      << (latching ? "Y" : "N") << "</Latching><Clickable>Y</Clickable>";
    if (code != 0) x << "<DefaultInputOutputSwitchAsgnCode>" << code << "</DefaultInputOutputSwitchAsgnCode>";
    x << "</Switch>";
  }
  static void link(juce::String& x, int from, int to) {
    x << "<SwitchLinkage><SourceSwitchID>" << from << "</SourceSwitchID><DestSwitchID>" << to
      << "</DestSwitchID><EngageLinkActionCode>1</EngageLinkActionCode>"
         "<DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>";
  }

  void run() override {
    const juce::File fixture(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    juce::String xml = fixture.loadFileAsString();
    juce::String extra;
    sw(extra, 12, "Comb: Capture mode", true, 12);
    sw(extra, 10068, "CustPg1_Setter", true, 0);
    sw(extra, 100, "Comb piston: General cancel", false, 100);
    sw(extra, 10069, "CustPg1_GC", false, 0);
    xml = xml.replaceFirstOccurrenceOf("<ObjectList ObjectType=\"Switch\">",
                                       "<ObjectList ObjectType=\"Switch\">" + extra);
    juce::String links = "<ObjectList ObjectType=\"SwitchLinkage\">";
    link(links, 10068, 12);
    link(links, 12, 10068);
    link(links, 10069, 100);
    links << "</ObjectList>";
    juce::String cancel =
        "<Combination><CombinationID>1202</CombinationID><Name>General cancel</Name>"
        "<CombinationTypeCode>6</CombinationTypeCode><ActivatingSwitchID>100</ActivatingSwitchID>"
        "<CanEngageControlledSwitches>N</CanEngageControlledSwitches>"
        "<AllowsCapture>N</AllowsCapture></Combination>";
    xml = xml.replaceFirstOccurrenceOf("<ObjectList ObjectType=\"Combination\">",
                                       links + "<ObjectList ObjectType=\"Combination\">" + cancel);
    xml = xml.replaceFirstOccurrenceOf(
        "<ObjectList ObjectType=\"CombinationElement\">",
        "<ObjectList ObjectType=\"CombinationElement\"><CombinationElement>"
        "<CombinationElementID>1302</CombinationElementID><CombinationID>1202</CombinationID>"
        "<ControlledSwitchID>1101</ControlledSwitchID><InitialStoredStateIsEngaged>N</InitialStoredStateIsEngaged>"
        "</CombinationElement>");

    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-wired-setter");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto odf = dir.getChildFile("wired.Organ_Hauptwerk_xml");
    odf.replaceWithText(xml);

    mp::MasterpieceProcessor proc;
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the wired organ loads");
    MP_CHECK(proc.organModel().switchLinkages.size() == 3, "with its three links");

    proc.setSwitchEngaged(10068, true);
    MP_CHECK(proc.switchEngaged(12) && proc.captureMode(), "the drawn Set puts the combinations into capture");
    proc.setSwitchEngaged(10068, false);
    MP_CHECK(!proc.captureMode(), "and lets them out");
    proc.setCaptureMode(true);
    MP_CHECK(proc.switchEngaged(10068), "the window's Set lights the drawn one");
    proc.setCaptureMode(false);

    proc.setSwitchEngaged(1101, true);
    MP_CHECK(proc.switchEngaged(1101), "the stop is drawn");
    proc.setSwitchEngaged(10069, true);
    proc.setSwitchEngaged(10069, false);
    MP_CHECK(!proc.switchEngaged(1101), "the drawn GC cancels it through the General cancel piston");

    proc.settingsFileFor(odf).deleteFile();
    proc.combinationFileFor(odf).deleteFile();
    dir.deleteRecursively();
  }
};
static WiredSetterTest g_wiredSetter;

// A GrandOrgue organ's own Set and GC are the player's (#248): Set in the
// Combinations window lights the console's Set, and the console's GC is the
// window's General Cancel.
class GrandOrgueSetterLinkTest final : public mp::test::Test {
public:
  GrandOrgueSetterLinkTest() : Test("functional.control.grandorgue-set-gc", Category::Functional) {}
  void run() override {
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("mp-go-setter");
    dir.deleteRecursively();
    dir.getChildFile("pipes").createDirectory();
    juce::WavAudioFormat wav;
    for (int key = 36; key <= 38; ++key) {
      const auto file = dir.getChildFile("pipes").getChildFile(juce::String(key) + ".wav");
      std::unique_ptr<juce::FileOutputStream> os(file.createOutputStream());
      std::unique_ptr<juce::AudioFormatWriter> w(
          wav.createWriterFor(os.release(), 48000.0, 1, 16, juce::StringPairArray(), 0));
      juce::AudioBuffer<float> tone(1, 4800);
      for (int i = 0; i < 4800; ++i) tone.setSample(0, i, 0.3f * std::sin(2.0 * 3.141592653589793 * 480.0 * i / 48000.0));
      w->writeFromAudioSampleBuffer(tone, 0, 4800);
    }
    const juce::String organ =
        "[Organ]\nChurchName=Setter\nHasPedals=N\nNumberOfManuals=1\nNumberOfWindchestGroups=1\n"
        "NumberOfSetterElements=2\n"
        "[SetterElement001]\nType=Set\n[SetterElement002]\nType=GC\n"
        "[WindchestGroup001]\nName=Main\n"
        "[Manual001]\nName=Manual\nNumberOfLogicalKeys=3\nNumberOfAccessibleKeys=3\n"
        "FirstAccessibleKeyMIDINoteNumber=36\nNumberOfStops=1\nStop001=1\n"
        "[Stop001]\nName=Sine\nDisplayed=Y\nNumberOfLogicalPipes=3\nNumberOfAccessiblePipes=3\n"
        "FirstAccessiblePipeLogicalKeyNumber=1\nWindchestGroup=1\n"
        "Pipe001=pipes/36.wav\nPipe002=pipes/37.wav\nPipe003=pipes/38.wav\n";
    const auto odf = dir.getChildFile("setter.organ");
    odf.replaceWithText(organ);

    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
    const auto set = static_cast<mp::Id>(mp::kGrandOrgueSetterSwitch);
    const auto gc = static_cast<mp::Id>(mp::kGrandOrgueGeneralCancelSwitch);
    MP_CHECK(proc.organModel().switches.count(set) == 1 && proc.organModel().switches.count(gc) == 1,
             "its Set and GC are switches");

    proc.setCaptureMode(true);
    MP_CHECK(proc.switchEngaged(set) && proc.captureMode(), "the window's Set lights the console's");
    proc.setCaptureMode(false);
    MP_CHECK(!proc.switchEngaged(set) && !proc.captureMode(), "and puts it out");
    proc.setSwitchEngaged(set, true);
    MP_CHECK(proc.captureMode(), "the console's Set still sets");
    proc.setSwitchEngaged(set, false);

    proc.engageAllStops();
    mp::Id stop = 0;
    for (const auto& [id, st] : proc.organModel().stops) stop = id;
    MP_CHECK(stop != 0 && proc.stopEngaged(stop), "the stop is drawn");
    proc.setSwitchEngaged(gc, true);
    MP_CHECK(!proc.switchEngaged(gc), "the GC lets itself out");
    MP_CHECK(!proc.stopEngaged(stop), "the console's GC cancels it");

    // The same from a console's controllers, as the MIDI window maps them: a
    // CC that draws the stop and a CC held on the GC.
    const mp::Id stopSwitch = proc.organModel().stops.at(stop).controllingSwitchId;
    auto bindCc = [&](int cc, mp::Id sw, mp::MidiTrigger trigger) {
      mp::MidiBinding b;
      b.source.kind = mp::MidiSourceKind::ControlChange;
      b.source.channel = 1;
      b.source.number = cc;
      b.targetKind = mp::MidiTargetKind::Switch;
      b.targetId = sw;
      b.trigger = trigger;
      proc.midiMap().bind(b);
    };
    bindCc(20, stopSwitch, mp::MidiTrigger::Toggle);
    bindCc(21, gc, mp::MidiTrigger::Momentary);
    juce::AudioBuffer<float> buf(2, 256);
    auto send = [&](int cc, int value) {
      juce::MidiBuffer midi;
      midi.addEvent(juce::MidiMessage::controllerEvent(1, cc, value), 0);
      proc.processBlock(buf, midi);
    };
    send(20, 127);
    send(20, 0);
    MP_CHECK(proc.stopEngaged(stop), "a CC draws the stop");
    MP_CHECK(proc.shownStopEngaged(stop) && proc.shownSwitchEngaged(stopSwitch),
             "and the window's copy has it at the end of that block");
    send(21, 127);
    send(21, 0);
    MP_CHECK(!proc.stopEngaged(stop), "a CC on the GC cancels it");
    MP_CHECK(!proc.shownStopEngaged(stop), "and the window's copy has that too");

    // The GC on a button that toggles, as a map from before triggers reads
    // (#366): every press cancels, the second as the first.
    bindCc(22, gc, mp::MidiTrigger::Toggle);
    for (int press = 1; press <= 3; ++press) {
      send(20, 127);
      send(20, 0);
      MP_CHECK(proc.stopEngaged(stop), "the stop is drawn again, press " + std::to_string(press));
      send(22, 127);
      send(22, 0);
      MP_CHECK(!proc.stopEngaged(stop), "a toggling button on the GC cancels, press " + std::to_string(press));
    }

    // The window asking while the audio thread draws and cancels: its answers
    // come from the copy, so the sets being rewritten are never read from
    // here. A block the window was reading through leaves the copy a block
    // behind, and the next one brings it up.
    {
      std::atomic<bool> stop_{false};
      std::atomic<int> reads{0};
      std::thread window([&] {
        while (!stop_.load()) {
          (void)proc.shownStopEngaged(stop);
          (void)proc.shownSwitchEngaged(stopSwitch);
          reads.fetch_add(1);
        }
      });
      // A fast machine can play all of it before the reader has run once.
      while (reads.load() == 0) std::this_thread::yield();
      for (int i = 0; i < 400; ++i) {
        send(20, 127);
        send(20, 0);
      }
      stop_.store(true);
      window.join();
      juce::MidiBuffer none;
      proc.processBlock(buf, none);
      MP_CHECK(reads.load() > 0, "the window read throughout");
      MP_CHECK(proc.shownStopEngaged(stop) == proc.stopEngaged(stop) &&
                   proc.shownSwitchEngaged(stopSwitch) == proc.switchEngaged(stopSwitch),
               "and its copy agrees with the engine once the playing stops");
    }
    proc.releaseResources();
    proc.settingsFileFor(odf).deleteFile();
    proc.midiMapFileFor(odf).deleteFile();
    dir.deleteRecursively();
  }
};
static GrandOrgueSetterLinkTest g_grandOrgueSetterLink;

// GrandOrgue's setter generals take Set beside protected preset generals
// (#637, item 35): the demo's [General001] to [General006] are protected
// presets, and its setter's G1 to G10 are the player's to set.
class GrandOrgueSetterGeneralsTest final : public mp::test::Test {
public:
  GrandOrgueSetterGeneralsTest()
      : Test("functional.control.grandorgue-setter-generals", Category::Functional) {}
  void run() override {
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("mp-go-setter-generals");
    dir.deleteRecursively();
    dir.getChildFile("pipes").createDirectory();
    juce::WavAudioFormat wav;
    for (int key = 36; key <= 38; ++key) {
      const auto file = dir.getChildFile("pipes").getChildFile(juce::String(key) + ".wav");
      std::unique_ptr<juce::FileOutputStream> os(file.createOutputStream());
      std::unique_ptr<juce::AudioFormatWriter> w(
          wav.createWriterFor(os.release(), 48000.0, 1, 16, juce::StringPairArray(), 0));
      juce::AudioBuffer<float> tone(1, 4800);
      for (int i = 0; i < 4800; ++i) tone.setSample(0, i, 0.3f * std::sin(2.0 * 3.141592653589793 * 480.0 * i / 48000.0));
      w->writeFromAudioSampleBuffer(tone, 0, 4800);
    }
    const juce::String organ =
        "[Organ]\nChurchName=Setter generals\nHasPedals=N\nNumberOfManuals=1\nNumberOfWindchestGroups=1\n"
        "NumberOfGenerals=1\nNumberOfSetterElements=4\n"
        "[General001]\nName=1\nProtected=Y\nNumberOfStops=1\nStopManual001=1\nStopNumber001=-1\n"
        "[SetterElement001]\nType=Set\n[SetterElement002]\nType=GC\n"
        "[SetterElement003]\nType=General01\n[SetterElement004]\nType=General02\n"
        "[WindchestGroup001]\nName=Main\n"
        "[Manual001]\nName=Manual\nNumberOfLogicalKeys=3\nNumberOfAccessibleKeys=3\n"
        "FirstAccessibleKeyMIDINoteNumber=36\nNumberOfStops=1\nStop001=1\n"
        "[Stop001]\nName=Sine\nDisplayed=Y\nNumberOfLogicalPipes=3\nNumberOfAccessiblePipes=3\n"
        "FirstAccessiblePipeLogicalKeyNumber=1\nWindchestGroup=1\n"
        "Pipe001=pipes/36.wav\nPipe002=pipes/37.wav\nPipe003=pipes/38.wav\n";
    const auto odf = dir.getChildFile("setter-generals.organ");
    odf.replaceWithText(organ);

    mp::MasterpieceProcessor proc;
    proc.combinationFileFor(odf).deleteFile();
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the organ loads");
    const auto set = static_cast<mp::Id>(mp::kGrandOrgueSetterSwitch);
    const auto gc = static_cast<mp::Id>(mp::kGrandOrgueGeneralCancelSwitch);
    const mp::Id preset = 10001, g1 = 12001, g2 = 12002;
    for (mp::Id sw : {set, gc, preset, g1, g2})
      MP_CHECK(proc.organModel().switches.count(sw) == 1, "switch " + std::to_string(sw) + " is made");
    mp::Id stop = 0;
    for (const auto& [id, st] : proc.organModel().stops) stop = id;
    auto press = [&](mp::Id sw) {
      proc.setSwitchEngaged(sw, true);
      proc.setSwitchEngaged(sw, false);
    };

    for (mp::Id g : {g1, g2}) {
      const std::string name = g == g1 ? "G1" : "G2";
      proc.setSwitchEngaged(gc, true);
      proc.setSwitchEngaged(gc, false);
      proc.engageAllStops();
      MP_CHECK(proc.stopEngaged(stop), name + ": the stop is drawn");
      proc.setSwitchEngaged(set, true);
      press(g);
      proc.setSwitchEngaged(set, false);
      press(gc);
      MP_CHECK(!proc.stopEngaged(stop), name + ": GC cancels it");
      press(g);
      MP_CHECK(proc.stopEngaged(stop), name + " set with Set recalls the stop");
    }

    // The protected preset keeps what the definition gives it.
    proc.engageAllStops();
    proc.setSwitchEngaged(set, true);
    press(preset);
    proc.setSwitchEngaged(set, false);
    proc.engageAllStops();
    press(preset);
    MP_CHECK(!proc.stopEngaged(stop), "the protected preset still cancels the stop");

    proc.settingsFileFor(odf).deleteFile();
    proc.combinationFileFor(odf).deleteFile();
    dir.deleteRecursively();
  }
};
static GrandOrgueSetterGeneralsTest g_grandOrgueSetterGenerals;

// One console tab drawing two stops through the engine (#551): a CC learned
// for both draws both, cancels both, and a held stop on it follows the tab.
class SharedSwitchMessageEngineTest final : public mp::test::Test {
public:
  SharedSwitchMessageEngineTest() : Test("functional.midi.one-message-several-stops-engine", Category::Functional) {}
  void run() override {
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("mp-shared-tab");
    dir.deleteRecursively();
    dir.getChildFile("pipes").createDirectory();
    juce::WavAudioFormat wav;
    for (int key = 36; key <= 38; ++key) {
      const auto file = dir.getChildFile("pipes").getChildFile(juce::String(key) + ".wav");
      std::unique_ptr<juce::FileOutputStream> os(file.createOutputStream());
      std::unique_ptr<juce::AudioFormatWriter> w(
          wav.createWriterFor(os.release(), 48000.0, 1, 16, juce::StringPairArray(), 0));
      juce::AudioBuffer<float> tone(1, 4800);
      for (int i = 0; i < 4800; ++i) tone.setSample(0, i, 0.3f * std::sin(2.0 * 3.141592653589793 * 480.0 * i / 48000.0));
      w->writeFromAudioSampleBuffer(tone, 0, 4800);
    }
    juce::String organ =
        "[Organ]\nChurchName=SharedTab\nHasPedals=N\nNumberOfManuals=1\nNumberOfWindchestGroups=1\n"
        "[WindchestGroup001]\nName=Main\n"
        "[Manual001]\nName=Manual\nNumberOfLogicalKeys=3\nNumberOfAccessibleKeys=3\n"
        "FirstAccessibleKeyMIDINoteNumber=36\nNumberOfStops=3\nStop001=1\nStop002=2\nStop003=3\n";
    for (int s = 1; s <= 3; ++s)
      organ << "[Stop00" << s << "]\nName=Stop " << s << "\nDisplayed=Y\nNumberOfLogicalPipes=3\n"
            << "NumberOfAccessiblePipes=3\nFirstAccessiblePipeLogicalKeyNumber=1\nWindchestGroup=1\n"
            << "Pipe001=pipes/36.wav\nPipe002=pipes/37.wav\nPipe003=pipes/38.wav\n";
    const auto odf = dir.getChildFile("shared-tab.organ");
    odf.replaceWithText(organ);

    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
    std::vector<mp::Id> stops;
    for (const auto& [id, st] : proc.organModel().stops) stops.push_back(id);
    std::sort(stops.begin(), stops.end());
    MP_CHECK(stops.size() == 3, "with its three stops");
    if (stops.size() != 3) return;
    auto sw = [&](size_t i) { return proc.organModel().stops.at(stops[i]).controllingSwitchId; };

    // Learned as the console menu does it: the tab's message, once for each.
    juce::AudioBuffer<float> buf(2, 256);
    auto send = [&](int cc, int value) {
      juce::MidiBuffer midi;
      midi.addEvent(juce::MidiMessage::controllerEvent(1, cc, value), 0);
      proc.processBlock(buf, midi);
    };
    // Each learn is written into the map by the message thread's service.
    for (size_t i = 0; i < 2; ++i) {
      proc.midiMap().beginLearnAs(mp::MidiTargetKind::Switch, sw(i), mp::MidiTrigger::Toggle);
      send(20, 127);
      send(20, 0);
      proc.serviceMidiRequests();
    }
    proc.midiMap().beginLearnAs(mp::MidiTargetKind::Switch, sw(2), mp::MidiTrigger::Momentary);
    send(20, 127);
    send(20, 0);
    proc.serviceMidiRequests();
    MP_CHECK(proc.midiMap().bindings().size() == 3, "one tab learned for three stops keeps all three");

    send(20, 127);
    MP_CHECK(proc.stopEngaged(stops[0]) && proc.stopEngaged(stops[1]) && proc.stopEngaged(stops[2]),
             "a press draws all three");
    send(20, 0);
    MP_CHECK(proc.stopEngaged(stops[0]) && proc.stopEngaged(stops[1]) && !proc.stopEngaged(stops[2]),
             "the release leaves the two toggled stops drawn and lets the held one go");
    send(20, 127);
    send(20, 0);
    MP_CHECK(!proc.stopEngaged(stops[0]) && !proc.stopEngaged(stops[1]) && !proc.stopEngaged(stops[2]),
             "the next press cancels the two toggled stops");

    // The same after saving and reading the mapping back.
    proc.saveMidiMap();
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads again");
    MP_CHECK(proc.midiMap().bindings().size() == 3, "with all three on the tab");
    send(20, 127);
    send(20, 0);
    MP_CHECK(proc.stopEngaged(stops[0]) && proc.stopEngaged(stops[1]), "and the tab still draws both");

    proc.midiMapFileFor(odf).deleteFile();
    proc.settingsFileFor(odf).deleteFile();
    proc.combinationFileFor(odf).deleteFile();
    dir.deleteRecursively();
  }
};
static SharedSwitchMessageEngineTest g_sharedSwitchMessageEngine;

// One console piston for the same divisional on two manuals (#637): a CC
// learned for the first divisional of each recalls both, a CC learned for
// each cancel cancels both, and both stay learned after a reload.
class SharedDivisionalMessageTest final : public mp::test::Test {
public:
  SharedDivisionalMessageTest() : Test("functional.midi.one-message-several-divisionals", Category::Functional) {}
  void run() override {
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("mp-shared-divisional");
    dir.deleteRecursively();
    dir.getChildFile("pipes").createDirectory();
    juce::WavAudioFormat wav;
    for (int key = 36; key <= 38; ++key) {
      const auto file = dir.getChildFile("pipes").getChildFile(juce::String(key) + ".wav");
      std::unique_ptr<juce::FileOutputStream> os(file.createOutputStream());
      std::unique_ptr<juce::AudioFormatWriter> w(
          wav.createWriterFor(os.release(), 48000.0, 1, 16, juce::StringPairArray(), 0));
      juce::AudioBuffer<float> tone(1, 4800);
      for (int i = 0; i < 4800; ++i) tone.setSample(0, i, 0.3f * std::sin(2.0 * 3.141592653589793 * 480.0 * i / 48000.0));
      w->writeFromAudioSampleBuffer(tone, 0, 4800);
    }
    juce::String organ =
        "[Organ]\nChurchName=SharedDivisional\nHasPedals=N\nNumberOfManuals=2\nNumberOfWindchestGroups=1\n"
        "[WindchestGroup001]\nName=Main\n";
    for (int m = 1; m <= 2; ++m)
      organ << "[Manual00" << m << "]\nName=Manual " << m << "\nNumberOfLogicalKeys=3\nNumberOfAccessibleKeys=3\n"
            << "FirstAccessibleKeyMIDINoteNumber=36\nNumberOfStops=1\nStop001=" << m << "\n";
    for (int s = 1; s <= 2; ++s)
      organ << "[Stop00" << s << "]\nName=Stop " << s << "\nDisplayed=Y\nNumberOfLogicalPipes=3\n"
            << "NumberOfAccessiblePipes=3\nFirstAccessiblePipeLogicalKeyNumber=1\nWindchestGroup=1\n"
            << "Pipe001=pipes/36.wav\nPipe002=pipes/37.wav\nPipe003=pipes/38.wav\n";
    const auto odf = dir.getChildFile("shared-divisional.organ");
    odf.replaceWithText(organ);

    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
    std::vector<mp::Id> stops;
    for (const auto& [id, st] : proc.organModel().stops) stops.push_back(id);
    std::sort(stops.begin(), stops.end());
    const auto& divisions = proc.playerCombinations().divisions();
    MP_CHECK(stops.size() == 2 && divisions.size() == 2, "with two manuals of one stop each");
    if (stops.size() != 2 || divisions.size() != 2) return;
    const mp::Id first = divisions[0].divisionId, second = divisions[1].divisionId;
    auto drawn = [&] { return int(proc.stopEngaged(stops[0])) + int(proc.stopEngaged(stops[1])); };

    // Both stops stored in the first divisional of each manual.
    proc.setStopEngaged(stops[0], true);
    proc.setStopEngaged(stops[1], true);
    proc.setCaptureMode(true);
    proc.pressDivisional(first, 1);
    proc.pressDivisional(second, 1);
    proc.setCaptureMode(false);

    juce::AudioBuffer<float> buf(2, 256);
    auto send = [&](int cc, int value) {
      juce::MidiBuffer midi;
      midi.addEvent(juce::MidiMessage::controllerEvent(1, cc, value), 0);
      proc.processBlock(buf, midi);
    };
    // Learned as the window's menu does it: the piston's message, once for each.
    for (const mp::Id div : {first, second}) {
      proc.midiMap().beginLearnAs(mp::MidiTargetKind::PlayerDivisional, mp::playerDivisionalTarget(div, 1),
                                  mp::MidiTrigger::Momentary);
      send(20, 127);
      send(20, 0);
      proc.serviceMidiRequests();  // the learn is written on the message thread
      proc.midiMap().beginLearnAs(mp::MidiTargetKind::PlayerDivisionalCancel, div, mp::MidiTrigger::Momentary);
      send(21, 127);
      send(21, 0);
      proc.serviceMidiRequests();
    }
    MP_CHECK(proc.midiMap().bindingsFor(mp::MidiTargetKind::PlayerDivisional, mp::playerDivisionalTarget(first, 1)).size() == 1 &&
                 proc.midiMap().bindingsFor(mp::MidiTargetKind::PlayerDivisional, mp::playerDivisionalTarget(second, 1)).size() == 1,
             "learning the second manual's divisional leaves the first one's mapping");
    MP_CHECK(proc.midiMap().bindingsFor(mp::MidiTargetKind::PlayerDivisionalCancel, first).size() == 1 &&
                 proc.midiMap().bindingsFor(mp::MidiTargetKind::PlayerDivisionalCancel, second).size() == 1,
             "and the same for the cancels");

    // Each divisional holds its own manual's stop only, so one alone draws one.
    proc.setStopEngaged(stops[0], false);
    proc.setStopEngaged(stops[1], false);
    proc.pressDivisional(first, 1);
    MP_CHECK(drawn() == 1, "one manual's divisional draws one stop");

    send(21, 127);
    send(21, 0);
    MP_CHECK(drawn() == 0, "the shared cancel cancels it");
    send(20, 127);
    MP_CHECK(drawn() == 2, "the shared piston recalls both manuals");
    send(20, 0);
    MP_CHECK(drawn() == 2, "and its release changes nothing");
    send(21, 127);
    send(21, 0);
    MP_CHECK(drawn() == 0, "the shared cancel cancels both");

    // The same after saving and reading the mapping back.
    proc.saveMidiMap();
    proc.saveCombinationsIfDirty();
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads again");
    send(20, 127);
    send(20, 0);
    MP_CHECK(drawn() == 2, "and the piston still recalls both");

    // Clear mapping on one divisional leaves the piston on the other.
    send(21, 127);
    send(21, 0);
    proc.midiMap().unbindTarget(mp::MidiTargetKind::PlayerDivisional, mp::playerDivisionalTarget(first, 1));
    send(20, 127);
    send(20, 0);
    MP_CHECK(drawn() == 1 && proc.stopEngaged(stops[0]) != proc.stopEngaged(stops[1]),
             "clearing one manual's mapping leaves the other manual's");

    proc.midiMapFileFor(odf).deleteFile();
    proc.settingsFileFor(odf).deleteFile();
    proc.combinationFileFor(odf).deleteFile();
    dir.deleteRecursively();
  }
};
static SharedDivisionalMessageTest g_sharedDivisionalMessage;
#endif // MP_TEST_HAS_AUDIO

#ifdef MP_TEST_HAS_AUDIO
// A WavPack file's size in memory, from its own header (#219). The
// GrandOrgue demo names its WavPack files ".wav", and the estimate read them
// as plain audio: 212 MB for an organ that loads 1373 MB.
class WavPackShapeTest final : public mp::test::Test {
public:
  WavPackShapeTest() : Test("functional.files.wavpack-shape", Category::Functional) {}
  void run() override {
    const auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-wavpack-shape.wav");
    unsigned char h[32] = {'w', 'v', 'p', 'k'};
    auto put32 = [&](int at, uint32_t v) {
      for (int i = 0; i < 4; ++i) h[at + i] = static_cast<unsigned char>(v >> (8 * i));
    };
    put32(4, 24);
    h[8] = 0x10;
    h[9] = 0x04;                        // version 0x410
    put32(12, 327165);                  // total samples
    put32(20, 22050);                   // samples in this block
    put32(24, 1u | (9u << 23));         // 16-bit, stereo, 44100 Hz
    file.replaceWithData(h, sizeof h);
    mp::SampleLibrary::ShapeJob job;
    job.path = file.getFullPathName().toStdString();
    const auto shape = mp::SampleLibrary::readShape(job);
    MP_CHECK(shape.frames == 327165 && shape.channels == 2 && shape.rate == 44100.0,
             "a WavPack file named .wav is measured from its header, got " + std::to_string(shape.frames) +
                 " frames, " + std::to_string(shape.channels) + " channels");
    h[24] |= 4;                         // MONO_FLAG
    file.replaceWithData(h, sizeof h);
    MP_CHECK(mp::SampleLibrary::readShape(job).channels == 1, "and a mono one as mono");
    file.deleteFile();
  }
};
static WavPackShapeTest g_wavPackShape;

// The size estimate finds a sample in folders spelled in another case than
// the definition's, as the loader does (#591, Burton Berlin on Linux).
class ShapeAnyCaseTest final : public mp::test::Test {
public:
  ShapeAnyCaseTest() : Test("functional.files.shape-any-case", Category::Functional) {}
  void run() override {
    const auto base = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-shape-any-case");
    base.deleteRecursively();
    const auto file = base.getChildFile("Pipes").getChildFile("GO").getChildFile("036-C.wv");
    file.getParentDirectory().createDirectory();
    unsigned char h[32] = {'w', 'v', 'p', 'k'};
    auto put32 = [&](int at, uint32_t v) {
      for (int i = 0; i < 4; ++i) h[at + i] = static_cast<unsigned char>(v >> (8 * i));
    };
    put32(4, 24);
    h[8] = 0x10;
    h[9] = 0x04;                        // version 0x410
    put32(12, 96000);                   // total samples
    put32(20, 22050);                   // samples in this block
    put32(24, 1u | (9u << 23));         // 16-bit, stereo, 44100 Hz
    file.replaceWithData(h, sizeof h);
    mp::SampleLibrary::ShapeJob job;
    job.wavpack = true;
    job.path = base.getChildFile("pipes").getChildFile("go").getChildFile("036-c.wv").getFullPathName().toStdString();
    const auto shape = mp::SampleLibrary::readShape(job);
    MP_CHECK(shape.frames == 96000 && shape.channels == 2,
             "a sample in \"Pipes/GO\" is measured for the definition's \"pipes/go\", got " +
                 std::to_string(shape.frames) + " frames, " + std::to_string(shape.channels) + " channels");
    MP_CHECK(!shape.fromPackage, "and counted as present");
    base.deleteRecursively();
  }
};
static ShapeAnyCaseTest g_shapeAnyCase;
#endif  // MP_TEST_HAS_AUDIO

// A temperament from a Scala file, the format tuning libraries publish.
class ScalaTemperamentTest final : public mp::test::Test {
public:
  ScalaTemperamentTest() : Test("functional.tuning.scala", Category::Functional) {}
  void run() override {
    // Werckmeister III as the Scala archive publishes it: cents and ratios
    // mixed, a comment, and the octave last.
    const std::string werckmeister =
        "! werck3.scl\n"
        "!\n"
        "Andreas Werckmeister's temperament III (the most famous one, 1681)\n"
        " 12\n"
        "!\n"
        " 256/243\n"
        " 192.18000\n"
        " 32/27\n"
        " 390.22500\n"
        " 4/3\n"
        " 1024/729\n"
        " 696.09000\n"
        " 128/81\n"
        " 888.27000\n"
        " 16/9\n"
        " 1092.18000\n"
        " 2/1\n";
    mp::Temperament t;
    std::string why;
    MP_CHECK(mp::parseScala(werckmeister, t, why), "a twelve-note octave scale reads");
    MP_CHECK(t.name.rfind("Andreas Werckmeister", 0) == 0, "named by its description line");
    MP_CHECK(t.centsOffset12.size() == 12 && t.centsOffset12[0] == 0.0, "C is the reference");
    MP_CHECK(std::abs(t.centsOffset12[1] - (1200.0 * std::log2(256.0 / 243.0) - 100.0)) < 1e-9,
             "a ratio becomes cents from equal temperament");
    MP_CHECK(std::abs(t.centsOffset12[7] - (696.09 - 700.0)) < 1e-9,
             "and so does a value written in cents");

    mp::Temperament bad;
    MP_CHECK(!mp::parseScala("Bohlen-Pierce\n 13\n", bad, why) && why.find("12") != std::string::npos,
             "a scale of another size is refused, saying why");
    std::string tritave = "No octave\n 12\n";
    for (int i = 1; i <= 11; ++i) tritave += " " + std::to_string(100 * i) + ".0\n";
    tritave += " 3/1\n";
    MP_CHECK(!mp::parseScala(tritave, bad, why) && why.find("octave") != std::string::npos,
             "and so is one that does not repeat at the octave");
    MP_CHECK(!mp::parseScala("", bad, why), "and an empty file");
  }
};
static ScalaTemperamentTest g_scalaTemperament;

// #1718: a temperament from a Hauptwerk temperament file, the pitch of every
// MIDI note of an 8' stop, read back to cents from C.
class HauptwerkTemperamentTest final : public mp::test::Test {
public:
  HauptwerkTemperamentTest() : Test("functional.tuning.hauptwerk", Category::Functional) {}
  void run() override {
    const auto* werck = mp::findTemperament("Werckmeister III");
    MP_CHECK(werck != nullptr, "the library has Werckmeister III");
    if (werck == nullptr) return;
    // Written at A = 415 Hz, as a file for a Baroque pitch is.
    const double aCents = werck->centsOffset12[9];
    std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<Hauptwerk FileFormat=\"Temperament\" FileFormatVersion=\"2.00\">\n"
        "<ObjectList ObjectType=\"_General\"><_General><Sys_ObjectID>1</Sys_ObjectID>"
        "<Name>Werckmeister III (test)</Name></_General></ObjectList>\n"
        "<ObjectList ObjectType=\"note\">\n";
    for (int n = 0; n < 128; ++n) {
      const double cents = 100.0 * (n - 69) + werck->centsOffset12[static_cast<size_t>(n % 12)] - aCents;
      xml += "<note><MIDINoteNumberOnEightFootStop>" + std::to_string(n) +
             "</MIDINoteNumberOnEightFootStop><PitchHz>" +
             std::to_string(415.0 * std::pow(2.0, cents / 1200.0)) + "</PitchHz></note>\n";
    }
    xml += "</ObjectList>\n</Hauptwerk>\n";

    mp::Temperament t;
    std::string why;
    MP_CHECK(mp::parseHauptwerkTemperament(xml, t, why), "a Hauptwerk temperament file reads: " + why);
    MP_CHECK(t.name == "Werckmeister III (test)", "named by its _General Name");
    MP_CHECK(t.centsOffset12.size() == 12 && t.centsOffset12[0] == 0.0, "C is the reference");
    double worst = 0.0;
    for (size_t i = 0; i < 12 && t.centsOffset12.size() == 12; ++i)
      worst = std::max(worst, std::abs(t.centsOffset12[i] - werck->centsOffset12[i]));
    MP_CHECK(worst < 0.01, "every note matches the library's Werckmeister III, worst " + std::to_string(worst) +
                               " cents, whatever A the file was written at");

    mp::Temperament bad;
    MP_CHECK(!mp::parseHauptwerkTemperament("<Hauptwerk FileFormat=\"Organ\"/>", bad, why) &&
                 why.find("temperament") != std::string::npos,
             "an organ definition is refused, saying why");
    MP_CHECK(!mp::parseHauptwerkTemperament(
                 "<Hauptwerk FileFormat=\"Temperament\"><ObjectList ObjectType=\"note\"><note>"
                 "<MIDINoteNumberOnEightFootStop>60</MIDINoteNumberOnEightFootStop><PitchHz>261.6</PitchHz>"
                 "</note></ObjectList></Hauptwerk>",
                 bad, why),
             "and so is a file missing notes of the octave");
    MP_CHECK(!mp::parseHauptwerkTemperament("not xml", bad, why), "and text that is not XML");
  }
};
static HauptwerkTemperamentTest g_hauptwerkTemperament;
#ifdef MP_TEST_HAS_AUDIO

// #55: a battery speaker sleeps after a few seconds of silence and swallows
// the first notes while it wakes. With the option on, a 20 Hz tone at the
// chosen level runs under everything, so the line is never silent; off, the
// output is untouched.
class SpeakerKeepAliveTest final : public mp::test::Test {
public:
  SpeakerKeepAliveTest() : Test("functional.audio.speaker-keep-alive", Category::Functional) {}
  void run() override {
    mp::MasterpieceProcessor p;
    const auto global = p.globalSettingsFile();
    const bool existed = global.existsAsFile();
    const auto before = existed ? global.loadFileAsString() : juce::String();
    global.getParentDirectory().createDirectory();

    p.prepareToPlay(48000.0, 512);
    auto rmsDb = [&p]() {
      juce::AudioBuffer<float> buf(2, 4800);  // five cycles of 20 Hz
      juce::MidiBuffer midi;
      p.processBlock(buf, midi);
      return juce::Decibels::gainToDecibels(buf.getRMSLevel(0, 0, buf.getNumSamples()), -200.0f);
    };

    MP_CHECK(p.speakerKeepAlive() == 0.0f, "off unless asked for");
    MP_CHECK(rmsDb() < -150.0f, "and then silence stays silence");

    p.setSpeakerKeepAlive(-60.0f);
    const float on = rmsDb();
    // A sine's RMS sits 3 dB under its peak.
    MP_CHECK(std::fabs(on - (-63.0f)) < 0.5f, "on, the tone is there at the level chosen");
    MP_CHECK(global.loadFileAsString().contains("speakerkeepalive -60"),
             "and the choice is kept for next time");

    p.setSpeakerKeepAlive(-20.0f);
    MP_CHECK(p.speakerKeepAlive() == -40.0f, "never louder than -40 dB, whatever is asked");

    p.setSpeakerKeepAlive(0.0f);
    MP_CHECK(rmsDb() < -150.0f, "and off again, nothing is added");
    p.releaseResources();

    if (existed) global.replaceWithText(before);
    else global.deleteFile();
  }
};
static SpeakerKeepAliveTest g_speakerKeepAlive;

// The update check: versions compared part by part, at most once a day, and
// off for good once the player says so.
class UpdateCheckTest final : public mp::test::Test {
public:
  UpdateCheckTest() : Test("functional.settings.update-check", Category::Functional) {}
  void run() override {
    using mp::ui::isNewerVersion;
    MP_CHECK(isNewerVersion("0.8.1", "0.8.0") && isNewerVersion("0.10.0", "0.9.2") &&
                 isNewerVersion("1.0", "0.99.9") && isNewerVersion("0.8.0.1", "0.8.0"),
             "a higher number in any place is newer");
    MP_CHECK(!isNewerVersion("0.8.0", "0.8.0") && !isNewerVersion("0.7.12", "0.8.0") &&
                 !isNewerVersion("0.8", "0.8.0"),
             "the same version, or an older one, is not");

    // The answer: GitHub's release record, named by its tag, or a plain number.
    using mp::ui::versionFromAnswer;
    MP_CHECK(versionFromAnswer("{\"url\":\"x\",\"tag_name\":\"v0.9.0\",\"name\":\"0.9.0\",\"assets\":[]}") == "0.9.0",
             "the release record gives the tag's number, got " +
                 versionFromAnswer("{\"tag_name\":\"v0.9.0\"}").toStdString());
    MP_CHECK(versionFromAnswer("0.8.1\n") == "0.8.1" && versionFromAnswer("{\"tag_name\":\"0.8.2\"}") == "0.8.2",
             "a plain number, and a tag without its v, are read as they are");
    MP_CHECK(versionFromAnswer("<html><body>Sign in to the network</body></html>").isEmpty() &&
                 versionFromAnswer("{\"message\":\"API rate limit exceeded\"}").isEmpty() &&
                 versionFromAnswer("{\"tag_name\":\"nightly\"}").isEmpty() && versionFromAnswer("").isEmpty(),
             "a portal's page, a refusal, a tag that is not a version, and nothing, give nothing");

    const juce::File global = mp::dataFolder().getChildFile("settings.mpglobal");
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.updateCheckEnabled(), "the check is on out of the box");
      proc.markUpdateChecked();
      MP_CHECK(!proc.updateCheckDue(), "and done once a day: not again straight after");
      proc.setUpdateCheckEnabled(false);
    }
    {
      mp::MasterpieceProcessor proc;  // the next start
      proc.loadGlobalDefaults();
      MP_CHECK(!proc.updateCheckEnabled() && !proc.updateCheckDue(), "turned off, it stays off");
    }
    if (had) global.replaceWithText(before);
    else global.deleteFile();
  }
};
static UpdateCheckTest g_updateCheck;

// The metronome's tempo, beats and level are kept (#397).
class MetronomeKeptTest final : public mp::test::Test {
public:
  MetronomeKeptTest() : Test("functional.settings.metronome-kept", Category::Functional) {}
  void run() override {
    const juce::File global = mp::dataFolder().getChildFile("settings.mpglobal");
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();
    {
      mp::MasterpieceProcessor proc;
      proc.metronome().setTempo(72.0);
      proc.metronome().setBeatsPerBar(3);
      proc.metronome().setLevel(0.25f);
      proc.rememberMetronome();
    }
    {
      mp::MasterpieceProcessor proc;  // the next start
      proc.loadGlobalDefaults();
      MP_CHECK(proc.metronome().tempo() == 72.0 && proc.metronome().beatsPerBar() == 3 &&
                   std::abs(proc.metronome().level() - 0.25f) < 0.01f,
               "the metronome comes back as it was left");
      MP_CHECK(!proc.metronome().enabled(), "and silent");
    }
    if (had) global.replaceWithText(before);
    else global.deleteFile();
  }
};
static MetronomeKeptTest g_metronomeKept;

// A save on a full disk leaves the settings as they were (#519). It needs a
// small file system of its own to fill, named by MP_FULL_DISK_DIR (a tmpfs
// of a few megabytes); without one the test has nothing to fill and passes.
class FullDiskSettingsTest final : public mp::test::Test {
public:
  FullDiskSettingsTest() : Test("functional.settings.full-disk", Category::Functional) {}
  void run() override {
    const juce::String dir = juce::SystemStats::getEnvironmentVariable("MP_FULL_DISK_DIR", {});
    if (dir.isEmpty()) return;
    const juce::File disk(dir);
    const juce::File data = disk.getChildFile("data");
    const juce::File filler = disk.getChildFile("filler");
    data.deleteRecursively();
    filler.deleteFile();
    MP_CHECK(data.createDirectory(), "the settings folder is made on the small disk");
    const juce::File previous = mp::dataFolder();
    mp::setDataFolder(data);
    {
      mp::MasterpieceProcessor proc;
      proc.metronome().setTempo(72.0);
      proc.rememberMetronome();
      const juce::File global = proc.globalSettingsFile();
      const juce::String saved = global.loadFileAsString();
      MP_CHECK(saved.contains("Masterpiece defaults"), "the settings are saved while there is room");
      // Every byte taken, as the reporter's cache took them.
      if (std::FILE* fp = std::fopen(filler.getFullPathName().toRawUTF8(), "wb"); fp != nullptr) {
        std::setvbuf(fp, nullptr, _IONBF, 0);
        std::vector<char> block(1 << 20, 'x');
        for (size_t n = block.size(); n > 0; n /= 2)
          while (std::fwrite(block.data(), 1, n, fp) == n) {
          }
        std::fclose(fp);
      }
      proc.metronome().setTempo(96.0);
      proc.rememberMetronome();
      const juce::String after = global.loadFileAsString();
      juce::Array<juce::File> left;
      global.getParentDirectory().findChildFiles(left, juce::File::findFiles, false, "*");
      filler.deleteFile();
      MP_CHECK(after == saved, "a save on a full disk leaves the settings as they were: " +
                                   std::to_string(after.length()) + " of " + std::to_string(saved.length()) +
                                   " characters");
      MP_CHECK(left.size() == 1, "and leaves no part-written file beside them: " + std::to_string(left.size()));
    }
    mp::setDataFolder(previous);
    data.deleteRecursively();
  }
};
static FullDiskSettingsTest g_fullDiskSettings;


// "This computer only" on the Remote tab is kept for the next start, and off
// out of the box.
class RemoteLocalKeptTest final : public mp::test::Test {
public:
  RemoteLocalKeptTest() : Test("functional.settings.remote-local-kept", Category::Functional) {}
  void run() override {
    const juce::File global = mp::dataFolder().getChildFile("settings.mpglobal");
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(!mp::MasterpieceProcessor::RemoteSettings{}.thisComputerOnly, "off out of the box");
      auto s = proc.remoteSettings();
      s.thisComputerOnly = true;
      s.port = 18123;
      proc.setRemoteSettings(s);
    }
    {
      mp::MasterpieceProcessor proc;  // the next start
      proc.loadGlobalDefaults();
      MP_CHECK(proc.remoteSettings().thisComputerOnly && proc.remoteSettings().port == 18123,
               "turned on, it comes back on with the port beside it");
    }
    if (had) global.replaceWithText(before);
    else global.deleteFile();
  }
};
static RemoteLocalKeptTest g_remoteLocalKept;

// A console lights its combination buttons too: the player's general that was
// recalled last, and Set while it is held (#565). A pad learned for them is
// lit and put out as the program moves, with no sends set up.
class MidiPistonLampsTest final : public mp::test::Test {
public:
  MidiPistonLampsTest() : Test("functional.midi.piston-lamps", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    const juce::File global = mp::dataFolder().getChildFile("settings.mpglobal");
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();
    // General pistons are the console's, saved in its own map for every organ:
    // left there, keys 40 and 41 would play no pipe in the tests after this.
    PlayerPistonsProcessorTest::Keep keepConsoleMap(mp::MasterpieceProcessor::consoleMidiFile());
    {
      mp::MasterpieceProcessor proc;
      proc.loadOrgan(odf, 0, false);
      proc.prepareToPlay(48000.0, 256);
      PlayerPistonsProcessorTest::Keep keepCombinations(proc.combinationFileFor(odf));
      const juce::File map = proc.midiMapFileFor(odf);
      const bool hadMap = map.existsAsFile();
      const juce::String mapBefore = hadMap ? map.loadFileAsString() : juce::String();
      std::vector<juce::MidiMessage> sent;
      proc.outgoingProbe = [&sent](const juce::MidiBuffer& b) {
        for (const auto meta : b) sent.push_back(meta.getMessage());
      };
      juce::AudioBuffer<float> buf(2, 256);
      auto blocks = [&](int n) {
        for (int i = 0; i < n; ++i) {
          juce::MidiBuffer m;
          buf.clear();
          proc.processBlock(buf, m);
        }
      };
      // The last message for a pad: 1 lit, 0 out, -1 none.
      auto note = [&sent](int number) {
        int state = -1;
        for (const auto& m : sent)
          if (m.getChannel() == 1 && m.getNoteNumber() == number && (m.isNoteOn() || m.isNoteOff()))
            state = m.isNoteOn() && m.getVelocity() > 0 ? 1 : 0;
        return state;
      };
      auto controller = [&sent](int number) {
        int state = -1;
        for (const auto& m : sent)
          if (m.isController() && m.getChannel() == 1 && m.getControllerNumber() == number)
            state = m.getControllerValue() > 0 ? 1 : 0;
        return state;
      };
      auto bind = [&proc](mp::MidiTargetKind kind, mp::Id id, mp::MidiSourceKind source, int number) {
        mp::MidiBinding b;
        b.source.kind = source;
        b.source.channel = 1;
        b.source.number = number;
        b.targetKind = kind;
        b.targetId = id;
        proc.setObjectBindings(kind, id, {b});
      };
      bind(mp::MidiTargetKind::PlayerGeneral, 1, mp::MidiSourceKind::Note, 40);
      bind(mp::MidiTargetKind::PlayerGeneral, 2, mp::MidiSourceKind::Note, 41);
      bind(mp::MidiTargetKind::Setter, 0, mp::MidiSourceKind::ControlChange, 30);

      blocks(2);
      MP_CHECK(sent.empty(), "with feedback off, no lamps");
      proc.setMidiFeedbackEnabled(true);
      blocks(2);
      MP_CHECK(note(40) == 0 && note(41) == 0 && controller(30) == 0,
               "feedback on: every lamp sent, all out: " + std::to_string(sent.size()) + " message(s)");

      sent.clear();
      blocks(2);
      MP_CHECK(sent.empty(), "and sent once");

      proc.setCaptureMode(true);
      blocks(2);
      MP_CHECK(controller(30) == 1, "Set held: its lamp lit");
      proc.setSwitchEngaged(1101, true);
      proc.pressGeneral(1);
      proc.setCaptureMode(false);
      proc.setSwitchEngaged(1101, false);
      blocks(2);
      MP_CHECK(controller(30) == 0, "Set let go: out");

      sent.clear();
      proc.pressGeneral(1);
      blocks(2);
      MP_CHECK(note(40) == 1 && note(41) == -1, "general 1 recalled: its lamp alone lit");

      sent.clear();
      proc.setSwitchEngaged(1101, false);
      proc.setSwitchEngaged(1101, true);
      blocks(2);
      MP_CHECK(note(40) == 0, "a stop moved by hand: the general's lamp goes out");

      sent.clear();
      proc.loadOrgan(odf, 0, false);
      blocks(2);
      MP_CHECK(note(40) == 0 && note(41) == 0 && controller(30) == 0,
               "after a load, every lamp again: " + std::to_string(sent.size()) + " message(s)");

      proc.outgoingProbe = nullptr;
      proc.releaseResources();
      proc.settingsFileFor(odf).deleteFile();
      if (hadMap) map.replaceWithText(mapBefore);
      else map.deleteFile();
    }
    if (had) global.replaceWithText(before);
    else global.deleteFile();
  }
};
static MidiPistonLampsTest g_midiPistonLamps;
#endif  // MP_TEST_HAS_AUDIO
