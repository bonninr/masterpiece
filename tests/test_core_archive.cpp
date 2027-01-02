#include "test_core.h"
#include "TestPackage.h"

#ifdef MP_TEST_HAS_AUDIO
#endif
#ifdef MP_TEST_HAS_DSP
#ifdef MP_TEST_HAS_AUDIO
// The memory settings a fresh installation starts with, and whether the one
// that costs audible quality survives being saved and read back.
//
// Stereo is the default and is meant to stay that way. Mono halves the
// footprint by discarding the recording's stereo image, which is the sort of
// regression nobody reports as a bug: the organ still loads and still plays,
// it is just flat. The same goes for the resident format -- 32-bit float is
// what the samples decode to, and anything else is a decision.
class MemoryDefaultsTest final : public mp::test::Test {
public:
  MemoryDefaultsTest()
    : Test("functional.samples.memory-defaults", Category::Functional) {}

  void run() override {
    mp::SampleLibrary lib;

    // What a fresh installation gets, before any settings file exists.
    MP_CHECK(!lib.loadMono(), "stereo by default");
    MP_CHECK(lib.storage() == mp::SampleStorage::Int24,
             "24-bit by default, which is what the sample sets are");
    MP_CHECK(!lib.streamReleases(), "release tails held by default");

    // Sample data is kept at whatever rate it was recorded at unless asked
    // otherwise. Converting is a real conversion -- nothing above the
    // target's Nyquist survives it -- so it is never the thing that happens
    // because nobody chose.
    MP_CHECK(lib.loadSampleRate() == 0.0, "recorded rate kept by default");
    lib.setLoadSampleRate(48000.0);
    MP_CHECK(lib.loadSampleRate() == 48000.0, "a rate can be asked for");
    lib.setLoadSampleRate(-1.0);
    MP_CHECK(lib.loadSampleRate() == 0.0, "a nonsense rate means 'as recorded'");
    lib.setLoadSampleRate(0.0);

    // And that the channel fold is a real setting rather than one direction
    // only: it was writable long before anything persisted it.
    lib.setLoadMono(true);
    MP_CHECK(lib.loadMono(), "mono can be turned on");
    lib.setLoadMono(false);
    MP_CHECK(!lib.loadMono(), "and back off again");

    // 24-bit residency is only worth defaulting to if it is exact. The
    // loader multiplies the decoded float by 8388608 and rounds, which
    // recovers a 24-bit source integer precisely; this checks the storage
    // type carries it back unchanged, rails included.
    for (int v : {-8388608, -8388607, -65536, -257, -1, 0, 1, 257, 65536,
                  4194304, 8388606, 8388607}) {
      mp::Pcm24 p{};
      p.b[0] = static_cast<unsigned char>(v & 0xFF);
      p.b[1] = static_cast<unsigned char>((v >> 8) & 0xFF);
      p.b[2] = static_cast<unsigned char>((v >> 16) & 0xFF);
      MP_CHECK(static_cast<float>(p) == static_cast<float>(v),
               "24-bit storage round-trips exactly");
    }

    // The enum has exactly the widths that survived measurement. An
    // 8-bit member was built and withdrawn -- it held about 32 dB of signal
    // to quantisation noise against 16-bit's 78 -- so this pins the list
    // rather than letting it quietly grow a third member again. A width
    // added later goes at the END: the ordinal is written into the sample
    // cache's fingerprint.
    MP_CHECK(static_cast<int>(mp::SampleStorage::Float32) == 0 &&
                 static_cast<int>(mp::SampleStorage::Int24) == 1 &&
                 static_cast<int>(mp::SampleStorage::Int16) == 2 &&
                 static_cast<int>(mp::SampleStorage::Int20) == 3,
             "four resident formats, in the order the tests assume");
  }
};

// The licence mark is a number, the licence a file needs, and 0 is none.
// St. Maximin writes 1 on its releases and 2440 on its attacks; read as a yes
// or no, 2440 was neither, so its attacks loaded without the licence and its
// releases waited for it.
class LicenceNumberTest final : public mp::test::Test {
public:
  LicenceNumberTest() : Test("functional.samples.licence-number", Category::Functional) {}
  void run() override {
    const auto base = juce::File(juce::String(MP_TEST_FIXTURES_DIR) + "/edge.encrypted.Organ_Hauptwerk_xml")
                          .loadFileAsString()
                          .replace("036-C.hbw", "036-C.wav");
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_licence_number");
    root.deleteRecursively();
    root.createDirectory();
    auto marked = [&](const juce::String& value, bool& licensed, bool& organ) {
      const juce::String mark = "<LicenceSerialNumRequiredForSampleFile>1<";
      const int at = base.indexOf(mark);
      const juce::String xml = base.substring(0, at) + "<LicenceSerialNumRequiredForSampleFile>" + value + "<" +
                               base.substring(at + mark.length());
      const auto odf = root.getChildFile("number.Organ_Hauptwerk_xml");
      odf.replaceWithText(xml);
      mp::OdfLoader loader;
      mp::OdfLoader::Options opts;
      mp::OrganModel m;
      mp::OdfDiagnostics d;
      if (!loader.load(odf.getFullPathName().toStdString(), opts, m, d)) return false;
      for (const auto& [id, ref] : m.samples)
        if (ref.fileName == "036-C.wav") licensed = ref.licenceRequired;
      organ = m.hasLicensedSamples;
      return true;
    };
    bool licensed = false, organ = false;
    MP_CHECK(marked("2440", licensed, organ) && licensed && organ, "licence 2440 needs a licence");
    MP_CHECK(marked("1", licensed, organ) && licensed && organ, "licence 1 needs a licence");
    MP_CHECK(marked("2.44e3", licensed, organ) && licensed, "a number in scientific notation is read as a number");
    MP_CHECK(marked("Y", licensed, organ) && licensed, "Y needs a licence");
    licensed = true;
    MP_CHECK(marked("0", licensed, organ) && !licensed && !organ, "0 needs none, and the organ asks for none");
    licensed = true;
    MP_CHECK(marked("N", licensed, organ) && !licensed, "N needs none");
    root.deleteRecursively();
  }
};
#endif

#ifdef MP_TEST_HAS_AUDIO
static LicenceNumberTest g_licenceNumber;
static MemoryDefaultsTest g_memoryDefaults;
#endif

#ifdef MP_TEST_HAS_AUDIO
#endif
#endif

// A console draws its manuals as keyboards of their own. The drawn one stands
// for the keyboard the player plays -- whichever way the unison key flow runs
// between them -- and a coupler does not make one keyboard stand for another.
// This is what lets a drawn manual light on the channel the player gave the
// real one (issue #33: Manual I moved to channel 1 lit the drawn pedalboard).
class DrawnKeyboardInputTest final : public mp::test::Test {
public:
  DrawnKeyboardInputTest()
    : Test("functional.keyflow.drawn-keyboard-input", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    auto keyboard = [&m](mp::Id id, int code, bool input) {
      mp::Keyboard k;
      k.keyboardId = id;
      k.assignmentCode = code;
      k.accessibleForInput = input;
      m.keyboards[id] = k;
    };
    keyboard(1, 1, true);   // pedal, played
    keyboard(2, 2, true);   // manual I, played
    keyboard(11, 0, false); // drawn pedal, fed by the played one
    keyboard(12, 0, false); // drawn manual I, which feeds the played one
    auto toKeyboard = [&m](int from, int to, mp::Id condition) {
      mp::KeyAction a;
      a.sourceKeyboard = from;
      a.destIsKeyboard = true;
      a.destKeyboard = to;
      a.conditionSwitchId = condition;
      a.actionType = 1;
      m.keyActions.push_back(a);
    };
    toKeyboard(1, 11, 0);
    toKeyboard(12, 2, 0);
    toKeyboard(2, 11, 900); // manual I to pedal: a coupler, not the same keyboard
    mp::CouplerMatrix flow;
    flow.reset(m);
    MP_CHECK(flow.inputKeyboardFor(1) == 1 && flow.inputKeyboardFor(2) == 2,
             "a played keyboard stands for itself");
    MP_CHECK(flow.inputKeyboardFor(11) == 1, "the drawn pedal is the pedal, fed from it");
    MP_CHECK(flow.inputKeyboardFor(12) == 2, "the drawn manual is manual I, feeding it");
    MP_CHECK(flow.midiKeyboardFor(11) == 1, "MIDI taught on a picture the pedal moves is the pedal's");
    MP_CHECK(flow.midiKeyboardFor(12) == 12 && flow.midiKeyboardFor(2) == 2,
             "a drawn manual that plays manual I keeps its own, as every played one does");
  }
};
static DrawnKeyboardInputTest g_drawnKeyboardInput;
// A damaged definition with counts of two billion: the conversion ends at
// once and reads at most 999 of each item, the most GrandOrgue numbers.
class GrandOrgueHostileCountsTest final : public mp::test::Test {
public:
  GrandOrgueHostileCountsTest() : Test("functional.grandorgue.hostile-counts", Category::Functional) {}
  void run() override {
    const std::string big = "2147483647";
    const std::string organ =
        "[Organ]\nChurchName=Test\nHasPedals=N\nNumberOfManuals=1\n"
        "NumberOfWindchestGroups=1\nNumberOfRanks=1\nNumberOfGenerals=" + big + "\nNumberOfSwitches=" + big + "\n"
        "[WindchestGroup001]\nName=Main\nNumberOfEnclosures=" + big + "\nNumberOfTremulants=" + big + "\n"
        "[Rank001]\nName=Principal 8\nFirstMidiNoteNumber=36\nNumberOfLogicalPipes=" + big + "\n"
        "WindchestGroup=1\nPipe001=P8.wav\nPipe001AttackCount=" + big + "\nPipe001ReleaseCount=" + big + "\n"
        "[Manual001]\nName=Great\nNumberOfLogicalKeys=" + big + "\nFirstAccessibleKeyMIDINoteNumber=36\n"
        "NumberOfAccessibleKeys=" + big + "\nNumberOfStops=1\nStop001=1\nNumberOfCouplers=" + big + "\n"
        "DisplayKeys=" + big + "\nDisplayKey001Note=-7\n"
        "[Stop001]\nName=Principal 8\nNumberOfRanks=1\nRank001=1\n"
        "FirstAccessiblePipeLogicalKeyNumber=1\nNumberOfAccessiblePipes=" + big + "\n";
    const auto start = std::chrono::steady_clock::now();
    const mp::GrandOrgueImportReport rep = mp::convertGrandOrgueText(organ);
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    MP_CHECK(s < 30.0, "the conversion took " + std::to_string(s) + " s");
    (void) rep;
  }
};
static GrandOrgueHostileCountsTest g_grandOrgueHostileCounts;
// An organ of synthetic stops has no samples (D#1757): it is refused with the
// reason, and one rank with a pipe of its own still loads.
class GrandOrgueSyntheticOrganTest : public mp::test::Test {
public:
  GrandOrgueSyntheticOrganTest() : Test("functional.grandorgue.synthetic-organ", Category::Functional) {}
  void run() override {
    const std::string head =
        "[Organ]\nChurchName=Synthetic\nNumberOfManuals=1\nHasPedals=N\nNumberOfRanks=1\nNumberOfWindchestGroups=1\n"
        "[WindchestGroup001]\nName=Main\n"
        "[Rank001]\nName=Prestant 8\nStopType=Principal\nFirstMidiNoteNumber=36\nNumberOfLogicalPipes=1\nWindchestGroup=1\n";
    const auto synthetic = mp::convertGrandOrgueText(head);
    MP_CHECK(!synthetic.ok && synthetic.error.find("synthetic stops") != std::string::npos,
             "an organ of synthetic stops is refused, with the reason");
    MP_CHECK(mp::convertGrandOrgueText(head, "", true).ok, "its name still reads for the list of organs");
    MP_CHECK(mp::convertGrandOrgueText(head + "Pipe001=P/036.wav\n").ok, "with a pipe of its own it converts");
  }
};
static GrandOrgueSyntheticOrganTest g_grandOrgueSyntheticOrgan;

// #314: the GrandOrgue demo names all six of its generals "1", and the
// panels listed six pistons called 1. A name shared by several generals is
// replaced by the general's number; a name of its own is kept.
class GrandOrgueGeneralNamesTest final : public mp::test::Test {
public:
  GrandOrgueGeneralNamesTest() : Test("functional.grandorgue.general-names", Category::Functional) {}
  void run() override {
    const std::string organ =
        "[Organ]\nChurchName=Test\nHasPedals=N\nNumberOfManuals=1\n"
        "NumberOfWindchestGroups=1\nNumberOfRanks=1\nNumberOfGenerals=3\n"
        "[WindchestGroup001]\nName=Main\n"
        "[Rank001]\nName=Principal 8\nFirstMidiNoteNumber=36\nNumberOfLogicalPipes=1\n"
        "WindchestGroup=1\nPipe001=P8.wav\n"
        "[Manual001]\nName=Great\nNumberOfLogicalKeys=1\nFirstAccessibleKeyMIDINoteNumber=36\n"
        "NumberOfAccessibleKeys=1\nNumberOfStops=1\nStop001=1\n"
        "[Stop001]\nName=Principal 8\nNumberOfRanks=1\nRank001=1\n"
        "FirstAccessiblePipeLogicalKeyNumber=1\nNumberOfAccessiblePipes=1\n"
        "[General001]\nName=1\nNumberOfStops=1\nStopManual001=1\nStopNumber001=1\n"
        "[General002]\nName=1\nNumberOfStops=0\n"
        "[General003]\nName=Tutti\nNumberOfStops=1\nStopManual001=1\nStopNumber001=1\n";
    const mp::GrandOrgueImportReport rep = mp::convertGrandOrgueText(organ);
    MP_CHECK(rep.ok, "conversion failed: " + rep.error);
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(rep.xml, "test.organ", o, m, d), "converted definition must load");
    std::set<std::string> names;
    for (const auto& [id, sw] : m.switches) names.insert(sw.name);
    MP_CHECK(names.count("General 1") && names.count("General 2"),
             "two generals both named 1 are named by number");
    MP_CHECK(names.count("Tutti"), "a general with a name of its own keeps it");
    MP_CHECK(!names.count("1"), "and no piston is called 1");
  }
};
static GrandOrgueGeneralNamesTest g_grandOrgueGeneralNames;
// A GrandOrgue definition, converted in memory and loaded like any other:
// the manuals become keyboards with their divisions, a stop that carries its
// own pipes becomes a rank, a coupler keys the other division, and the
// enclosure and tremulant reach the pipes on their windchest group.
class GrandOrgueImportTest final : public mp::test::Test {
public:
  GrandOrgueImportTest()
    : Test("functional.odf.grandorgue-import", Category::Functional) {}
  void run() override {
    const std::string organ =
        "\xEF\xBB\xBF; a comment\r\n"
        "[Organ]\r\nChurchName=Test Church\r\nHasPedals=Y\r\n"
        "NumberOfManuals=1\r\nNumberOfEnclosures=1\r\nNumberOfTremulants=1\r\n"
        "NumberOfWindchestGroups=1\r\nNumberOfRanks=1\r\n"
        "[Enclosure001]\r\nName=Swell\r\nAmpMinimumLevel=10\r\n"
        "[Tremulant001]\r\nName=Trem\r\nPeriod=200\r\nAmpModDepth=18\r\n"
        "[WindchestGroup001]\r\nName=Main\r\nNumberOfEnclosures=1\r\nEnclosure001=1\r\n"
        "NumberOfTremulants=1\r\nTremulant001=1\r\n"
        "[Rank001]\r\nName=Principal 8\r\nFirstMidiNoteNumber=36\r\nNumberOfLogicalPipes=3\r\n"
        "WindchestGroup=1\r\nPipe001=P8\036.wav\r\nPipe002=DUMMY\r\nPipe003=P8\038.wav\r\n"
        "[Manual000]\r\nName=Pedal\r\nNumberOfLogicalKeys=3\r\nFirstAccessibleKeyMIDINoteNumber=36\r\n"
        "NumberOfAccessibleKeys=3\r\nNumberOfStops=2\r\nStop001=1\r\nStop002=3\r\n"
        "[Manual001]\r\nname=Great\r\nNumberOfLogicalKeys=3\r\nFirstAccessibleKeyMIDINoteNumber=36\r\n"
        "NumberOfAccessibleKeys=3\r\nNumberOfStops=1\r\nStop001=2\r\n"
        "NumberOfCouplers=1\r\nCoupler001=1\r\n"
        "[Stop001]\r\nName=Subbass 16\r\nNumberOfLogicalPipes=2\r\nNumberOfAccessiblePipes=2\r\n"
        "FirstAccessiblePipeLogicalKeyNumber=1\r\nWindchestGroup=1\r\nHarmonicNumber=4\r\n"
        "Pipe001=S16\036.wav\r\nPipe002=S16\037.wav\r\n"
        "[Stop003]\r\nName=Borrowed\r\nNumberOfLogicalPipes=2\r\nNumberOfAccessiblePipes=2\r\n"
        "FirstAccessiblePipeLogicalKeyNumber=1\r\nPipe001=REF:001:001:002\r\nPipe002=REF:001:001:003\r\n"
        "[Stop002]\r\nName=Principal 8\r\nNumberOfRanks=1\r\nRank001=1\r\n"
        "FirstAccessiblePipeLogicalKeyNumber=1\r\nNumberOfAccessiblePipes=3\r\n"
        "[Coupler001]\r\nName=Great to Pedal\r\nDestinationManual=0\r\n";
    const mp::GrandOrgueImportReport rep = mp::convertGrandOrgueText(organ);
    MP_CHECK(rep.ok, "conversion failed: " + rep.error);

    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(rep.xml, "test.organ", o, m, d),
             "converted definition must load");
    MP_CHECK(m.keyboards.size() == 2 && m.divisions.size() == 2,
             "pedal and one manual make two keyboards and two divisions");
    MP_CHECK(m.ranks.count(1001) && m.ranks.at(1001).pipes.size() == 2,
             "the explicit rank has two pipes; the DUMMY one is skipped");
    MP_CHECK(m.ranks.count(5001) && m.ranks.at(5001).pipes.size() == 2,
             "a stop with its own pipes becomes a rank");
    // A borrowed pipe takes its own slot: pedal key 36 plays the rank's
    // pipe 2, but it is the borrowing stop's first pipe. (The rank's pipe 2
    // is DUMMY, so only the second borrowed pipe exists.)
    MP_CHECK(m.ranks.count(5003) && m.ranks.at(5003).pipes.size() == 1 &&
                 m.ranks.at(5003).pipes[0].midiNote == 37,
             "a REF pipe sits in the slot it is written in");
    MP_CHECK(m.stops.count(2002) && m.stops.at(2002).ranks.size() == 1 &&
                 m.stops.at(2002).ranks[0].rankId == 1001,
             "the Great stop draws the rank");
    bool coupled = false;
    for (const auto& ka : m.keyActions)
      if (ka.conditionSwitchId == 4001 && ka.destDivision == 1) coupled = true;
    MP_CHECK(coupled, "the coupler keys the pedal division under its switch");
    bool allAligned = true;
    size_t releases = 0;
    for (const auto& [id, rank] : m.ranks)
      for (const auto& pipe : rank.pipes)
        for (const auto& layer : pipe.layers)
          for (const auto& r : layer.releases) {
            ++releases;
            allAligned = allAligned && r.phaseAlign;
          }
    MP_CHECK(releases > 0 && allAligned,
             "every release starts in phase with its attack, as GrandOrgue plays it (#525)");
    MP_CHECK(m.pipeEnclosure.size() == 5, "every pipe on the chest is enclosed, borrowed ones too");
    MP_CHECK(m.tremulantPipes.size() == 5, "every pipe on the chest is tremulated, borrowed ones too");
    MP_CHECK(m.tremulants.count(101) &&
                 std::abs(m.tremulants.at(101).engagedHz - 5.0) < 1e-9,
             "a 200 ms period is 5 Hz");
    // Same text, same organ; different text, different organ.
    MP_CHECK(mp::convertGrandOrgueText(organ).xml == rep.xml,
             "conversion is deterministic");
    MP_CHECK(mp::convertGrandOrgueText(organ + "; changed\r\n").xml != rep.xml,
             "the organ id follows the file");
    MP_CHECK(!mp::convertGrandOrgueText("[Stop001]\nName=x\n").ok,
             "a file with no [Organ] is refused");
  }
};
static GrandOrgueImportTest g_grandOrgueImport;
// #865: a player's MIDI settings from GrandOrgue's settings file for the same
// organ. Each section names the object of the .organ file it belongs to; the
// events with a binding here are taken, the others counted and left out, and
// objects the file does not name keep their own bindings.
class GrandOrgueMidiImportTest final : public mp::test::Test {
public:
  GrandOrgueMidiImportTest() : Test("functional.midi.grandorgue-import", Category::Functional) {}
  void run() override {
    const std::string organ =
        "[Organ]\nChurchName=Test\nHasPedals=N\nNumberOfManuals=1\nNumberOfEnclosures=1\n"
        "NumberOfWindchestGroups=1\nNumberOfRanks=1\nNumberOfGenerals=2\n"
        "[Enclosure001]\nName=Swell\n"
        "[WindchestGroup001]\nName=Main\n"
        "[Rank001]\nName=Principal 8\nFirstMidiNoteNumber=36\nNumberOfLogicalPipes=1\n"
        "WindchestGroup=1\nPipe001=P8.wav\n"
        "[Manual001]\nName=Great\nNumberOfLogicalKeys=1\nFirstAccessibleKeyMIDINoteNumber=36\n"
        "NumberOfAccessibleKeys=1\nNumberOfStops=2\nStop001=1\nStop002=2\n"
        "[Stop001]\nName=Principal 8\nNumberOfRanks=1\nRank001=1\n"
        "FirstAccessiblePipeLogicalKeyNumber=1\nNumberOfAccessiblePipes=1\n"
        "[Stop002]\nName=Octave 4\nNumberOfRanks=1\nRank001=1\n"
        "FirstAccessiblePipeLogicalKeyNumber=1\nNumberOfAccessiblePipes=1\n"
        "[General001]\nName=Tutti\nNumberOfStops=1\nStopManual001=1\nStopNumber001=1\n"
        "[General002]\nName=Piano\nNumberOfStops=0\n";
    const mp::GrandOrgueImportReport rep = mp::convertGrandOrgueText(organ);
    MP_CHECK(rep.ok, "conversion failed: " + rep.error);
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(rep.xml, "test.organ", o, m, d), "converted definition must load");
    MP_CHECK(m.grandOrgueObjects.count("stop001") && m.grandOrgueObjects.count("manual001") &&
                 m.grandOrgueObjects.count("enclosure001") && m.grandOrgueObjects.count("general002"),
             "the import records the object each section became");
    const mp::Id principal = m.grandOrgueObjects.at("stop001").id;
    const mp::Id octave = m.grandOrgueObjects.at("stop002").id;
    const mp::Id great = m.grandOrgueObjects.at("manual001").id;
    const mp::Id swell = m.grandOrgueObjects.at("enclosure001").id;
    const mp::Id piano = m.grandOrgueObjects.at("general002").id;

    mp::MidiMap map;
    map.devices().claim("Arduino Leonardo");
    // A binding the file replaces, and one it leaves alone.
    mp::MidiBinding old;
    old.source = {mp::MidiSourceKind::Note, 1, 60, 0};
    old.targetKind = mp::MidiTargetKind::Switch;
    old.targetId = principal;
    map.bind(old);
    mp::MidiBinding kept;
    kept.source = {mp::MidiSourceKind::Note, 1, 61, 0};
    kept.targetKind = mp::MidiTargetKind::Switch;
    kept.targetId = octave;
    map.bind(kept);

    // As GrandOrgue writes it: a byte-order mark, sorted keys, CR LF.
    const std::string cmb =
        "\xEF\xBB\xBF[Enclosure001]\r\nMIDIChannel001=1\r\nMIDIDevice001=Somewhere Else 20:0\r\n"
        "MIDIEventType001=ControlChange\r\nMIDIKey001=7\r\nMIDILowerLimit001=127\r\n"
        "MIDIUpperLimit001=0\r\nNumberOfMIDIEvents=1\r\n"
        "[General002]\r\nMIDIChannel001=3\r\nMIDIEventType001=ProgramChange\r\nMIDIKey001=5\r\n"
        "NumberOfMIDIEvents=1\r\n"
        "[Manual001]\r\nMIDIChannel001=2\r\nMIDIDevice001=Origin61 CA3DC798:0\r\n"
        "MIDIEventType001=Note\r\nMIDIKeyShift001=-12\r\nMIDILowerKey001=36\r\n"
        "MIDILowerLimit001=1\r\nMIDIUpperKey001=96\r\nMIDIUpperLimit001=127\r\nNumberOfMIDIEvents=1\r\n"
        "[Organ]\r\nChurchName=Test\r\n"
        "[Stop001]\r\nMIDIChannel001=2\r\nMIDIChannel002=2\r\nMIDIChannel003=2\r\n"
        "MIDIDevice001=winmm: Arduino Leonardo\r\nMIDIEventType001=Note\r\nMIDIEventType002=Note\r\n"
        "MIDIEventType003=ControlChangeFixed\r\nMIDIKey001=90\r\nMIDIKey002=90\r\nMIDIKey003=20\r\n"
        "MIDILowerLimit001=0\r\nMIDILowerLimit002=127\r\nMIDIUpperLimit001=1\r\nMIDIUpperLimit002=1\r\n"
        "MIDISendChannel001=2\r\nMIDISendEventType001=Note\r\nMIDISendHighValue001=127\r\n"
        "MIDISendKey001=90\r\nMIDISendLowValue001=0\r\nNumberOfMIDIEvents=3\r\n"
        "NumberOfMIDISendEvents=1\r\nShortcutKey=65\r\n"
        "[Stop099]\r\nMIDIEventType001=Note\r\nMIDIKey001=1\r\nNumberOfMIDIEvents=1\r\n";
    const mp::GrandOrgueMidiReport r = mp::importGrandOrgueMidi(cmb, m, map);
    MP_CHECK(r.ok && r.organName == "Test", "a GrandOrgue settings file, saved for Test");
    MP_CHECK(r.bindings == 5 && r.keyboards == 1 && r.sends == 1,
             "five events, one manual and one send taken: " + std::to_string(r.bindings) + " " +
                 std::to_string(r.keyboards) + " " + std::to_string(r.sends));
    MP_CHECK(r.leftOut == 0, "the reversed note and the one-value controller are taken too: " +
                                 std::to_string(r.leftOut));
    MP_CHECK(r.otherObjects == 1, "a section this organ does not have is counted");
    MP_CHECK(r.shortcuts == 1, "a computer key shortcut is taken");
    const auto keys = map.shortcutsForKey("A");
    MP_CHECK(keys.size() == 1 && keys[0].targetKind == mp::MidiTargetKind::Switch && keys[0].targetId == principal,
             "key A works the Principal");
    MP_CHECK(r.anyDevice == 2, "two devices not known here are taken as any console");

    // The stop follows note 90 on channel 2 from the Arduino, held as GrandOrgue holds it.
    const int arduino = map.devices().lookup("Arduino Leonardo");
    MP_CHECK(arduino != 0, "the known device is found");
    const mp::MidiAction on = map.actionFor({mp::MidiSourceKind::Note, 2, 90, arduino}, 100);
    MP_CHECK(on.valid() && on.targetId == principal && on.engage, "note 90 draws the stop");
    const mp::MidiAction off = map.actionFor({mp::MidiSourceKind::Note, 2, 90, arduino}, 0);
    MP_CHECK(off.valid() && !off.engage, "its release puts the stop in");
    MP_CHECK(!map.actionFor({mp::MidiSourceKind::Note, 1, 60, 0}, 100).valid(),
             "the stop's old binding is replaced");
    MP_CHECK(map.actionFor({mp::MidiSourceKind::Note, 1, 61, 0}, 100).targetId == octave,
             "a stop the file does not name keeps its binding");
    const auto sends = map.sendsFor(mp::MidiTargetKind::Switch, principal);
    MP_CHECK(sends.size() == 1 && sends[0].kind == mp::MidiSourceKind::Note && sends[0].channel == 2 &&
                 sends[0].number == 90 && sends[0].high == 127 && sends[0].low == 0,
             "its lamp is note 90 on channel 2");

    // The swell, reversed: controller 7 at 0 is open.
    const mp::MidiAction shoe = map.actionFor({mp::MidiSourceKind::ControlChange, 1, 7, 0}, 0);
    MP_CHECK(shoe.valid() && shoe.kind == mp::MidiTargetKind::ContinuousControl && shoe.targetId == swell &&
                 shoe.value == 127,
             "controller 7 at 0 opens the swell");
    // GrandOrgue counts programs from 1.
    const mp::MidiAction pc = map.actionFor({mp::MidiSourceKind::ProgramChange, 3, 4, 0}, 127);
    MP_CHECK(pc.valid() && pc.targetId == piano, "program 5 in GrandOrgue is program change 4");

    MP_CHECK(map.keyboardBindings().size() == 1, "one manual binding");
    const auto& k = map.keyboardBindings()[0];
    MP_CHECK(k.keyboardId == great && k.channel == 2 && k.deviceId == 0 && k.lowKey == 36 &&
                 k.highKey == 96 && k.transpose == -12,
             "the Great on channel 2, keys 36 to 96, an octave down");

    // Not a settings file.
    mp::MidiMap untouched;
    MP_CHECK(!mp::importGrandOrgueMidi("[Organ]\nChurchName=Test\n", m, untouched).ok,
             "a file with no MIDI events is not taken");
  }
};
static GrandOrgueMidiImportTest g_grandOrgueMidiImport;

// A console that GrandOrgue drives by program changes in banks and by NRPN,
// with GrandOrgue's own panel learned too (#1012): every event comes over.
class GrandOrgueMidiPanelImportTest final : public mp::test::Test {
public:
  GrandOrgueMidiPanelImportTest() : Test("functional.midi.grandorgue-import-panel", Category::Functional) {}
  void run() override {
    const std::string organ =
        "[Organ]\nChurchName=Test\nHasPedals=N\nNumberOfManuals=1\nNumberOfEnclosures=1\n"
        "NumberOfWindchestGroups=1\nNumberOfRanks=1\n"
        "[Enclosure001]\nName=Swell\n"
        "[WindchestGroup001]\nName=Main\n"
        "[Rank001]\nName=Principal 8\nFirstMidiNoteNumber=36\nNumberOfLogicalPipes=1\n"
        "WindchestGroup=1\nPipe001=P8.wav\n"
        "[Manual001]\nName=Great\nNumberOfLogicalKeys=1\nFirstAccessibleKeyMIDINoteNumber=36\n"
        "NumberOfAccessibleKeys=1\nNumberOfStops=3\nStop001=1\nStop002=2\nStop003=3\n"
        "[Stop001]\nName=Principal 8\nNumberOfRanks=1\nRank001=1\n"
        "FirstAccessiblePipeLogicalKeyNumber=1\nNumberOfAccessiblePipes=1\n"
        "[Stop002]\nName=Octave 4\nNumberOfRanks=1\nRank001=1\n"
        "FirstAccessiblePipeLogicalKeyNumber=1\nNumberOfAccessiblePipes=1\n"
        "[Stop003]\nName=Mixture\nNumberOfRanks=1\nRank001=1\n"
        "FirstAccessiblePipeLogicalKeyNumber=1\nNumberOfAccessiblePipes=1\n";
    const mp::GrandOrgueImportReport rep = mp::convertGrandOrgueText(organ);
    MP_CHECK(rep.ok, "conversion failed: " + rep.error);
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(rep.xml, "test.organ", o, m, d), "converted definition must load");
    const mp::Id principal = m.grandOrgueObjects.at("stop001").id;
    const mp::Id octave = m.grandOrgueObjects.at("stop002").id;
    const mp::Id mixture = m.grandOrgueObjects.at("stop003").id;
    const mp::Id swell = m.grandOrgueObjects.at("enclosure001").id;

    // Program 21 in bank 8:0 is GrandOrgue's 131093.
    const std::string cmb =
        "[Stop001]\nMIDIChannel001=1\nMIDIChannel002=1\nMIDIEventType001=ProgramChange\n"
        "MIDIEventType002=ProgramRange\nMIDIKey001=131093\nMIDILowerLimit002=131095\n"
        "MIDIUpperLimit002=131094\nNumberOfMIDIEvents=2\n"
        "MIDISendChannel001=1\nMIDISendEventType001=ProgramRange\nMIDISendLowValue001=131095\n"
        "MIDISendHighValue001=131094\nNumberOfMIDISendEvents=1\n"
        "[Stop002]\nMIDIChannel001=1\nMIDIChannel002=1\nMIDIEventType001=NRPNOn\nMIDIEventType002=NRPN\n"
        "MIDIKey001=30\nMIDIKey002=31\nMIDILowerLimit002=0\nMIDIUpperLimit001=127\nMIDIUpperLimit002=127\n"
        "NumberOfMIDIEvents=2\nMIDISendChannel001=1\nMIDISendEventType001=NRPN\nMIDISendKey001=31\n"
        "MIDISendLowValue001=0\nMIDISendHighValue001=127\nNumberOfMIDISendEvents=1\n"
        "[Stop003]\nMIDIChannel001=2\nMIDIEventType001=ControlChangeOnOff\nMIDIKey001=20\n"
        "MIDILowerLimit001=0\nMIDIUpperLimit001=127\nNumberOfMIDIEvents=1\n"
        "[Enclosure001]\nMIDIChannel001=1\nMIDIEventType001=NRPN\nMIDIKey001=25\nMIDILowerLimit001=0\n"
        "MIDIUpperLimit001=127\nNumberOfMIDIEvents=1\nMIDISendChannel001=1\nMIDISendEventType001=NRPN\n"
        "MIDISendKey001=25\nNumberOfMIDISendEvents=1\n"
        "[SetterGC]\nMIDIChannel001=1\nMIDIEventType001=ProgramChange\nMIDIKey001=5\nNumberOfMIDIEvents=1\n"
        "[MetronomeBPMP10]\nMIDIChannel001=1\nMIDIEventType001=NRPNOn\nMIDIKey001=40\n"
        "MIDIUpperLimit001=127\nNumberOfMIDIEvents=1\n"
        "[SetterMasterVolume]\nMIDIChannel001=1\nMIDIEventType001=ControlChange\nMIDIKey001=7\n"
        "MIDILowerLimit001=0\nMIDIUpperLimit001=127\nNumberOfMIDIEvents=1\n"
        "[SetterOn]\nMIDIChannel001=1\nMIDIEventType001=ProgramChange\nMIDIKey001=9\nNumberOfMIDIEvents=1\n"
        "MIDISendChannel001=1\nMIDISendEventType001=ProgramRange\nMIDISendLowValue001=10\n"
        "MIDISendHighValue001=11\nNumberOfMIDISendEvents=1\n"
        "[MetronomeBPM]\nMIDISendEventType001=HWLCD\nMIDISendKey001=3\nMIDISendLowValue001=2\n"
        "NumberOfMIDISendEvents=1\n"
        "[SetterCurrent]\nShortcutKey=40\n"
        "[Organ]\nChurchName=Test\n";
    mp::MidiMap map;
    const mp::GrandOrgueMidiReport r = mp::importGrandOrgueMidi(cmb, m, map);
    MP_CHECK(r.ok, "a GrandOrgue settings file");
    MP_CHECK(r.leftOut == 0 && r.otherObjects == 0,
             "nothing left out: " + std::to_string(r.leftOut) + " " + std::to_string(r.otherObjects));
    MP_CHECK(r.bindings == 9, "nine events taken: " + std::to_string(r.bindings));
    MP_CHECK(r.shortcuts == 1, "one key taken");

    using K = mp::MidiSourceKind;
    const int bank8 = mp::bankedProgram(8, 0, 0);
    // The program change toggles the Principal; the range's upper program
    // draws it, its lower one cancels it.
    const mp::MidiAction pc = map.actionFor({K::ProgramChange, 1, bank8 + 20, 0}, 127);
    MP_CHECK(pc.valid() && pc.targetId == principal && pc.toggled, "program 21 in bank 8 toggles the Principal");
    MP_CHECK(!map.actionFor({K::ProgramChange, 1, 20, 0}, 127).valid(), "program 21 in bank 0 is another button");
    const mp::MidiAction draw = map.actionFor({K::ProgramChange, 1, bank8 + 21, 0}, 127);
    MP_CHECK(draw.valid() && draw.targetId == principal && draw.engage && !draw.toggled, "program 22 draws it");
    const mp::MidiAction cancel = map.actionFor({K::ProgramChange, 1, bank8 + 22, 0}, 127);
    MP_CHECK(cancel.valid() && cancel.targetId == principal && !cancel.engage, "program 23 cancels it");
    const auto principalSends = map.sendsFor(mp::MidiTargetKind::Switch, principal);
    MP_CHECK(principalSends.size() == 1, "the Principal's lamp is taken");
    if (principalSends.size() == 1) {
      const std::vector<uint8_t> lit{0xB0, 0, 8, 0xB0, 32, 0, 0xC0, 21};
      const std::vector<uint8_t> dark{0xB0, 0, 8, 0xB0, 32, 0, 0xC0, 22};
      MP_CHECK(mp::MidiMap::sendBytes(principalSends[0], 1) == lit, "lit: bank 8:0, program 22");
      MP_CHECK(mp::MidiMap::sendBytes(principalSends[0], 0) == dark, "dark: bank 8:0, program 23");
    }

    // NRPN 30 at 127 flips the Octave; NRPN 31 holds it.
    const mp::MidiAction flip = map.actionFor({K::Nrpn, 1, 30, 0}, 127);
    MP_CHECK(flip.valid() && flip.targetId == octave && flip.toggled, "NRPN 30 toggles the Octave");
    const mp::MidiAction held = map.actionFor({K::Nrpn, 1, 31, 0}, 127);
    MP_CHECK(held.valid() && held.targetId == octave && held.engage, "NRPN 31 at 127 draws it");
    MP_CHECK(!map.actionFor({K::Nrpn, 1, 31, 0}, 0).engage, "NRPN 31 at 0 cancels it");
    const auto octaveSends = map.sendsFor(mp::MidiTargetKind::Switch, octave);
    MP_CHECK(octaveSends.size() == 1 && octaveSends[0].parameter == mp::MidiParameter::NonRegistered &&
                 octaveSends[0].number == 31,
             "the Octave's lamp is NRPN 31");

    // Controller 20 at 127 and at 0 each flip the Mixture.
    const mp::MidiAction down = map.actionFor({K::ControlChange, 2, 20, 0}, 127);
    const mp::MidiAction up = map.actionFor({K::ControlChange, 2, 20, 0}, 0);
    MP_CHECK(down.valid() && down.targetId == mixture && down.engage, "the press flips the Mixture on");
    MP_CHECK(up.valid() && up.targetId == mixture && !up.engage, "the release flips it off");
    MP_CHECK(!map.actionFor({K::ControlChange, 2, 20, 0}, 40).valid(), "a value between does nothing");

    // The swell on NRPN 25.
    const mp::MidiAction shoe = map.actionFor({K::Nrpn, 1, 25, 0}, 64);
    MP_CHECK(shoe.valid() && shoe.targetId == swell && shoe.value == 64, "NRPN 25 moves the swell");

    // GrandOrgue's panel.
    const mp::MidiAction gc = map.actionFor({K::ProgramChange, 1, 4, 0}, 127);
    MP_CHECK(gc.valid() && gc.kind == mp::MidiTargetKind::PlayerGeneralCancel, "program 5 is General Cancel");
    const mp::MidiAction tempo = map.actionFor({K::Nrpn, 1, 40, 0}, 127);
    MP_CHECK(tempo.valid() && tempo.kind == mp::MidiTargetKind::MetronomeTempo && tempo.targetId == 10,
             "NRPN 40 is the metronome's +10");
    const mp::MidiAction volume = map.actionFor({K::ControlChange, 1, 7, 0}, 100);
    MP_CHECK(volume.valid() && volume.kind == mp::MidiTargetKind::MasterVolume && volume.value == 100,
             "controller 7 is the master volume");
    MP_CHECK(r.readyLampLit == "C0 0A" && r.readyLampDark == "C0 09",
             "the On lamp becomes the ready lamp: " + r.readyLampLit + " / " + r.readyLampDark);
    MP_CHECK(!map.actionFor({K::ProgramChange, 1, 8, 0}, 127).valid(), "the On lamp's receive works nothing");
    const auto display = map.sendsFor(mp::MidiTargetKind::ConsoleDisplay, mp::kTextMetronomeTempo);
    MP_CHECK(display.size() == 1 && display[0].display == mp::MidiDisplay::Lcd && display[0].number == 3 &&
                 display[0].low == 2,
             "the tempo display is LCD 3 in colour 2");
    const auto keys = map.shortcutsForKey("cursor down");
    MP_CHECK(keys.size() == 1 && keys[0].targetKind == mp::MidiTargetKind::StepperCurrent,
             "the down arrow recalls the current frame");

    // All of it saved and read back.
    mp::MidiMap again;
    MP_CHECK(again.fromText(map.toText()), "the map reads back");
    MP_CHECK(again.actionFor({K::ProgramChange, 1, bank8 + 21, 0}, 127).engage, "the banked program survives");
    MP_CHECK(again.actionFor({K::ControlChange, 2, 20, 0}, 127).valid() &&
                 again.actionFor({K::ControlChange, 2, 20, 0}, 0).valid(),
             "the press-and-release toggle survives");
    MP_CHECK(again.shortcutsForKey("cursor down").size() == 1, "the key survives");
    MP_CHECK(again.sendsFor(mp::MidiTargetKind::ConsoleDisplay, mp::kTextMetronomeTempo).size() == 1,
             "the display survives");
  }
};
static GrandOrgueMidiPanelImportTest g_grandOrgueMidiPanelImport;

// Two events of one stop on one controller. A console that sends a value for
// each tab, and another one when the tab goes up: both count. And a stop
// learned with an event for the way down and one for the way up flips at both.
class GrandOrgueMidiTwoValuesTest final : public mp::test::Test {
public:
  GrandOrgueMidiTwoValuesTest() : Test("functional.midi.grandorgue-import-two-values", Category::Functional) {}
  void run() override {
    std::string organ =
        "[Organ]\nChurchName=Test\nHasPedals=N\nNumberOfManuals=1\nNumberOfWindchestGroups=1\nNumberOfRanks=1\n"
        "[WindchestGroup001]\nName=Main\n"
        "[Rank001]\nName=Principal 8\nFirstMidiNoteNumber=36\nNumberOfLogicalPipes=1\n"
        "WindchestGroup=1\nPipe001=P8.wav\n"
        "[Manual001]\nName=Great\nNumberOfLogicalKeys=1\nFirstAccessibleKeyMIDINoteNumber=36\n"
        "NumberOfAccessibleKeys=1\nNumberOfStops=3\nStop001=1\nStop002=2\nStop003=3\n";
    for (const char* stop : {"001]\nName=Principal 8\n", "002]\nName=Octave 4\n", "003]\nName=Mixture\n"})
      organ += std::string("[Stop") + stop + "NumberOfRanks=1\nRank001=1\nFirstAccessiblePipeLogicalKeyNumber=1\n"
               "NumberOfAccessiblePipes=1\n";
    const mp::GrandOrgueImportReport rep = mp::convertGrandOrgueText(organ);
    MP_CHECK(rep.ok, "conversion failed: " + rep.error);
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(rep.xml, "test.organ", o, m, d), "converted definition must load");
    const mp::Id principal = m.grandOrgueObjects.at("stop001").id;
    const mp::Id octave = m.grandOrgueObjects.at("stop002").id;
    const mp::Id mixture = m.grandOrgueObjects.at("stop003").id;

    // Tabs on controller 20: 1 and 2 draw the first two, 65 and 66 push them
    // in. The Mixture on controller 21, which also lists one event twice.
    const auto tab = [](const char* stop, int value) {
      return std::string("[Stop") + stop + "]\nMIDIChannel001=1\nMIDIChannel002=1\n"
             "MIDIEventType001=ControlChangeFixedOn\nMIDIEventType002=ControlChangeFixedOff\n"
             "MIDIKey001=20\nMIDIKey002=20\nMIDIUpperLimit001=" + std::to_string(value) +
             "\nMIDILowerLimit002=" + std::to_string(value + 64) + "\nNumberOfMIDIEvents=2\n";
    };
    const std::string cmb = tab("001", 1) + tab("002", 2) +
        "[Stop003]\nMIDIChannel001=1\nMIDIChannel002=1\nMIDIChannel003=1\nMIDIEventType001=ControlChangeOn\n"
        "MIDIEventType002=ControlChangeOff\nMIDIEventType003=ControlChangeOn\nMIDIKey001=21\nMIDIKey002=21\n"
        "MIDIKey003=21\nMIDIUpperLimit001=100\nMIDILowerLimit002=10\nMIDIUpperLimit003=100\nNumberOfMIDIEvents=3\n"
        "[Organ]\nChurchName=Test\n";
    mp::MidiMap map;
    const mp::GrandOrgueMidiReport r = mp::importGrandOrgueMidi(cmb, m, map);
    MP_CHECK(r.ok, "a GrandOrgue settings file");
    MP_CHECK(r.bindings == 6 && r.leftOut == 1,
             "every event but the repeated one: " + std::to_string(r.bindings) + " taken, " + std::to_string(r.leftOut) +
                 " left out");

    using K = mp::MidiSourceKind;
    mp::MidiMap again;
    MP_CHECK(again.fromText(map.toText()), "the map reads back");
    for (const mp::MidiMap* each : {&map, &again}) {
      // The first control of the controller answers, with the others beside it.
      const auto at = [&](int controller, int value) {
        const mp::MidiAction first = each->actionFor({K::ControlChange, 1, controller, 0}, value);
        if (!first.idle || first.alsoDrives == nullptr) return first;
        for (const auto& other : *first.alsoDrives)
          if (const mp::MidiAction more = each->switchAction(other, value); more.valid()) return more;
        return mp::MidiAction{};
      };
      MP_CHECK(at(20, 1).valid() && at(20, 1).targetId == principal && at(20, 1).engage, "1 draws the Principal");
      MP_CHECK(at(20, 65).valid() && at(20, 65).targetId == principal && !at(20, 65).engage, "65 pushes it in");
      MP_CHECK(at(20, 2).valid() && at(20, 2).targetId == octave && at(20, 2).engage, "2 draws the Octave");
      MP_CHECK(at(20, 66).valid() && at(20, 66).targetId == octave && !at(20, 66).engage, "66 pushes it in");
      const mp::MidiAction down = at(21, 110);
      const mp::MidiAction between = at(21, 50);
      const mp::MidiAction up = at(21, 5);
      MP_CHECK(down.valid() && down.targetId == mixture && down.engage, "the way down flips the Mixture on");
      MP_CHECK(!between.valid(), "a value between does nothing");
      MP_CHECK(up.valid() && up.targetId == mixture && !up.engage, "the way up flips it off");
    }
  }
};
static GrandOrgueMidiTwoValuesTest g_grandOrgueMidiTwoValues;

// GrandOrgue's key codes in the program's words.
class GrandOrgueKeyNamesTest final : public mp::test::Test {
public:
  GrandOrgueKeyNamesTest() : Test("functional.midi.grandorgue-key-names", Category::Functional) {}
  void run() override {
    MP_CHECK(mp::grandOrgueKeyName(37) == "cursor left", "37 is the left arrow");
    MP_CHECK(mp::grandOrgueKeyName(65) == "A", "65 is A");
    MP_CHECK(mp::grandOrgueKeyName(116) == "F5", "116 is F5");
    MP_CHECK(mp::grandOrgueKeyName(98) == "numpad 2", "98 is numpad 2");
    MP_CHECK(mp::grandOrgueKeyName(32) == "spacebar", "32 is the space bar");
    MP_CHECK(mp::grandOrgueKeyName(17).empty(), "a modifier alone is no key");
  }
};
static GrandOrgueKeyNamesTest g_grandOrgueKeyNames;

// A GrandOrgue set has no perspectives; its windchest groups stand in for
// them in the stop list, by their own names (#136).
class GrandOrgueWindchestsTest final : public mp::test::Test {
public:
  GrandOrgueWindchestsTest() : Test("functional.odf.grandorgue-windchests", Category::Functional) {}
  void run() override {
    const std::string organ =
        "[Organ]\r\nChurchName=Test\r\nHasPedals=Y\r\nNumberOfManuals=1\r\n"
        "NumberOfWindchestGroups=2\r\nNumberOfRanks=1\r\n"
        "[WindchestGroup001]\r\nName=Great chest\r\n"
        "[WindchestGroup002]\r\nName=Pedal chest\r\n"
        "[Rank001]\r\nName=Principal 8\r\nFirstMidiNoteNumber=36\r\nNumberOfLogicalPipes=2\r\n"
        "WindchestGroup=1\r\nPipe001=P8\\036.wav\r\nPipe002=P8\\037.wav\r\n"
        "[Manual000]\r\nName=Pedal\r\nNumberOfLogicalKeys=2\r\nFirstAccessibleKeyMIDINoteNumber=36\r\n"
        "NumberOfAccessibleKeys=2\r\nNumberOfStops=1\r\nStop001=1\r\n"
        "[Manual001]\r\nName=Great\r\nNumberOfLogicalKeys=2\r\nFirstAccessibleKeyMIDINoteNumber=36\r\n"
        "NumberOfAccessibleKeys=2\r\nNumberOfStops=1\r\nStop001=2\r\n"
        "[Stop001]\r\nName=Subbass 16\r\nNumberOfLogicalPipes=2\r\nNumberOfAccessiblePipes=2\r\n"
        "FirstAccessiblePipeLogicalKeyNumber=1\r\nWindchestGroup=2\r\n"
        "Pipe001=S16\\036.wav\r\nPipe002=S16\\037.wav\r\n"
        "[Stop002]\r\nName=Principal 8\r\nNumberOfRanks=1\r\nRank001=1\r\n"
        "FirstAccessiblePipeLogicalKeyNumber=1\r\nNumberOfAccessiblePipes=2\r\n";
    const mp::GrandOrgueImportReport rep = mp::convertGrandOrgueText(organ);
    MP_CHECK(rep.ok, "conversion failed: " + rep.error);
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(rep.xml, "test.organ", o, m, d), "the converted definition loads");
    MP_CHECK(std::none_of(d.warnings.begin(), d.warnings.end(),
                          [](const std::string& w) { return w.find("MasterpieceRankWindchest") != std::string::npos; }),
             "the windchest table is one the loader knows");
    const auto groups = mp::perspectivesOf(m);
    MP_CHECK(groups.size() == 2 && groups.count("Great chest") && groups.count("Pedal chest"),
             "the two windchest groups stand in for perspectives");
    MP_CHECK(groups.at("Pedal chest") == std::vector<mp::Id>{5001} &&
                 groups.at("Great chest") == std::vector<mp::Id>{1001},
             "each holds the ranks on it, a stop's own pipes included");
    MP_CHECK(mp::groupedByWindchest(m), "and the stop list names them windchest groups");

    // One windchest group is no choice at all.
    mp::OrganModel one = m;
    for (auto& [rankId, name] : one.rankWindchests) name = "Main";
    MP_CHECK(mp::perspectivesOf(one).empty() && !mp::groupedByWindchest(one),
             "a set on a single windchest group offers none");
  }
};
static GrandOrgueWindchestsTest g_grandOrgueWindchests;

// A GrandOrgue definition shipped at the top of a Hauptwerk package names its
// samples from inside OrganInstallationPackages ("./001629/..."), where its
// author meant it to sit (Dutch Harmonium, Kezdimartonfalva): read from where
// it is, they are found there.
class GrandOrgueInPackageTest final : public mp::test::Test {
public:
  GrandOrgueInPackageTest() : Test("functional.odf.grandorgue-in-package", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "mp-go-in-package";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "OrganInstallationPackages" / "001629" / "Ped", ec);
    { std::ofstream(root / "OrganInstallationPackages" / "001629" / "Ped" / "036-c.wav") << "x"; }
    const std::string organ = R"([Organ]
ChurchName=T
HasPedals=N
NumberOfManuals=1
NumberOfRanks=1
NumberOfWindchestGroups=1
[WindchestGroup001]
Name=W
[Rank001]
Name=P
FirstMidiNoteNumber=36
NumberOfLogicalPipes=1
Pipe001=.\001629\Ped\036-c.wav
[Manual001]
Name=I
NumberOfLogicalKeys=1
NumberOfAccessibleKeys=1
FirstAccessibleKeyMIDINoteNumber=36
NumberOfStops=1
Stop001=1
[Stop001]
Name=Principal
NumberOfRanks=1
Rank001=1
NumberOfAccessiblePipes=1
)";
    const auto rep = mp::convertGrandOrgueText(organ);
    MP_CHECK(rep.ok, rep.error);
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    o.organRootDir = root.string();
    MP_CHECK(l.loadFromXmlString(rep.xml, (root / "t.organ").string(), o, m, d), "it loads");
    MP_CHECK(!m.samples.empty() &&
                 m.samples.begin()->second.fileName == "OrganInstallationPackages/001629/Ped/036-c.wav",
             "the sample is found under the packages: " +
                 (m.samples.empty() ? std::string("none") : m.samples.begin()->second.fileName));
    MP_CHECK(d.missingSampleFiles.empty(), "and none is reported missing");
    fs::remove_all(root, ec);
  }
};
static GrandOrgueInPackageTest g_grandOrgueInPackage;

// A Not names its one input as Switch001 with no SwitchCount, which GrandOrgue
// never reads for it. Norrfjarden's Eb/D# selector works this way: each Eb
// coupler is the Not of the selector, each D# coupler the selector itself, so
// exactly one of them sounds (#637).
class GrandOrgueNotSwitchTest final : public mp::test::Test {
public:
  GrandOrgueNotSwitchTest() : Test("functional.odf.grandorgue-not-switch", Category::Functional) {}
  void run() override {
    const std::string organ =
        "[Organ]\nChurchName=T\nHasPedals=N\nNumberOfManuals=1\nNumberOfRanks=1\n"
        "NumberOfSwitches=1\nNumberOfWindchestGroups=1\n"
        "[WindchestGroup001]\nName=W\n"
        "[Switch001]\nName=Eb/D# Selector Switch\nDefaultToEngaged=N\n"
        "[Rank001]\nName=P\nFirstMidiNoteNumber=36\nNumberOfLogicalPipes=1\nPipe001=p.wav\n"
        "[Manual001]\nName=I\nNumberOfLogicalKeys=1\nNumberOfAccessibleKeys=1\n"
        "FirstAccessibleKeyMIDINoteNumber=36\nNumberOfStops=2\nStop001=1\nStop002=2\n"
        "NumberOfCouplers=1\nCoupler001=1\n"
        "[Stop001]\nName=Eb\nNumberOfRanks=1\nRank001=1\nNumberOfAccessiblePipes=1\n"
        "Function=Not\nSwitch001=001\n"
        "[Stop002]\nName=D#\nNumberOfRanks=1\nRank001=1\nNumberOfAccessiblePipes=1\n"
        "Function=And\nSwitchCount=1\nSwitch001=001\n"
        "[Coupler001]\nName=Eb Coupler\nFunction=Not\nSwitch001=001\nUnisonOff=N\n"
        "DestinationManual=001\nDestinationKeyshift=12\n";
    const auto rep = mp::convertGrandOrgueText(organ);
    MP_CHECK(rep.ok, rep.error);
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(rep.xml, "t.organ", o, m, d), "converted definition must load");
    MP_CHECK(m.stops.count(2001) && m.stops.count(2002), "both stops are there");
    const mp::Id eb = m.stops.at(2001).controllingSwitchId;
    const mp::Id dis = m.stops.at(2002).controllingSwitchId;
    MP_CHECK(eb != dis, "Eb and D# are driven by two different gates");
    MP_CHECK(!m.stops.count(2501), "the Not coupler gets no drawstop of its own");
    mp::SwitchNetwork net;
    net.reset(m);
    MP_CHECK(net.engaged(eb), "with the selector off, Eb sounds");
    MP_CHECK(!net.engaged(dis), "and D# is silent");
    net.set(8001, true);
    MP_CHECK(!net.engaged(eb), "drawing the selector silences Eb");
    MP_CHECK(net.engaged(dis), "and brings in D#");
    net.set(8001, false);
    MP_CHECK(net.engaged(eb) && !net.engaged(dis), "pushing it in again goes back to Eb");
  }
};
static GrandOrgueNotSwitchTest g_grandOrgueNotSwitch;

// A Bass coupler carries the lowest key held, a Melody coupler the highest,
// and any other every key.
class GrandOrgueBassMelodyTest final : public mp::test::Test {
public:
  GrandOrgueBassMelodyTest() : Test("functional.odf.grandorgue-bass-and-melody-couplers", Category::Functional) {}
  void run() override {
    std::string organ =
        "[Organ]\nChurchName=T\nHasPedals=N\nNumberOfManuals=2\nNumberOfRanks=1\nNumberOfWindchestGroups=1\n"
        "[WindchestGroup001]\nName=W\n"
        "[Rank001]\nName=P\nFirstMidiNoteNumber=36\nNumberOfLogicalPipes=3\n"
        "Pipe001=p.wav\nPipe002=p.wav\nPipe003=p.wav\n"
        "[Manual001]\nName=Great\nNumberOfLogicalKeys=3\nNumberOfAccessibleKeys=3\n"
        "FirstAccessibleKeyMIDINoteNumber=36\nNumberOfCouplers=3\nCoupler001=1\nCoupler002=2\nCoupler003=3\n"
        "[Manual002]\nName=Swell\nNumberOfLogicalKeys=3\nNumberOfAccessibleKeys=3\n"
        "FirstAccessibleKeyMIDINoteNumber=36\nNumberOfStops=1\nStop001=1\n"
        "[Stop001]\nName=Principal\nNumberOfRanks=1\nRank001=1\nNumberOfAccessiblePipes=3\n";
    const char* const types[] = {"Bass", "Melody", "Normal"};
    for (int n = 1; n <= 3; ++n) {
      const std::string type = types[n - 1];
      organ += "[Coupler00" + std::to_string(n) + "]\nName=" + type + "\nDestinationManual=2\nCouplerType=" + type + "\n";
    }
    const auto rep = mp::convertGrandOrgueText(organ);
    MP_CHECK(rep.ok, rep.error);
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(rep.xml, "t.organ", o, m, d), "converted definition must load");

    mp::Id great = 0, swell = 0;
    for (const auto& [id, k] : m.keyboards) (k.name == "Great" ? great : swell) = id;
    mp::CouplerMatrix flow;
    flow.reset(m);
    mp::KeyFlowScratch scratch;
    // Whether the coupler takes the middle key to the other manual, as the
    // one of the keys held that `extreme` says.
    const auto carries = [&](const std::string& coupler, int extreme) {
      std::unordered_set<mp::Id> drawn;
      for (const auto& [id, sw] : m.switches)
        if (sw.name == coupler) drawn.insert(id);
      std::vector<mp::ExpandedNote> out;
      flow.expandInto(great, 37, 1.0f, drawn, scratch, out, extreme);
      return std::any_of(out.begin(), out.end(), [&](const mp::ExpandedNote& n) { return n.divisionId == swell; });
    };
    using M = mp::CouplerMatrix;
    MP_CHECK(carries("Bass", M::kLowestHeld) && !carries("Bass", 0) && !carries("Bass", M::kHighestHeld),
             "the bass coupler carries the lowest key");
    MP_CHECK(carries("Melody", M::kHighestHeld) && !carries("Melody", 0) && !carries("Melody", M::kLowestHeld),
             "the melody coupler the highest");
    MP_CHECK(carries("Normal", 0) && carries("Normal", M::kLowestHeld), "and the other every key");
  }
};
static GrandOrgueBassMelodyTest g_grandOrgueBassMelody;

// A GrandOrgue set's GCState, as GODrawstop::Reset reads it: a general cancel
// puts a drawstop off by default, draws it at 1 and leaves it alone at -1.
// The blower is -1: a setter's GC or an unset general that put it off left
// every stop silent.
class GrandOrgueCancelStateTest final : public mp::test::Test {
public:
  GrandOrgueCancelStateTest() : Test("functional.control.grandorgue-gc-state", Category::Functional) {}
  void run() override {
    using PC = mp::PlayerCombinations;
    const std::string organ =
        "[Organ]\nChurchName=T\nHasPedals=N\nNumberOfManuals=1\nNumberOfRanks=1\n"
        "NumberOfSwitches=1\nNumberOfWindchestGroups=1\nNumberOfSetterElements=2\n"
        "[SetterElement001]\nType=GC\n[SetterElement002]\nType=General01\n"
        "[WindchestGroup001]\nName=W\n"
        "[Switch001]\nName=Wind\nDefaultToEngaged=Y\nGCState=-1\n"
        "[Rank001]\nName=P\nFirstMidiNoteNumber=36\nNumberOfLogicalPipes=1\nPipe001=p.wav\n"
        "[Manual001]\nName=I\nNumberOfLogicalKeys=1\nNumberOfAccessibleKeys=1\n"
        "FirstAccessibleKeyMIDINoteNumber=36\nNumberOfStops=3\nStop001=1\nStop002=2\nStop003=3\n"
        "[Stop001]\nName=Principal\nNumberOfRanks=1\nRank001=1\nNumberOfAccessiblePipes=1\n"
        "[Stop002]\nName=Trompette\nNumberOfRanks=1\nRank001=1\nNumberOfAccessiblePipes=1\nGCState=-1\n"
        "[Stop003]\nName=Bourdon\nNumberOfRanks=1\nRank001=1\nNumberOfAccessiblePipes=1\nGCState=1\n";
    const auto rep = mp::convertGrandOrgueText(organ);
    MP_CHECK(rep.ok, rep.error);
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(rep.xml, "t.organ", o, m, d), "converted definition must load");
    MP_CHECK(m.stops.count(2001) && m.stops.count(2002) && m.stops.count(2003), "the three stops are there");
    if (!m.stops.count(2001) || !m.stops.count(2002) || !m.stops.count(2003)) return;
    const mp::Id principal = m.stops.at(2001).controllingSwitchId;
    const mp::Id trompette = m.stops.at(2002).controllingSwitchId;
    const mp::Id bourdon = m.stops.at(2003).controllingSwitchId;
    MP_CHECK(m.switches.at(8001).cancelState == -1, "the wind is left by a cancel");
    MP_CHECK(m.switches.at(principal).cancelState == 0 && m.switches.at(trompette).cancelState == -1 &&
                 m.switches.at(bourdon).cancelState == 1,
             "each stop carries its GCState");

    // The setter's GC and its unset general: the Principal off, the Bourdon
    // drawn, the Trompette and the wind left out.
    for (const char* name : {"General cancel", "General 1"}) {
      const mp::Combination* combo = nullptr;
      for (const auto& [id, c] : m.combinations)
        if (c.name == name) combo = &c;
      MP_CHECK(combo != nullptr, std::string(name) + " is made");
      if (combo == nullptr) continue;
      std::map<mp::Id, bool> stored;
      for (const auto& e : combo->elements) stored[e.controlledSwitchId] = e.storedEngaged;
      MP_CHECK(stored.count(principal) && !stored[principal], std::string(name) + ": the Principal off");
      MP_CHECK(stored.count(bourdon) && stored[bourdon], std::string(name) + ": the Bourdon drawn");
      MP_CHECK(!stored.count(trompette), std::string(name) + ": the Trompette left alone");
      MP_CHECK(!stored.count(8001), std::string(name) + ": the wind left alone");
    }

    // The player's general cancel. Sanity: the Principal is an element and is
    // put off, so the cancel reaches the stops at all.
    const auto elements = PC::collect(m, nullptr);
    PC pc;
    pc.reset(elements, PC::divisionsOf(m, elements));
    std::vector<PC::Change> out;
    pc.generalCancel(out);
    std::map<mp::Id, bool> moved;
    for (const auto& c : out)
      if (c.kind == PC::ElementKind::Stop) moved[c.id] = c.engage;
    MP_CHECK(moved.count(2001) && !moved[2001], "the player's cancel puts the Principal off");
    MP_CHECK(moved.count(2003) && moved[2003], "draws the Bourdon");
    MP_CHECK(!moved.count(2002), "and leaves the Trompette alone");
  }
};
static GrandOrgueCancelStateTest g_grandOrgueCancelState;

// GrandOrgue switch logic, through the real switch network: a stop that is
// the And of its drawstop and the blower sounds only while both are on, an
// effect stop's pipe opens with its switch, and a drawn panel becomes a page
// whose drawstop picture is bound to the switch.
class GrandOrgueSwitchesTest final : public mp::test::Test {
public:
  GrandOrgueSwitchesTest()
    : Test("functional.odf.grandorgue-switches", Category::Functional) {}
  void run() override {
    const std::string organ =
        "[Organ]\nChurchName=T\nHasPedals=N\nNumberOfManuals=1\nNumberOfRanks=1\n"
        "NumberOfSwitches=2\nNumberOfWindchestGroups=1\n"
        "[WindchestGroup001]\nName=W\n"
        "[Switch001]\nName=Blower\nDefaultToEngaged=Y\nDisplayed=N\n"
        "[Switch002]\nName=Principal\nDisplayed=Y\nPositionX=10\nPositionY=20\n"
        "ImageOn=on.png\nImageOff=off.png\nDispLabelText=\n"
        "[Rank001]\nName=P\nFirstMidiNoteNumber=36\nNumberOfLogicalPipes=1\nPipe001=p.wav\n"
        "[Manual001]\nName=I\nNumberOfLogicalKeys=1\nNumberOfAccessibleKeys=1\n"
        "FirstAccessibleKeyMIDINoteNumber=36\nNumberOfStops=2\nStop001=1\nStop002=2\n"
        "[Stop001]\nName=Principal\nNumberOfRanks=1\nRank001=1\nNumberOfAccessiblePipes=1\n"
        "Function=And\nSwitchCount=2\nSwitch001=002\nSwitch002=001\n"
        "[Stop002]\nName=Blower noise\nNumberOfLogicalPipes=1\nNumberOfAccessiblePipes=1\n"
        "Pipe001=blower.wav\nFunction=And\nSwitchCount=1\nSwitch001=001\n";
    const auto rep = mp::convertGrandOrgueText(organ);
    MP_CHECK(rep.ok, rep.error);
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(rep.xml, "t.organ", o, m, d), "converted definition must load");
    MP_CHECK(m.stops.count(2001), "the stop is there");
    const mp::Id gate = m.stops.at(2001).controllingSwitchId;
    mp::SwitchNetwork net;
    net.reset(m);
    MP_CHECK(net.engaged(8001), "the blower comes up running");
    MP_CHECK(!net.engaged(gate), "an undrawn stop is off");
    net.set(8002, true);
    MP_CHECK(net.engaged(gate), "drawing it with the blower on engages the stop");
    net.set(8001, false);
    MP_CHECK(!net.engaged(gate), "stopping the blower silences it");
    net.set(8001, true);
    MP_CHECK(net.engaged(gate), "and starting it again brings it back");
    MP_CHECK(!m.stops.count(2002), "an effect stop is not a stop on the jamb");
    bool pallet = false;
    for (const auto& [id, rank] : m.ranks)
      for (const auto& p : rank.pipes)
        if (p.palletSwitchId == 8001) pallet = true;
    MP_CHECK(pallet, "the blower noise opens with the blower switch");
    MP_CHECK(m.displayPages.size() == 1, "the main panel is a page");
    MP_CHECK(m.switches.count(8002) && m.switches.at(8002).dispInstanceId != 0,
             "the drawstop picture is bound to its switch");

    // The drawstop's name printed over it: by default, but not with
    // TextBreakWidth=0, which is how a set hides it (#157).
    auto labelled = [&](const std::string& lines) {
      std::string text = organ;
      // The pictures are not on disk, so the text box is given outright.
      text.replace(text.find("DispLabelText=\n"), 15, "TextRectWidth=60\nTextRectHeight=20\n" + lines);
      mp::OdfLoader ll;
      mp::OrganModel mm;
      mp::OdfDiagnostics dd;
      if (!ll.loadFromXmlString(mp::convertGrandOrgueText(text).xml, "t.organ", o, mm, dd)) return false;
      for (const auto& [id, page] : mm.displayPages)
        for (const auto& t : page.texts)
          if (t.text == "Principal") return true;
      return false;
    };
    MP_CHECK(!labelled("DispLabelText=\n"), "an empty label prints nothing");
    MP_CHECK(labelled(""), "with no label given, the switch's name is printed");
    MP_CHECK(!labelled("TextBreakWidth=0\n"), "TextBreakWidth=0 prints nothing");
    MP_CHECK(labelled("TextBreakWidth=60\n"), "any other width still prints it");

    // Where the label breaks (#452): as GrandOrgue breaks a button's text, at
    // the rectangle less 14 px, or at the TextBreakWidth the set gives, the
    // lines centred in the rectangle.
    auto box = [&](const std::string& lines, int& x, int& w) {
      std::string text = organ;
      text.replace(text.find("DispLabelText=\n"), 15, "TextRectWidth=60\nTextRectHeight=20\n" + lines);
      mp::OdfLoader ll;
      mp::OrganModel mm;
      mp::OdfDiagnostics dd;
      if (!ll.loadFromXmlString(mp::convertGrandOrgueText(text).xml, "t.organ", o, mm, dd)) return false;
      for (const auto& [id, page] : mm.displayPages)
        for (const auto& t : page.texts)
          if (t.text == "Principal") {
            x = t.xPx;
            w = t.boxWidthPx;
            return true;
          }
      return false;
    };
    int x0 = 0, w0 = 0, x1 = 0, w1 = 0;
    MP_CHECK(box("", x0, w0) && w0 == 46, "a 60 px button breaks its text at 46 px, got " + std::to_string(w0));
    MP_CHECK(box("TextBreakWidth=40\n", x1, w1) && w1 == 40 && x1 == x0 + 3,
             "the set's own break width, centred in the rectangle: " + std::to_string(w1) + " at " +
                 std::to_string(x1) + ", the default at " + std::to_string(x0));
  }
};
static GrandOrgueSwitchesTest g_grandOrgueSwitches;

// GrandOrgue's one kind of enclosure, used two ways: a swell shoe on the
// console, and a level on a settings panel (#137). The level is remembered,
// as a Hauptwerk set marks one; the shoe is not.
class GrandOrgueLevelsTest final : public mp::test::Test {
public:
  GrandOrgueLevelsTest() : Test("functional.odf.grandorgue-levels", Category::Functional) {}
  void run() override {
    const std::string organ =
        "[Organ]\nChurchName=T\nHasPedals=N\nNumberOfManuals=0\nNumberOfEnclosures=2\n"
        "NumberOfWindchestGroups=1\nNumberOfPanels=1\n"
        "[WindchestGroup001]\nName=W\nNumberOfEnclosures=2\nEnclosure001=001\nEnclosure002=002\n"
        "[Enclosure001]\nName=Swell\nDisplayed=Y\nAmpMinimumLevel=40\n"
        "[Enclosure002]\nName=AudioGroup: 0\nDisplayed=N\nAmpMinimumLevel=1\n"
        "[Panel001]\nName=Sample set settings\nHasPedals=N\nNumberOfManuals=0\n"
        "NumberOfEnclosures=1\nEnclosure001=002\n";
    const auto rep = mp::convertGrandOrgueText(organ);
    MP_CHECK(rep.ok, rep.error);
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(rep.xml, "t.organ", o, m, d), "converted definition must load");
    const auto shoe = m.continuousControls.find(701);
    const auto level = m.continuousControls.find(702);
    MP_CHECK(shoe != m.continuousControls.end() && level != m.continuousControls.end(),
             "both enclosures have a control");
    MP_CHECK(shoe->second.imageSetInstanceId != 0 && level->second.imageSetInstanceId != 0,
             "both are drawn, one on the console and one on its own page");
    MP_CHECK(!shoe->second.rememberState, "the swell shoe on the console is not remembered");
    MP_CHECK(level->second.rememberState, "the level on the settings panel is remembered");
  }
};
static GrandOrgueLevelsTest g_grandOrgueLevels;
// Which archives belong to one organ, from their names alone: the numbered
// packages, the parts and a multi-volume set are one organ each, and a
// different organ in the same folder is not pulled in.
class OrganArchiveGroupingTest final : public mp::test::Test {
public:
  OrganArchiveGroupingTest()
    : Test("functional.archive.grouping", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mp-archive-grouping";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    for (const char* name :
         {"01_Mauracher_Fehervar_demo.Organ.CompPkg.Hauptwerk.rar",
          "02_Mauracher_Fehervar_demo.Organ.CompPkg.Hauptwerk.rar",
          "Vasvar_demo_part01.Organ.CompPkg.Hauptwerk.rar",
          "Vasvar_demo_part02.Organ.CompPkg.Hauptwerk.rar",
          "Big.part1.rar", "Big.part2.rar", "Big.part3.rar",
          "Old.rar", "Old.r00", "Old.r01",
          "Savaria_stereo-mix_demo.Organ.CompPkg.Hauptwerk-002.rar", "notes.txt"})
      std::ofstream(dir / name) << "x";
    auto group = [&](const char* name) {
      mp::OrganArchive a;
      std::string error;
      MP_CHECK(a.discover((dir / name).string(), error), error);
      return a.archives();
    };
    const auto mauracher = group("02_Mauracher_Fehervar_demo.Organ.CompPkg.Hauptwerk.rar");
    MP_CHECK(mauracher.size() == 2, "numbered packages are one organ");
    const auto vasvar = group("Vasvar_demo_part01.Organ.CompPkg.Hauptwerk.rar");
    MP_CHECK(vasvar.size() == 2, "parts are one organ");
    const auto big = group("Big.part2.rar");
    MP_CHECK(big.size() == 1 && big[0].size() == 3 &&
                 fs::path(big[0][0]).filename() == "Big.part1.rar",
             "a multi-volume set is one archive, its volumes in order");
    const auto old = group("Old.rar");
    MP_CHECK(old.size() == 1 && old[0].size() == 3 &&
                 fs::path(old[0][0]).filename() == "Old.rar",
             "the old volume scheme starts with the plain .rar");
    const auto savaria = group("Savaria_stereo-mix_demo.Organ.CompPkg.Hauptwerk-002.rar");
    MP_CHECK(savaria.size() == 1, "another organ is not pulled in");
    MP_CHECK(mp::isOrganArchive("x.RAR") && !mp::isOrganArchive("x.Organ_Hauptwerk_xml"),
             "archives are known by extension");
    MP_CHECK(mp::isOrganArchive("BartonSeriesv2.0.CompPkg_Hauptwerk_rar"),
             "and a newer Hauptwerk package, \"_Hauptwerk_rar\" with no dot before the rar (#1243)");
    fs::remove_all(dir, ec);
  }
};
static OrganArchiveGroupingTest g_organArchiveGrouping;

// A set recorded from several microphone positions carries the organ once per
// position, told apart only by the rank names. Leaving positions out is what
// makes a large set fit, so they have to be found reliably -- and a bracket
// that names something else must not become one.
class PerspectivesTest final : public mp::test::Test {
public:
  PerspectivesTest() : Test("functional.odf.perspectives", Category::Functional) {}
  void run() override {
    MP_CHECK(mp::perspectiveOf("001. P  Sousbasse 32 (close)") == "close", "a bracketed position");
    MP_CHECK(mp::perspectiveOf("Principal 8 (Diffuse) ") == "diffuse", "in any case, trimmed");
    MP_CHECK(mp::perspectiveOf("HW Principal 8' - Rear") == "rear", "a position as the last word");
    MP_CHECK(mp::perspectiveOf("Octave 4 Echo").empty(), "a word that could be a stop's own is not one");
    MP_CHECK(mp::perspectiveOf("Cornet (5 rgs)") == "5 rgs", "any bracket is read...");
    MP_CHECK(mp::perspectiveOf("Rear: Ped Octave 4") == "rear", "a position before a colon");
    MP_CHECK(mp::perspectiveOf("Front (Diffuse): HW Fagott 16 (tremmed)") == "front (diffuse)",
             "the prefix wins over the stop's own bracket");
    MP_CHECK(mp::perspectiveOf("HW: Principal 8").empty(), "a division before a colon is not one");
    // More words, and a position word misspelt by one letter (Chemnitz).
    MP_CHECK(mp::perspectiveOf("Principal 8 Room") == "room", "room");
    MP_CHECK(mp::perspectiveOf("Hall: Gedackt 8") == "hall", "hall");
    MP_CHECK(mp::perspectiveOf("Octave 4 (semidry)") == "semidry", "semidry");
    MP_CHECK(mp::perspectiveOf("Octave 4 (semi-dry)") == "semi-dry", "semi-dry, as written");
    MP_CHECK(mp::perspectiveOf("Hinten: Subbass 16") == "hinten", "German");
    MP_CHECK(mp::perspectiveOf("Bourdon 8 lointain") == "lointain", "French");
    MP_CHECK(mp::perspectiveOf("Difuse: 1. Principal 8") == "diffuse", "one letter missing");
    MP_CHECK(mp::perspectiveOf("Direkt: 1. Principal 8") == "direct", "one letter changed");
    MP_CHECK(mp::perspectiveOf("Principal 8 (Surrond)") == "surround", "in a bracket");
    MP_CHECK(mp::perspectiveOf("Principal 8 Diffsue") == "diffuse", "two letters swapped");
    MP_CHECK(mp::perspectiveOf("Front (Difuse): HW Fagott 16") == "front (diffuse)", "within a prefix");
    MP_CHECK(mp::perspectiveOf("Cornet Mixte").empty(), "a short word a letter off is the stop's own");
    MP_CHECK(mp::perspectiveOf("Dfiusee: Principal 8").empty(), "two letters off is no position");

    mp::OrganModel m;
    mp::Id id = 1;
    for (const char* where : {"close", "front", "rear"})
      for (int i = 0; i < 10; ++i) {
        mp::Rank r;
        r.rankId = id;
        r.name = "Rank " + std::to_string(i) + " (" + where + ")";
        m.ranks[id++] = r;
      }
    mp::Rank cornet;
    cornet.rankId = id;
    cornet.name = "Cornet (5 rgs)";
    m.ranks[id++] = cornet;
    mp::Rank trem;
    trem.rankId = id;
    trem.name = "Tremulant noise";
    m.ranks[id++] = trem;
    // Every stop plays one rank of each position, as a set recorded this way
    // is wired; the cornet is a stop of its own.
    for (int i = 0; i < 10; ++i) {
      mp::Stop s;
      s.stopId = 100 + i;
      for (int p = 0; p < 3; ++p) {
        mp::StopRankEntry e;
        e.rankId = 1 + i + p * 10;
        s.ranks.push_back(e);
      }
      m.stops[s.stopId] = s;
    }
    {
      mp::Stop s;
      s.stopId = 120;
      mp::StopRankEntry e;
      e.rankId = cornet.rankId;
      s.ranks.push_back(e);
      m.stops[s.stopId] = s;
    }
    // The drawstops' action noises, recorded as each is drawn and put in, and
    // sounded by the drawstops themselves: no stop plays them (Lemmer, as
    // imported from GrandOrgue).
    for (const char* how : {"on", "off"})
      for (int i = 0; i < 10; ++i) {
        mp::Rank r;
        r.rankId = id;
        r.name = "Stop " + std::to_string(i) + " (" + how + ")";
        m.ranks[id++] = r;
      }
    const auto groups = mp::perspectivesOf(m);
    MP_CHECK(groups.size() == 3 && groups.count("close") && groups.count("front") && groups.count("rear"),
             "...but only the positions that carry a share of the organ are perspectives, got " +
                 std::to_string(groups.size()));
    MP_CHECK(groups.at("rear").size() == 10, "each with its ranks");

    // The noises alone, beside stops of their own: no perspectives.
    mp::OrganModel noises;
    for (int i = 0; i < 10; ++i) {
      mp::Rank r;
      r.rankId = 1 + i;
      r.name = "Principal " + std::to_string(i);
      noises.ranks[r.rankId] = r;
      mp::Stop s;
      s.stopId = 100 + i;
      mp::StopRankEntry e;
      e.rankId = r.rankId;
      s.ranks.push_back(e);
      noises.stops[s.stopId] = s;
      for (const char* how : {"on", "off"}) {
        mp::Rank n;
        n.rankId = (how[1] == 'n' ? 200 : 300) + i;
        n.name = "Stop Principal " + std::to_string(i) + " (" + how + ")";
        noises.ranks[n.rankId] = n;
      }
    }
    MP_CHECK(mp::perspectivesOf(noises).empty(), "a drawstop's noise drawn and put in is no perspective");

    mp::OrganModel one;
    for (int i = 0; i < 10; ++i) {
      mp::Rank r;
      r.rankId = i + 1;
      r.name = "Rank " + std::to_string(i) + " (close)";
      one.ranks[i + 1] = r;
    }
    MP_CHECK(mp::perspectivesOf(one).empty(), "an organ recorded from one place has none to choose");

    // A tremulant recorded from a position goes with that position (#621).
    MP_CHECK(mp::perspectiveOf("1 Holpijp 8 (rear tremmed)") == "rear", "a tremmed rank, by a space");
    MP_CHECK(mp::perspectiveOf("145. HW  Vox humana 8' (rear, tremmed)") == "rear", "...or a comma");
    MP_CHECK(mp::perspectiveOf("Vox humana (tremmed)") == "tremmed", "a bracket of the tremulant alone stays");

    // A set wired through its switches (Pinerolo): no stop lists a rank, each
    // pipe names the switch of its pallet. Its positions are perspectives, and
    // a position's few tremmed ranks are part of it.
    mp::OrganModel wired;
    {
      mp::Id rid = 1;
      for (const char* where : {"close", "front", "rear"}) {
        for (int i = 0; i < 20; ++i) {
          mp::Rank r;
          r.rankId = rid;
          r.name = std::to_string(rid) + ". HW  Rank " + std::to_string(i) + " (" + where +
                   (i < 4 ? ", tremmed)" : ")");
          mp::Pipe pipe;
          pipe.palletSwitchId = 1000 + i;
          r.pipes.push_back(pipe);
          wired.ranks[rid++] = r;
        }
      }
      mp::Stop s;
      s.stopId = 1;
      wired.stops[s.stopId] = s;
    }
    const auto wiredGroups = mp::perspectivesOf(wired);
    MP_CHECK(wiredGroups.size() == 3 && wiredGroups.count("rear") != 0 &&
                 wiredGroups.at("rear").size() == 20,
             "a set wired through its switches has its perspectives, the tremmed ranks within, got " +
                 std::to_string(wiredGroups.size()));

    // By the level sliders, whatever the ranks are called: each rank's layers
    // answer to one slider per position, and every stop plays one rank of each.
    auto levelled = [](bool sameStops) {
      mp::OrganModel lm;
      for (int s = 0; s < 6; ++s) {
        mp::Stop stop;
        stop.stopId = s + 1;
        for (int p = 0; p < 2; ++p) {
          const mp::Id id = 100 + s * 2 + p;
          mp::Rank r;
          r.rankId = id;
          r.name = "Stop " + std::to_string(s) + (p == 0 ? " a" : " b");
          mp::Pipe pipe;
          pipe.layers.emplace_back();
          pipe.layers.back().ampScalingControlId = (sameStops ? p : (s < 3 ? 0 : 1)) == 0 ? 7 : 8;
          r.pipes.push_back(pipe);
          lm.ranks[id] = r;
          mp::StopRankEntry e;
          e.rankId = id;
          stop.ranks.push_back(e);
        }
        lm.stops[stop.stopId] = stop;
      }
      lm.continuousControls[7].name = "Volume Direct chan.";
      lm.continuousControls[8].name = "Volume Distant chan.";
      return lm;
    };
    const auto byLevel = mp::perspectivesOf(levelled(true));
    MP_CHECK(byLevel.size() == 2 && byLevel.count("volume direct chan.") &&
                 byLevel.at("volume distant chan.").size() == 6,
             "one slider per position makes the perspectives, named after it");
    MP_CHECK(mp::perspectivesOf(levelled(false)).empty(),
             "a slider per division is not a perspective: its stops are its own");

    // A perspective recorded for part of the organ (Ashton, #260): three
    // front positions over every stop, and a Rear for five of them, under a
    // tenth of the ranks; a noise slider beside them names no position.
    {
      mp::OrganModel am;
      auto rank = [&](mp::Id id, const std::string& name, mp::Id control, mp::Stop* stop) {
        mp::Rank r;
        r.rankId = id;
        r.name = name;
        mp::Pipe pipe;
        pipe.layers.emplace_back();
        pipe.layers.back().ampScalingControlId = control;
        r.pipes.push_back(pipe);
        am.ranks[id] = r;
        if (stop != nullptr) {
          mp::StopRankEntry e;
          e.rankId = id;
          stop->ranks.push_back(e);
        }
      };
      const char* fronts[] = {"Front A (direct)", "Front B (diffuse)", "Front C (distant)"};
      for (int st = 0; st < 30; ++st) {
        mp::Stop stop;
        stop.stopId = st + 1;
        for (int f = 0; f < 3; ++f)
          rank(1000 + st * 10 + f, std::string(fronts[f]) + ": Stop " + std::to_string(st), 21 + f, &stop);
        if (st < 5) rank(1000 + st * 10 + 5, "Rear: Great " + std::to_string(st), 24, &stop);
        am.stops[stop.stopId] = stop;
      }
      for (int n = 0; n < 3; ++n) rank(5000 + n, "Blower noise " + std::to_string(n), 30, nullptr);
      am.continuousControls[24].name = "Volume Rear:";
      const auto withRear = mp::perspectivesOf(am);
      MP_CHECK(withRear.size() == 4 && withRear.count("rear") && withRear.at("rear").size() == 5,
               "a Rear recorded for one division is a perspective of its own, got " +
                   std::to_string(withRear.size()));
    }

    // Sherborne (#1304): three mix sliders over the open divisions, and the
    // Swell's ranks on a slider of their own per position, the mix through
    // the swell box, under a tenth of the ranks each. The names carry their
    // number, and "Main" names no position.
    {
      mp::OrganModel sm;
      const char* positions[] = {"Close", "Main", "Surround"};
      mp::Id next = 1;
      auto rank = [&](int pos, const std::string& name, mp::Id control, mp::Stop& stop) {
        mp::Rank r;
        r.rankId = next++;
        char number[8];
        std::snprintf(number, sizeof number, "%03d. ", static_cast<int>(r.rankId));
        r.name = number + std::string(positions[pos]) + ": " + name;
        mp::Pipe pipe;
        pipe.layers.emplace_back();
        pipe.layers.back().ampScalingControlId = control;
        r.pipes.push_back(pipe);
        sm.ranks[r.rankId] = r;
        mp::StopRankEntry e;
        e.rankId = r.rankId;
        stop.ranks.push_back(e);
      };
      for (int st = 0; st < 30; ++st) {
        mp::Stop stop;
        stop.stopId = st + 1;
        const bool swell = st >= 26;
        for (int p = 0; p < 3; ++p)
          rank(p, (swell ? "Sw. Stop " : "Gt. Stop ") + std::to_string(st),
               swell ? 930012 + p * 2 : 80002 + p, stop);
        sm.stops[stop.stopId] = stop;
      }
      sm.continuousControls[80002].name = "Close Mix";
      sm.continuousControls[80003].name = "Main Mix";
      sm.continuousControls[80004].name = "Surround Mix";
      const auto groups = mp::perspectivesOf(sm);
      MP_CHECK(groups.size() == 3 && groups.count("close mix") && groups.count("main mix") &&
                   groups.count("surround mix"),
               "the three mix sliders keep their names, got " + std::to_string(groups.size()));
      bool swellPlaced = groups.size() == 3;
      for (const auto& [name, ranks] : groups) {
        swellPlaced = swellPlaced && ranks.size() == 30;
        for (mp::Id r : ranks) {
          const std::string& rn = sm.ranks.at(r).name;
          const std::string want = name.substr(0, name.find(' '));
          std::string pos = rn.substr(5, rn.find(':') - 5);
          for (char& c : pos) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
          swellPlaced = swellPlaced && pos == want;
        }
      }
      MP_CHECK(swellPlaced, "each Swell rank goes with its own position's mix");
    }
  }
};
static PerspectivesTest g_perspectives;

// A definition that spells a folder in another case than the disk (#90,
// Burton Berlin: "pipes/go/04-rea_hw" on disk as "pipes/GO/04-Rea_HW") still
// finds its file, in every part of the path. Only a case-sensitive disk
// (the Linux runners) puts this to the test; elsewhere it passes as spelled.
class PathCaseTest final : public mp::test::Test {
public:
  PathCaseTest() : Test("functional.files.folder-case", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "mp-folder-case";
    fs::remove_all(root);
    fs::create_directories(root / "pipes" / "GO" / "04-Rea_HW");
    std::ofstream(root / "pipes" / "GO" / "04-Rea_HW" / "055-g.wav") << "x";
    const fs::path asWritten = root / "pipes" / "go" / "04-rea_hw" / "055-G.wav";
    const fs::path found = mp::resolvePathIgnoringCase(asWritten);
    MP_CHECK(fs::exists(found), "a file under folders spelled in another case is found");
    MP_CHECK(mp::resolvePathIgnoringCase(root / "pipes" / "go" / "absent.wav") == root / "pipes" / "go" / "absent.wav",
             "a file that is not there is reported as asked for");
    fs::remove_all(root);
  }
};
static PathCaseTest g_pathCase;

// A reinstall on an iPhone or iPad gives the app a new folder; organs saved
// in the old one are found in the new one (#1638).
class AppFolderMoveTest final : public mp::test::Test {
public:
  AppFolderMoveTest() : Test("functional.files.app-folder-move", Category::Functional) {}
  void run() override {
    const std::string sim = "/Users/a/Library/Developer/CoreSimulator/Devices/D1/data";
    const std::string oldHome = sim + "/Containers/Data/Application/930FB6F6-OLD";
    const std::string home = sim + "/Containers/Data/Application/12AB34CD-NEW";
    const std::string organ = "/Library/Masterpiece/Packaged/Burea/Burea.organ";
    MP_CHECK((mp::inCurrentAppFolder(oldHome + organ, home) == home + organ), "the path in the current app folder");
    MP_CHECK((mp::inCurrentAppFolder(home + organ, home) == home + organ), "the path in the current app folder");
    MP_CHECK((mp::inCurrentAppFolder("/private/var/mobile/Containers/Data/Application/A1/x.organ",
                                       "/private/var/mobile/Containers/Data/Application/B2") ==
              std::string("/private/var/mobile/Containers/Data/Application/B2/x.organ")),
             "the path on a device in the current app folder");
    // A document the Files app lends sits in a shared folder: kept.
    const std::string lent = sim + "/Containers/Shared/AppGroup/B28E/File Provider Storage/x.rar";
    MP_CHECK((mp::inCurrentAppFolder(lent, home) == lent), "a lent document stays where it is");
    // A computer's paths and names stay as they are.
    MP_CHECK((mp::inCurrentAppFolder("C:/Organs/x.organ", "C:/Users/a") == std::string("C:/Organs/x.organ")), "the path in the current app folder");
    MP_CHECK((mp::inCurrentAppFolder(oldHome + organ, "/home/a") == oldHome + organ), "the path in the current app folder");
    MP_CHECK((mp::inCurrentAppFolder("Werckmeister III", home) == std::string("Werckmeister III")), "the path in the current app folder");
  }
};
static AppFolderMoveTest g_appFolderMove;

// An archive that cannot be read says why, before any of it is decompressed
// (#53, and a multi-volume set reported as "does not open"): a password, a
// missing volume, a lone volume, a download still running, and the one kind
// of solid RAR 4 not read yet -- split into volumes.
class OrganArchiveFeedbackTest final : public mp::test::Test {
public:
  OrganArchiveFeedbackTest() : Test("functional.archive.feedback", Category::Functional) {}
  static std::string rar4(unsigned mainFlags, unsigned fileFlags) {
    std::string b("Rar!\x1a\x07\x00", 7);
    // main header: crc, type 0x73, flags, size 13, six reserved bytes
    b += std::string("\0\0\x73", 3);
    b += static_cast<char>(mainFlags & 0xff);
    b += static_cast<char>(mainFlags >> 8);
    b += std::string("\x0d\0", 2) + std::string(6, '\0');
    // the first file header: crc, type 0x74, flags, size
    b += std::string("\0\0\x74", 3);
    b += static_cast<char>(fileFlags & 0xff);
    b += static_cast<char>(fileFlags >> 8);
    b += std::string("\x20\0", 2) + std::string(64, '\0');
    return b;
  }
  static std::string rar5(unsigned type, unsigned archiveFlags) {
    std::string b("Rar!\x1a\x07\x01\x00", 8);
    b += std::string(4, '\0');  // crc
    b += static_cast<char>(3);  // header size: type, flags, archive flags
    b += static_cast<char>(type);
    b += static_cast<char>(0);
    b += static_cast<char>(archiveFlags);
    return b + std::string(64, '\0');
  }
  void run() override {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mp-archive-feedback";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    auto put = [&](const char* name, const std::string& bytes) {
      std::ofstream(dir / name, std::ios::binary) << bytes;
      return (dir / name).string();
    };
    using F = mp::ArchiveKind::Format;

    // --- what the first header says ---
    auto k = mp::inspectArchive(put("plain.rar", rar4(0, 0)));
    MP_CHECK(k.format == F::Rar4 && !k.solid && !k.multiVolume, "a plain RAR 4");
    k = mp::inspectArchive(put("solid.rar", rar4(0x0008, 0)));
    MP_CHECK(k.format == F::Rar4 && k.solid, "a solid RAR 4");
    k = mp::inspectArchive(put("locked.rar", rar4(0, 0x0004)));
    MP_CHECK(k.encryptedFiles, "a RAR 4 whose files need a password");
    k = mp::inspectArchive(put("five.rar", rar5(1, 0x4)));
    MP_CHECK(k.format == F::Rar5 && k.solid, "a solid RAR 5");
    k = mp::inspectArchive(put("fivelocked.rar", rar5(4, 0)));
    MP_CHECK(k.format == F::Rar5 && k.encryptedHeaders, "a RAR 5 with its file list locked");
    k = mp::inspectArchive(put("zip.orgue", std::string("PK\x03\x04", 4) + std::string(40, '\0')));
    MP_CHECK(k.format == F::Zip, "a ZIP");
    k = mp::inspectArchive(put("junk.rar", std::string(100, 'x')));
    MP_CHECK(k.format == F::Unknown && !k.unreadable, "not an archive at all");
#ifndef _WIN32
    // There, and refused: what Android 13 does to a shared file the app was
    // never lent (#966). Said as a refusal, never as an unknown format. Root
    // reads anything, so the check is for an ordinary user.
    if (::geteuid() != 0) {
      const std::string refused = put("refused.rar", rar4(0, 0));
      ::chmod(refused.c_str(), 0);
      k = mp::inspectArchive(refused);
      MP_CHECK(k.unreadable, "a file the system will not open is said to be refused");
      mp::OrganArchive a;
      std::string error;
      MP_CHECK(a.discover(refused, error) && !a.inspect(error) &&
                   error.find("cannot be read") != std::string::npos,
               "and the error says so: " + error);
      ::chmod(refused.c_str(), 0644);
    }
#endif
    MP_CHECK(mp::inspectArchive((dir / "solid.rar").string()).describe().find("RAR 4, solid") == 0,
             "and it can say so in words");

    auto why = [&](const char* name) {
      mp::OrganArchive a;
      std::string error;
      if (!a.discover((dir / name).string(), error)) return error;
      if (!a.inspect(error)) return error;
      return std::string("(opened)");
    };
    MP_CHECK(why("solid.rar") == "(opened)", "a solid RAR 4 is read now (by unarr)");
    put("Split.part1.rar", rar4(0x0109, 0));
    put("Split.part2.rar", rar4(0x0009, 0));
    MP_CHECK(why("Split.part1.rar").find("split into volumes") != std::string::npos &&
                 why("Split.part1.rar").find("7-Zip") != std::string::npos,
             "a solid RAR 4 split into volumes is refused, with what to do instead");
    MP_CHECK(why("locked.rar").find("password") != std::string::npos, "a password is named");
    // Text in place of an archive, as a download that saved a page: named as
    // such (#1166); binary junk keeps "not a RAR" (download-reasons).
    MP_CHECK(why("junk.rar").find("text saved under the package's name") != std::string::npos,
             "junk text is called text");
    MP_CHECK(why("plain.rar") == "(opened)", "and a readable one passes");

    // --- volume sets, from their names ---
    put("Set.part1.rar", rar5(1, 0x1));
    put("Set.part3.rar", rar5(1, 0x3));
    MP_CHECK(why("Set.part1.rar").find("part 2") != std::string::npos,
             "a missing part is named: " + why("Set.part1.rar"));
    put("Old.rar", rar4(0x0101, 0));
    put("Old.r01", rar4(0x0001, 0));
    MP_CHECK(why("Old.rar").find(".r00") != std::string::npos,
             "and in the old scheme: " + why("Old.rar"));
    put("Lone.rar", rar4(0x0101, 0));
    MP_CHECK(why("Lone.rar").find("other volumes are not beside it") != std::string::npos,
             "a volume without its set says so: " + why("Lone.rar"));

    // --- volumes known by their headers, under other names (D#1811) ---
    const auto volumes = [&](const std::string& name) {
      mp::OrganArchive a;
      std::string error;
      MP_CHECK(a.discover((dir / name).string(), error) && a.inspect(error), name + ": " + error);
      MP_CHECK(a.archives().size() == 1, name + ": one archive");
      return a.archives().empty() ? std::vector<std::string>() : a.archives().front();
    };
    const std::pair<const char*, const char*> forms[] = {
        {"Hall.part", ".CompPkg_Hauptwerk_rar"},
        {"Dome.part", ".Organ.CompPkg.Hauptwerk.rar"},
        {"Nave_part", ".rar"},
        {"Apse-0", ".rar"},
        {"", "_Crypt.CompPkg.Hauptwerk.rar"}};
    for (const auto& [before, after] : forms) {
      const auto name = [&, b = std::string(before), a = std::string(after)](int n) {
        return b + (n < 10 ? "0" : "") + std::to_string(n) + a;
      };
      for (int n = 1; n <= 21; ++n) put(name(n).c_str(), rar5(1, n == 1 ? 0x1 : 0x3));
      for (int chosen : {1, 12}) {
        const auto v = volumes(name(chosen));
        MP_CHECK(v.size() == 21, name(chosen) + ": 21 volumes, found " + std::to_string(v.size()));
        MP_CHECK(v.size() == 21 && fs::path(v[0]).filename() == name(1) && fs::path(v[20]).filename() == name(21),
                 name(chosen) + ": in order");
      }
      fs::remove(dir / name(7), ec);
      MP_CHECK(why(name(1).c_str()).find("part 7") != std::string::npos,
               "the missing one is named: " + why(name(1).c_str()));
    }
    // --- volumes that differ in a number alone, each form in a folder ---
    {
      const auto folder = [&](const std::string& name) {
        fs::create_directories(dir / name);
        return dir / name;
      };
      const auto add = [](const fs::path& file, const std::string& bytes) { std::ofstream(file, std::ios::binary) << bytes; };
      const auto found = [](const fs::path& file, std::string& error) {
        mp::OrganArchive a;
        std::vector<std::string> names;
        error.clear();
        if (a.discover(file.string(), error) && a.inspect(error) && a.archives().size() == 1)
          for (const auto& v : a.archives().front()) names.push_back(fs::path(v).filename().string());
        return names;
      };
      std::string error;
      const std::pair<const char*, const char*> alike[] = {{"", ".rar"},
                                                           {"Hall.", ".rar"},
                                                           {"Dome", ".CompPkg.Hauptwerk.rar"},
                                                           {"Nave 2015 v1.36 vol", " HW8.rar"}};
      for (size_t form = 0; form < std::size(alike); ++form)
        for (const bool five : {false, true}) {
          const fs::path in = folder("numbers" + std::to_string(form) + (five ? "r5" : "r4"));
          const auto name = [&](int n) { return alike[form].first + std::to_string(n) + alike[form].second; };
          std::vector<std::string> all;
          for (int n = 1; n <= 12; ++n) {
            add(in / name(n), five ? rar5(1, n == 1 ? 0x1 : 0x3) : rar4(n == 1 ? 0x0101 : 0x0001, 0));
            all.push_back(name(n));
          }
          add(in / "Another organ.rar", rar4(0, 0));
          for (const int chosen : {1, 3, 12})
            MP_CHECK(found(in / name(chosen), error) == all, name(chosen) + ": the 12 volumes in order. " + error);
          fs::remove(in / name(2), ec);
          MP_CHECK(found(in / name(1), error).empty() && error.find("part 2 is") != std::string::npos,
                   name(1) + ": the missing one is named: " + error);
        }
      // Whole packages numbered so are each their own, and two sets side by
      // side, each with a first volume, do not run into one another.
      const fs::path whole = folder("whole");
      add(whole / "1.rar", rar4(0, 0));
      add(whole / "2.rar", rar4(0, 0));
      MP_CHECK(found(whole / "1.rar", error) == std::vector<std::string>{"1.rar"}, "a whole package stands alone: " + error);
      const fs::path two = folder("two");
      add(two / "Hall1.rar", rar4(0x0101, 0));
      add(two / "Hall2.rar", rar4(0x0101, 0));
      MP_CHECK(found(two / "Hall1.rar", error).empty() && error.find("other volumes are not beside it") != std::string::npos,
               "two first volumes are two sets: " + error);
    }
    put("01_Whole.rar", rar4(0, 0));
    put("02_Whole.rar", rar4(0, 0));
    {
      mp::OrganArchive a;
      std::string error;
      MP_CHECK(a.discover((dir / "01_Whole.rar").string(), error) && a.archives().size() == 2,
               "numbered packages that are no volumes stay packages of their own");
    }

    // --- second downloads ---
    put("Twice.rar", rar4(0, 0));
    put("Twice (1).rar", rar4(0, 0));
    put("Twice.1.rar", rar4(0, 0));
    {
      mp::OrganArchive a;
      std::string error;
      MP_CHECK(a.discover((dir / "Twice.rar").string(), error) && a.archives().size() == 1,
               "a browser's and a download manager's second downloads are not read as more packages");
      size_t ignored = 0;
      for (const auto& line : a.report())
        if (line.rfind("ignored ", 0) == 0) ++ignored;
      MP_CHECK(ignored == 2, "and the log says they were passed over");
    }
    // --- a set published as parts under their own names ---
    put("01_Eule_dry_demo.rar", rar4(0, 0));
    put("02_Eule_wet_demo.rar", rar4(0, 0));
    put("03_Eule_surround_demo.rar", rar4(0, 0));
    {
      mp::OrganArchive a;
      std::string error;
      MP_CHECK(a.discover((dir / "03_Eule_surround_demo.rar").string(), error) && a.archives().size() == 3,
               "numbered parts of one organ open together: " + std::to_string(a.archives().size()));
    }
    // Two organs with the same first word number their parts from 1 each:
    // they are told apart by package, and these carry none.
    put("01_Angster_Hajos_demo.rar", rar4(0, 0));
    put("01_Angster_Nagyrakos_demo.rar", rar4(0, 0));
    {
      mp::OrganArchive a;
      std::string error;
      MP_CHECK(a.discover((dir / "01_Angster_Hajos_demo.rar").string(), error) && a.archives().size() == 1,
               "two organs that share a word stay apart: " + std::to_string(a.archives().size()));
    }
    put("Casa.CompPkg.Hauptwerk.rar", rar4(0x0101, 0));
    put("Casa.CompPkg.Hauptwerk (1).r00", rar4(0x0001, 0));
    put("Casa.CompPkg.Hauptwerk.r01", rar4(0x0001, 0));
    MP_CHECK(why("Casa.CompPkg.Hauptwerk.rar").find("browser renamed") != std::string::npos,
             "a volume renamed by the browser is explained: " + why("Casa.CompPkg.Hauptwerk.rar"));

    // --- Bückeburg as it arrived: two volumes missing, and a download manager
    // saving second copies of the first and last volumes as ".1.rar" and
    // ".1.r06". The copies are passed over, and the message names the two
    // volumes that are really missing -- not a phantom set made of copies.
    {
      const fs::path set = dir / "buck";
      fs::create_directories(set);
      for (const char* v : {".rar", ".r00", ".r01", ".r02", ".r05", ".r06", ".1.rar", ".1.r06"})
        std::ofstream(set / (std::string("BuckeburgVol1.CompPkg.Hauptwerk") + v), std::ios::binary)
            << rar4(0x0001, 0);
      mp::OrganArchive a;
      std::string error;
      MP_CHECK(!a.discover((set / "BuckeburgVol1.CompPkg.Hauptwerk.rar").string(), error), "incomplete set refused");
      MP_CHECK(error.find(".r03") != std::string::npos && error.find(".r04") != std::string::npos &&
                   error.find(".1") == std::string::npos,
               "the two missing volumes are named, and nothing about the copies: " + error);
      // And once they are there, the set opens, the copies passed over.
      for (const char* v : {".r03", ".r04"})
        std::ofstream(set / (std::string("BuckeburgVol1.CompPkg.Hauptwerk") + v), std::ios::binary)
            << rar4(0x0001, 0);
      mp::OrganArchive whole;
      error.clear();
      MP_CHECK(whole.discover((set / "BuckeburgVol1.CompPkg.Hauptwerk.rar").string(), error) &&
                   whole.archives().size() == 1 && whole.archives()[0].size() == 8,
               "all eight volumes are one set, and the copies are not a second: " + error);
    }

    // --- Hauptwerk's newer names (D#1811): the samples in volumes that end in
    // the package's own suffix, and the definition in a package apart. Any of
    // them opens the whole organ.
    {
      const fs::path set = dir / "matyas";
      fs::create_directories(set);
      const auto add = [&](const std::string& name, const std::string& bytes) {
        std::ofstream(set / name, std::ios::binary) << bytes;
      };
      const std::string base = "Matyas_II_Professional_HW7_";
      const auto part = [&](int n) {
        return base + "Data.part" + (n < 10 ? "0" : "") + std::to_string(n) + ".CompPkg_Hauptwerk_rar";
      };
      for (int n = 1; n <= 21; ++n)
        if (n != 7) add(part(n), rar4(n == 1 ? 0x0101 : 0x0001, 0));
      add(base + "Organ.CompPkg_Hauptwerk_rar", rar4(0, 0));
      add(base + "Organ.md5", "x");
      mp::OrganArchive a;
      std::string error;
      MP_CHECK(!a.discover((set / part(1)).string(), error) && error.find("part 7") != std::string::npos,
               "the missing volume is named: " + error);
      add(part(7), rar4(0x0001, 0));
      for (const std::string& chosen : {part(1), part(12), base + "Organ.CompPkg_Hauptwerk_rar"}) {
        mp::OrganArchive whole;
        error.clear();
        MP_CHECK(whole.discover((set / chosen).string(), error) && whole.inspect(error), chosen + ": " + error);
        size_t volumes = 0;
        for (const auto& group : whole.archives()) volumes = std::max(volumes, group.size());
        MP_CHECK(whole.archives().size() == 2 && volumes == 21,
                 chosen + ": the samples' 21 volumes and the definition's package, " +
                     std::to_string(whole.archives().size()) + " archives, " + std::to_string(volumes) + " volumes");
      }
      // Numbered the same way, but each a whole archive: not a set.
      add("Twin.part1.CompPkg_Hauptwerk_rar", rar4(0, 0));
      add("Twin.part2.CompPkg_Hauptwerk_rar", rar4(0, 0));
      mp::OrganArchive twin;
      error.clear();
      MP_CHECK(twin.discover((set / "Twin.part1.CompPkg_Hauptwerk_rar").string(), error) &&
                   twin.inspect(error) && twin.archives().size() == 2,
               "two whole packages stay two: " + error);
    }

    // --- a download still running ---
    put("Coming.rar", rar4(0, 0));
    put("Coming.rar.part", "x");
    MP_CHECK(why("Coming.rar").find("still downloading") != std::string::npos,
             "an unfinished download is recognised");
    fs::remove_all(dir, ec);
  }
};
static OrganArchiveFeedbackTest g_organArchiveFeedback;

// A RAR 4 match after a new compression table, read at the right distance.
// libarchive before 3.8.10 kept the last low distance across the table and
// took the wrong bytes: five of Wildervank's samples failed their checksum
// and the organ was reported damaged, while 7-Zip tests the archive sound.
// The archive is libarchive's own test for it (BSD 2-clause,
// test_read_format_rar3_lowdist_reset.rar), 64 bytes in 566, with its file
// marked as made on Windows as an organ's are (host 2, header checksum
// redone): marked Unix, its DOS attributes read as no file type at all.
class Rar4LowDistanceTest final : public mp::test::Test {
public:
  Rar4LowDistanceTest() : Test("functional.archive.rar4-table-change", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    static const char kArchive[] =
      "\x52\x61\x72\x21\x1a\x07\x00\xcf\x90\x73\x00\x00\x0d\x00\x00\x00\x00\x00\x00\x00\x5c\x00\x74\x00"
      "\x80\x31\x00\xea\x01\x00\x00\x40\x00\x00\x00\x02\xdc\x38\xf8\x6f\x00\x00\x00\x00\x1d\x35\x11\x00"
      "\x20\x00\x00\x00\x6c\x6f\x77\x64\x69\x73\x74\x2d\x72\x65\x73\x65\x74\x2e\x62\x69\x6e\x11\x11\x11"
      "\x11\x11\x11\x15\x55\x55\x55\x62\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22"
      "\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22"
      "\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22"
      "\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22"
      "\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x66\x66\x66\x66\x66\x66"
      "\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66"
      "\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x65\x55\x55\x99\x99\x99\x99\x99\x99\x99\x99\x99"
      "\x99\x99\x99\x99\x99\x99\x99\x99\x99\x99\x99\x99\x99\x99\x99\x99\x99\x99\x99\x11\x11\x11\x11\x11"
      "\x11\x11\x15\x51\x11\x15\x55\x55\x55\x55\x55\x55\x55\x55\x55\x55\x55\x40\x00\x40\x80\xc1\x01\x41"
      "\x81\xc2\x02\x42\x82\xc3\x03\x43\x83\xc4\x04\x44\x84\xc5\x05\x45\x85\xc6\x06\x46\x86\xc7\x07\x47"
      "\x87\xc8\x08\x48\x88\xc9\x09\x49\x89\xfc\x87\x2f\x90\xef\xf5\x60\x11\x11\x11\x11\x11\x11\x15\x55"
      "\x55\x55\x62\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22"
      "\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22"
      "\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22"
      "\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22"
      "\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x22\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66"
      "\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66"
      "\x66\x66\x66\x66\x66\x66\x66\x65\x55\x55\x99\x99\x99\x99\x99\x99\x99\x99\x99\x99\x99\x99\x99\x99"
      "\x99\x99\x99\x99\x99\x99\x99\x99\x99\x99\x99\x99\x99\x99\x11\x11\x11\x11\x11\x11\x11\x15\x51\x11"
      "\x15\x55\x55\x55\x55\x55\x55\x55\x55\x55\x55\x55\x7c\x87\x01\x41\x49\x51\x59\x61\x69\x71\x79\x81"
      "\x89\x91\x99\xa1\xa9\xb7\x54\xc4\x3d\x7b\x00\x40\x07\x00";
    // The bytes after the table change: 40 counted up, then two matches at
    // distances under the last one, then the count again from 0x28.
    std::vector<char> expected;
    for (int i = 0; i < 0x28; ++i) expected.push_back(static_cast<char>(i));
    for (int i : {2, 3, 4, 5, 6, 7, 0x0d, 0x0e, 0x0f}) expected.push_back(static_cast<char>(i));
    for (int i = 0x28; i <= 0x36; ++i) expected.push_back(static_cast<char>(i));

    const fs::path dir = fs::temp_directory_path() / "mp-rar4-table-change";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const fs::path file = dir / "lowdist.rar";
    std::ofstream(file, std::ios::binary).write(kArchive, sizeof kArchive - 1);

    mp::OrganArchive archive;
    std::string error;
    MP_CHECK(archive.open(file.string(), error) && archive.archives().size() == 1,
             "the archive opens: " + error);
    std::vector<char> got;
    bool delivered = false;
    const bool read = archive.read(0, {mp::OrganArchive::key("lowdist-reset.bin")},
                                   [&](const std::string&, std::vector<char>&& bytes) {
                                     got = std::move(bytes);
                                     delivered = true;
                                     return true;
                                   },
                                   error);
    MP_CHECK(read && delivered && error.empty(), "the file reads whole: " + error);
    MP_CHECK(got == expected, "every byte after the new table is the one stored");
    fs::remove_all(dir, ec);
  }
};
static Rar4LowDistanceTest g_rar4LowDistance;

// Solid RAR 4 -- how most Hauptwerk sets ship -- is read by unarr, the rest by
// libarchive, which refuses solid RAR 4 outright. RAR 7 can no longer write
// RAR 4, so the archives are built here, byte by byte: files stored rather
// than compressed, but flagged solid exactly as a real set is, which is what
// decides the reader. The samples come first and the artwork last, so
// reaching the artwork walks the solid chain through them. Real compressed
// solid data is checked against the Nancy demo by hand (6.7 GB, 15,577
// files, 18 GB out, no failures).
class SolidRar4Test final : public mp::test::Test {
public:
  SolidRar4Test() : Test("functional.archive.solid-rar4", Category::Functional) {}
  static uint32_t crc32(const std::string& d) {
    uint32_t c = 0xFFFFFFFFu;
    for (unsigned char b : d) {
      c ^= b;
      for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
  }
  static std::string le(uint32_t v, int bytes) {
    std::string out;
    for (int i = 0; i < bytes; ++i) out += static_cast<char>((v >> (8 * i)) & 0xff);
    return out;
  }
  static std::string header(const std::string& body) {
    return le(crc32(body) & 0xffff, 2) + body;
  }
  static std::string pattern(int k, int n) {
    std::string out(static_cast<size_t>(n), '\0');
    for (int i = 0; i < n; ++i) out[static_cast<size_t>(i)] = static_cast<char>((i * 7 + k * 13) % 251);
    return out;
  }
  static std::string rar4(const std::vector<std::pair<std::string, std::string>>& files, bool solid) {
    std::string b("Rar!\x1a\x07\x00", 7);
    b += header(std::string("\x73", 1) + le(solid ? 0x0008 : 0, 2) + le(13, 2) + std::string(6, '\0'));
    for (size_t i = 0; i < files.size(); ++i) {
      const auto& [name, data] = files[i];
      const unsigned flags = 0x8000 | (solid && i > 0 ? 0x0010 : 0);
      b += header(std::string("\x74", 1) + le(flags, 2) + le(32 + static_cast<uint32_t>(name.size()), 2) +
                  le(static_cast<uint32_t>(data.size()), 4) + le(static_cast<uint32_t>(data.size()), 4) +
                  std::string("\x02", 1) + le(crc32(data), 4) + le(0x5A2E0000u, 4) +
                  std::string("\x14\x30", 2) + le(static_cast<uint32_t>(name.size()), 2) + le(0x20, 4) + name);
      b += data;
    }
    return b + header(std::string("\x7b", 1) + le(0x4000, 2) + le(7, 2));
  }
  void run() override {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mp-solid-rar4";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const std::string xml = "<Hauptwerk>tiny</Hauptwerk>\n";
    const std::vector<std::pair<std::string, std::string>> files = {
        {"OrganInstallationPackages\\000123\\pipe1.wav", pattern(1, 40000)},
        {"OrganInstallationPackages\\000123\\pipe2.wav", pattern(2, 30000)},
        {"OrganInstallationPackages\\000123\\Images\\console.png", pattern(3, 5000)},
        {"OrganDefinitions\\Tiny.Organ_Hauptwerk_xml", xml}};

    for (const bool solid : {true, false}) {
      const std::string label = solid ? "solid: " : "plain: ";
      const fs::path file = dir / (solid ? "tinysolid.rar" : "tinyplain.rar");
      std::ofstream(file, std::ios::binary) << rar4(files, solid);
      MP_CHECK(mp::inspectArchive(file.string()).solid == solid, label + "the header says what it is");

      mp::OrganArchive a;
      std::string error;
      MP_CHECK(a.discover(file.string(), error) && a.inspect(error), label + error);
      bool viaUnarr = false;
      for (const auto& line : a.report())
        if (line.find("solid RAR 4 reader") != std::string::npos) viaUnarr = true;
      MP_CHECK(viaUnarr == solid, label + "the reader is chosen by the solid flag");
      std::vector<double> progress;
      auto track = [&](double fraction) { progress.push_back(fraction); return true; };
      MP_CHECK(!a.index(error, [](double) { return false; }) && error == "cancelled" &&
                   a.entries().empty(), label + "indexing can be cancelled before reading files");
      error.clear();
      MP_CHECK(a.index(error, track), label + "indexed: " + error);
      MP_CHECK(progress.size() > 2 && progress.front() == 0.0 && progress.back() == 1.0 &&
                   std::is_sorted(progress.begin(), progress.end()) &&
                   std::all_of(progress.begin(), progress.end(), [](double f) { return f >= 0.0 && f <= 1.0; }),
               label + "index progress covers the whole archive without moving backwards");
      MP_CHECK(a.entries().size() == 4 && a.find("OrganInstallationPackages/000123/pipe2.wav") != nullptr &&
                   a.find("OrganInstallationPackages/000123/pipe2.wav")->size == 30000,
               label + "every file is listed, with its size");

      const fs::path out = dir / (solid ? "out-solid" : "out-plain");
      std::vector<std::string> damaged;
      MP_CHECK(!a.unpackSmallFiles(out.string(), error, damaged, [](double) { return false; }) &&
                   error == "cancelled" && !fs::exists(out), label + "cancel creates no unpacked files");
      error.clear();
      progress.clear();
      MP_CHECK(a.unpackSmallFiles(out.string(), error, damaged, track) && damaged.empty(),
               label + "unpacked: " + error);
      MP_CHECK(progress.size() > 2 && progress.front() == 0.0 && progress.back() == 1.0 &&
                   std::is_sorted(progress.begin(), progress.end()),
               label + "extraction reports progress while passing the preceding samples");
      auto slurp = [](const fs::path& f) {
        std::ifstream in(f, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
      };
      MP_CHECK(slurp(out / "OrganDefinitions" / "Tiny.Organ_Hauptwerk_xml") == xml &&
                   slurp(out / "OrganInstallationPackages" / "000123" / "Images" / "console.png") == pattern(3, 5000),
               label + "the definition and the artwork come out whole, after the samples");
      MP_CHECK(!fs::exists(out / "OrganInstallationPackages" / "000123" / "pipe1.wav"),
               label + "and the samples are not unpacked");

      // One pass (#321): index() with a folder takes the definition and the
      // artwork out as it lists, and unpackSmallFiles() has nothing left.
      {
        mp::OrganArchive b;
        const fs::path one = dir / (solid ? "one-solid" : "one-plain");
        MP_CHECK(b.discover(file.string(), error) && b.inspect(error) &&
                     b.index(error, {}, one.string()),
                 label + "listed and unpacked in one pass: " + error);
        MP_CHECK(b.entries().size() == 4, label + "every file is still listed");
        MP_CHECK(slurp(one / "OrganDefinitions" / "Tiny.Organ_Hauptwerk_xml") == xml &&
                     slurp(one / "OrganInstallationPackages" / "000123" / "Images" / "console.png") ==
                         pattern(3, 5000),
                 label + "the definition and the artwork are out when the listing ends");
        MP_CHECK(!fs::exists(one / "OrganInstallationPackages" / "000123" / "pipe1.wav"),
                 label + "and no sample is");
        std::vector<std::string> none;
        MP_CHECK(b.unpackSmallFiles(one.string(), error, none) && none.empty(),
                 label + "the second pass then finds nothing to do: " + error);
      }

      std::string got;
      const std::unordered_set<std::string> wanted = {
          mp::OrganArchive::key("OrganInstallationPackages/000123/pipe2.wav")};
      MP_CHECK(a.read(0, wanted,
                      [&got](const std::string&, std::vector<char>&& bytes) {
                        got.assign(bytes.begin(), bytes.end());
                        return true;
                      },
                      error),
               label + "read: " + error);
      MP_CHECK(got == pattern(2, 30000), label + "the second sample arrives intact, past the first");
    }

    // A damaged archive -- here one cut short, as a download that stopped
    // part way is: a file it cannot read is a line naming the archive, not
    // a path that looks like one missing from disk, and unpacking does not
    // give up on the organ because of it. What came before the damage is
    // kept.
    {
      const std::string whole = rar4(files, false);
      auto cutIn = [&](size_t i) {
        // After the file's own header: the test patterns repeat, and one
        // file's bytes turn up inside another's.
        return whole.substr(0, whole.find(files[i].second, whole.find(files[i].first)) + 1000);
      };
      auto open = [&](const std::string& name, const std::string& bytes, mp::OrganArchive& a) {
        const fs::path file = dir / name;
        std::ofstream(file, std::ios::binary) << bytes;
        std::string error;
        return a.discover(file.string(), error) && a.inspect(error);
      };

      // Cut inside the console image: the image is reported, unpacking goes on.
      mp::OrganArchive a;
      MP_CHECK(open("cut-image.rar", cutIn(2), a), "damaged: the cut archive opens");
      std::string error;
      a.index(error);  // its list stops short; the files before are listed
      std::vector<std::string> damaged;
      MP_CHECK(a.unpackSmallFiles((dir / "out-cut").string(), error, damaged),
               "damaged: unpacking goes on: " + error);
      MP_CHECK(!damaged.empty() && damaged[0].find("cut-image.rar") != std::string::npos &&
                   damaged[0].find("console.png") != std::string::npos,
               "damaged: the bad image is named, with its archive: " +
                   (damaged.empty() ? std::string("nothing") : damaged[0]));

      // Cut inside the second sample: it is reported with its archive, and
      // the first arrives.
      mp::OrganArchive b;
      MP_CHECK(open("cut-sample.rar", cutIn(1), b), "damaged: the second cut archive opens");
      b.index(error);
      std::set<std::string> got;
      const std::unordered_set<std::string> wanted = {
          mp::OrganArchive::key("OrganInstallationPackages/000123/pipe1.wav"),
          mp::OrganArchive::key("OrganInstallationPackages/000123/pipe2.wav")};
      error.clear();
      b.read(0, wanted,
             [&got](const std::string& k, std::vector<char>&&) {
               got.insert(k);
               return true;
             },
             error);
      MP_CHECK(error.find("cut-sample.rar") != std::string::npos &&
                   error.find("pipe2.wav") != std::string::npos,
               "damaged: the bad sample is reported with its archive: " + error);
      MP_CHECK(got.count(mp::OrganArchive::key("OrganInstallationPackages/000123/pipe1.wav")) == 1,
               "damaged: and the sample before it is kept");

      // A damaged part beside a whole one (Buckow-Rieger's four numbered
      // archives, the first cut short): opening the whole one still indexes,
      // and the damaged part is a line in the report.
      const fs::path parts = dir / "parts";
      fs::create_directories(parts);
      // Garbage from inside the second file's header on: the list itself breaks.
      const size_t bad = whole.find(files[1].first) - 6;
      std::ofstream(parts / "01_Pair_demo.Organ.CompPkg.Hauptwerk.rar", std::ios::binary)
          << whole.substr(0, bad) + std::string(whole.size() - bad, 'Z');
      std::ofstream(parts / "02_Pair_demo.Organ.CompPkg.Hauptwerk.rar", std::ios::binary) << whole;
      mp::OrganArchive whole2;
      error.clear();
      MP_CHECK(whole2.discover((parts / "02_Pair_demo.Organ.CompPkg.Hauptwerk.rar").string(), error) &&
                   whole2.archives().size() == 2 && whole2.inspect(error),
               "damaged part: the two parts are one set: " + error);
      MP_CHECK(whole2.index(error), "damaged part: the whole archive still indexes: " + error);
      bool told = false;
      for (const auto& line : whole2.report())
        if (line.find("01_Pair_demo") != std::string::npos &&
            line.find("could not be read") != std::string::npos)
          told = true;
      MP_CHECK(told, "damaged part: the report names the damaged part");
      mp::OrganArchive cut2;
      error.clear();
      MP_CHECK(cut2.discover((parts / "01_Pair_demo.Organ.CompPkg.Hauptwerk.rar").string(), error) &&
                   cut2.inspect(error) && !cut2.index(error),
               "damaged part: opened itself, the damaged archive is the error");
    }
    fs::remove_all(dir, ec);
  }
};
static SolidRar4Test g_solidRar4;

// Files a RAR 5 holds as they are (#1880): RAR stores what it cannot make
// smaller, as most PNG images, and each one was reported as cut short. Built
// byte by byte, like the RAR 4 above.
class StoredRar5Test final : public mp::test::Test {
public:
  StoredRar5Test() : Test("functional.archive.stored-rar5", Category::Functional) {}
  using T = SolidRar4Test;
  struct File {
    std::string name, data;
    uint32_t size, crc;  // what the header declares
  };
  static File file(const std::string& name, const std::string& data) {
    return {name, data, static_cast<uint32_t>(data.size()), T::crc32(data)};
  }
  static std::string vint(uint32_t v) {
    std::string out;
    for (; v >= 0x80; v >>= 7) out += static_cast<char>(0x80 | (v & 0x7f));
    return out + static_cast<char>(v);
  }
  static std::string block(const std::string& body) {
    const std::string sized = vint(static_cast<uint32_t>(body.size())) + body;
    return T::le(T::crc32(sized), 4) + sized;
  }
  // `main`, `each` and `last`: more flags for the archive, its files and its
  // end, as a volume has them.
  static std::string rar5(const std::vector<File>& files, bool solid, uint32_t main = 0, uint32_t each = 0,
                          uint32_t last = 0) {
    std::string b("Rar!\x1a\x07\x01\x00", 8);
    b += block(vint(1) + vint(0) + vint((solid ? 4 : 0) | main));
    for (const auto& f : files) {
      // Type, flags (data follows), data size, file flags (checksum given),
      // size, attributes, checksum, method (stored; an empty file of a solid
      // archive is marked compressed), system (Unix), name.
      b += block(vint(2) + vint(2 | each) + vint(static_cast<uint32_t>(f.data.size())) + vint(4) + vint(f.size) + vint(0100644) +
                 T::le(f.crc, 4) + vint(solid && f.data.empty() ? 3 << 7 : 0) + vint(1) +
                 vint(static_cast<uint32_t>(f.name.size())) + f.name);
      b += f.data;
    }
    return b + block(vint(5) + vint(0) + vint(last));
  }
  void run() override {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mp-stored-rar5";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const std::string images = "OrganInstallationPackages/000123/Images/";
    const std::string sample = "OrganInstallationPackages/000123/pipe1.wav";
    const std::string definition = "OrganDefinitions/Tiny.Organ_Hauptwerk_xml";
    const std::string xml = "<Hauptwerk>tiny</Hauptwerk>\n";
    auto slurp = [](const fs::path& f) {
      std::ifstream in(f, std::ios::binary);
      return std::string(std::istreambuf_iterator<char>(in), {});
    };
    // The reader hands a stored file over in pieces of 65,536 bytes: sizes on
    // both sides of that, and an empty file, which is not listed.
    const std::vector<int> sizes = {5000, 0, 65535, 65536, 65537, 200000};

    for (const bool solid : {false, true}) {
      const std::string label = solid ? "solid: " : "plain: ";
      std::vector<File> files = {file(sample, T::pattern(9, 150000))};
      for (size_t i = 0; i < sizes.size(); ++i)
        files.push_back(file(images + std::to_string(i) + ".png", T::pattern(static_cast<int>(i), sizes[i])));
      files.push_back(file(definition, xml));
      const fs::path rar = dir / (solid ? "solid.rar" : "plain.rar"), out = dir / (solid ? "s" : "p");
      std::ofstream(rar, std::ios::binary) << rar5(files, solid);

      mp::OrganArchive a;
      std::string error;
      std::vector<std::string> damaged;
      MP_CHECK(a.discover(rar.string(), error) && a.inspect(error) && a.index(error), label + "indexed: " + error);
      for (const auto& f : files)
        MP_CHECK(f.data.empty() || a.find(f.name) != nullptr, label + f.name + " is listed");
      MP_CHECK(a.unpackSmallFiles(out.string(), error, damaged), label + "unpacked: " + error);
      MP_CHECK(damaged.empty(), label + "no file is damaged: " + (damaged.empty() ? "" : damaged.front()));
      MP_CHECK(slurp(out / definition) == xml, label + "the definition comes out whole");
      for (size_t i = 0; i < sizes.size(); ++i)
        MP_CHECK(sizes[i] == 0 || slurp(out / (images + std::to_string(i) + ".png")) == T::pattern(static_cast<int>(i), sizes[i]),
                 label + "an image of " + std::to_string(sizes[i]) + " bytes comes out whole");
      std::string got;
      MP_CHECK(a.read(0, {mp::OrganArchive::key(sample)},
                      [&got](const std::string&, std::vector<char>&& bytes) {
                        got.assign(bytes.begin(), bytes.end());
                        return true;
                      },
                      error),
               label + "read: " + error);
      MP_CHECK(got == T::pattern(9, 150000), label + "the sample arrives whole");
    }

    // Real damage is still said: bytes that do not match their checksum, and
    // a file shorter than its header declares.
    for (const bool cut : {false, true}) {
      File bad = file(images + "bad.png", T::pattern(1, 70000));
      if (cut) bad.size += 100;
      else bad.crc ^= 1;
      const fs::path rar = dir / (cut ? "cut.rar" : "crc.rar");
      std::ofstream(rar, std::ios::binary) << rar5({file(definition, xml), bad}, false);
      mp::OrganArchive a;
      std::string error;
      std::vector<std::string> damaged;
      const std::string label = cut ? "cut: " : "checksum: ";
      MP_CHECK(a.discover(rar.string(), error) && a.inspect(error) && a.index(error), label + "indexed: " + error);
      a.unpackSmallFiles((dir / (cut ? "c" : "k")).string(), error, damaged);
      MP_CHECK(damaged.size() == 1 && damaged.front().find("bad.png") != std::string::npos,
               label + "the damaged image is named");
    }
    fs::remove_all(dir, ec);
  }
};
static StoredRar5Test g_storedRar5;

// A single file marked as the first volume of a set: whole, it opens; with a
// file that goes on, or an end that names another volume, it is refused.
class LoneVolumeTest final : public mp::test::Test {
public:
  LoneVolumeTest() : Test("functional.archive.lone-volume", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    using Five = StoredRar5Test;
    const fs::path dir = fs::temp_directory_path() / "mp-lone-volume";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const std::string definition = "OrganDefinitions/Tiny.Organ_Hauptwerk_xml";
    const std::string sample = "OrganInstallationPackages/000123/pipe1.wav";
    const std::string xml = "<Hauptwerk>tiny</Hauptwerk>\n", tone = SolidRar4Test::pattern(3, 90000);
    for (const bool five : {false, true}) {
      const std::string label = five ? "RAR 5: " : "RAR 4: ";
      const auto pack = [&](uint32_t main, uint32_t each, uint32_t last) {
        return five ? Five::rar5({Five::file(definition, xml), Five::file(sample, tone)}, false, main, each, last)
                    : mp::test::rar4({{definition, xml}, {sample, tone}}, false, main, each, last);
      };
      const auto opens = [&](const std::string& name, const std::string& bytes) {
        const fs::path rar = dir / ((five ? "five-" : "four-") + name + ".rar");
        std::ofstream(rar, std::ios::binary) << bytes;
        mp::OrganArchive a;
        std::string error;
        if (!a.discover(rar.string(), error) || !a.inspect(error) || !a.index(error)) return error;
        return std::string(a.find(definition) != nullptr && a.find(sample) != nullptr ? "(opened)" : "(a file is missing)");
      };
      // The first volume of a set; in RAR 4 a flag of its own says first.
      const uint32_t first = five ? 0x1 : 0x0101, later = five ? 0x3 : 0x0001;
      const uint32_t goesOn = five ? 0x10 : 0x0002, began = five ? 0x08 : 0x0001;
      MP_CHECK(opens("whole", pack(first, 0, 0)) == "(opened)", label + "whole, it opens: " + opens("whole", pack(first, 0, 0)));
      const auto refused = [&](const std::string& name, const std::string& bytes) {
        return opens(name, bytes).find("other volumes are not beside it") != std::string::npos;
      };
      MP_CHECK(refused("goes-on", pack(first, goesOn, 0)), label + "a file goes on in the next volume");
      MP_CHECK(refused("began", pack(first, began, 0)), label + "a file began in the one before");
      MP_CHECK(refused("more", pack(first, 0, 1)), label + "its end names a further volume");
      MP_CHECK(refused("later", pack(later, 0, 0)), label + "a later volume is never whole");
      const std::string cut = pack(first, 0, 0);
      MP_CHECK(refused("cut", cut.substr(0, cut.size() - 40000)), label + "a download cut short");
    }
    fs::remove_all(dir, ec);
  }
};
static LoneVolumeTest g_loneVolume;

// A checksum error from libarchive on a RAR 4 archive that is not solid sends
// the archive to unarr, once: libarchive's own RAR 4 decoding fails some
// files that unarr reads whole (five of Dluga Koscielna's samples, in an
// archive that tests sound). A file that is really damaged is still said, by
// unarr's reading, and the files after it still arrive. libarchive checks the
// checksum of compressed files only, so the damaged file here is compressed:
// sixteen bytes in fifteen, taken from libarchive's own RAR test archive
// (test_read_format_rar_unicode.rar), its header's checksum then changed.
class Rar4ChecksumRetryTest final : public mp::test::Test {
public:
  Rar4ChecksumRetryTest() : Test("functional.archive.rar4-checksum-retry", Category::Functional) {}
  using T = SolidRar4Test;
  static std::string entry(const std::string& name, const std::string& data, uint32_t size, uint32_t crc,
                           unsigned flags, char version, char method) {
    return T::header(std::string("\x74", 1) + T::le(flags, 2) + T::le(32 + static_cast<uint32_t>(name.size()), 2) +
                     T::le(static_cast<uint32_t>(data.size()), 4) + T::le(size, 4) + std::string("\x02", 1) +
                     T::le(crc, 4) + T::le(0x5A2E0000u, 4) + std::string(1, version) + std::string(1, method) +
                     T::le(static_cast<uint32_t>(name.size()), 2) + T::le(0x20, 4) + name) +
           data;
  }
  void run() override {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mp-rar4-checksum-retry";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const std::string packed("\x00\x90\xff\x10\x7f\xe4\xb9\xfc\x27\x83\x30\x3d\x2e\x1c\xd2", 15);
    const std::string unpacked = std::string(15, 'a') + "\n";
    const std::vector<std::string> names = {"OrganInstallationPackages\\000123\\pipe1.wav",
                                            "OrganInstallationPackages\\000123\\pipe2.wav",
                                            "OrganInstallationPackages\\000123\\pipe3.wav"};
    const std::vector<std::string> contents = {T::pattern(1, 40000), unpacked, T::pattern(3, 20000)};
    auto archive = [&](uint32_t pipe2Crc) {
      std::string b("Rar!\x1a\x07\x00", 7);
      b += T::header(std::string("\x73", 1) + T::le(0, 2) + T::le(13, 2) + std::string(6, '\0'));
      b += entry(names[0], contents[0], 40000, T::crc32(contents[0]), 0x8000, '\x14', '\x30');
      b += entry(names[1], packed, 16, pipe2Crc, 0x8020, '\x1d', '\x33');
      b += entry(names[2], contents[2], 20000, T::crc32(contents[2]), 0x8000, '\x14', '\x30');
      return b + T::header(std::string("\x7b", 1) + T::le(0x4000, 2) + T::le(7, 2));
    };
    MP_CHECK(T::crc32(unpacked) == 0x15b6d005u, "the compressed file's checksum is the fixture's");

    auto readAll = [&](const std::string& fileName, uint32_t pipe2Crc, std::map<std::string, std::string>& got,
                       std::string& error) {
      const fs::path file = dir / fileName;
      std::ofstream(file, std::ios::binary) << archive(pipe2Crc);
      mp::OrganArchive a;
      if (!(a.discover(file.string(), error) && a.inspect(error) && a.index(error))) return false;
      std::unordered_set<std::string> wanted;
      for (std::string path : names) {
        std::replace(path.begin(), path.end(), '\\', '/');
        wanted.insert(mp::OrganArchive::key(path));
      }
      a.read(0, wanted,
             [&got](const std::string& k, std::vector<char>&& data) {
               got[k] = std::string(data.begin(), data.end());
               return true;
             },
             error);
      return true;
    };
    auto whole = [&](const std::map<std::string, std::string>& got, size_t i) {
      std::string path = names[i];
      std::replace(path.begin(), path.end(), '\\', '/');
      const auto it = got.find(mp::OrganArchive::key(path));
      return it != got.end() && it->second == contents[i];
    };

    // The archive as it should be: every file arrives, the compressed one too.
    {
      std::map<std::string, std::string> got;
      std::string error;
      MP_CHECK(readAll("sound.rar", 0x15b6d005u, got, error), "sound: opened: " + error);
      MP_CHECK(error.empty() && whole(got, 0) && whole(got, 1) && whole(got, 2),
               "sound: the three files arrive whole: " + error);
    }

    // The compressed file's checksum wrong: libarchive fails it, unarr reads
    // the archive again and fails it too, and it is said once, as damaged.
    std::map<std::string, std::string> got;
    std::string error;
    MP_CHECK(readAll("onebad.rar", 0x15b6d005u ^ 0x00010000u, got, error), "damaged: opened: " + error);
    MP_CHECK(error.find("pipe2.wav") != std::string::npos && error.find("damaged") != std::string::npos,
             "damaged: the damaged file is said: " + error);
    MP_CHECK(error.find("does not decompress") != std::string::npos,
             "damaged: by the second reading, with unarr: " + error);
    MP_CHECK(got.count(mp::OrganArchive::key("OrganInstallationPackages/000123/pipe2.wav")) == 0,
             "damaged: and it is not delivered as if it were whole");
    MP_CHECK(whole(got, 0) && whole(got, 2), "damaged: the files before and after it arrive whole");
    MP_CHECK(error.find("pipe1.wav") == std::string::npos && error.find("pipe3.wav") == std::string::npos &&
                 error.find('\n') == std::string::npos,
             "damaged: only the damaged file is said, once: " + error);
    fs::remove_all(dir, ec);
  }
};
static Rar4ChecksumRetryTest g_rar4ChecksumRetry;

// Two threads read one package, each its share, and each stops on a file the
// first reader cannot decode: both go on with the second one.
class Rar4RetrySideBySideTest final : public mp::test::Test {
public:
  Rar4RetrySideBySideTest() : Test("functional.archive.rar4-retry-side-by-side", Category::Functional) {}
  using T = SolidRar4Test;
  void run() override {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mp-rar4-side-by-side";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const std::string packed("\x00\x90\xff\x10\x7f\xe4\xb9\xfc\x27\x83\x30\x3d\x2e\x1c\xd2", 15);
    std::string b("Rar!\x1a\x07\x00", 7);
    b += T::header(std::string("\x73", 1) + T::le(0, 2) + T::le(13, 2) + std::string(6, '\0'));
    for (int i = 0; i < 2; ++i) {
      const std::string whole = T::pattern(i, 20000), n = std::to_string(i);
      b += Rar4ChecksumRetryTest::entry("P\\whole" + n + ".wav", whole, 20000, T::crc32(whole), 0x8000, '\x14', '\x30');
      b += Rar4ChecksumRetryTest::entry("P\\bad" + n + ".wav", packed, 16, 1, 0x8020, '\x1d', '\x33');
    }
    b += T::header(std::string("\x7b", 1) + T::le(0x4000, 2) + T::le(7, 2));
    std::ofstream(dir / "Twice.rar", std::ios::binary) << b;
    mp::OrganArchive a;
    std::string error;
    MP_CHECK(a.open((dir / "Twice.rar").string(), error), "opened: " + error);

    // Both have read their whole file before either comes to its bad one.
    std::atomic<int> begun{0};
    std::string why[2];
    std::vector<std::thread> readers;
    for (int i = 0; i < 2; ++i)
      readers.emplace_back([&, i] {
        const std::string n = std::to_string(i) + ".wav";
        a.read(0, {mp::OrganArchive::key("P/whole" + n), mp::OrganArchive::key("P/bad" + n)},
               [&begun](const std::string&, std::vector<char>&&) {
                 ++begun;
                 for (int waits = 0; begun < 2 && waits < 1000; ++waits)
                   std::this_thread::sleep_for(std::chrono::milliseconds(5));
                 return true;
               },
               why[i]);
      });
    for (auto& t : readers) t.join();
    MP_CHECK(begun == 2, "each whole file arrives once: " + std::to_string(begun.load()));
    for (const auto& text : why)
      MP_CHECK(text.find("does not decompress") != std::string::npos, "read again with the second reader: " + text);
    fs::remove_all(dir, ec);
  }
};
static Rar4RetrySideBySideTest g_rar4RetrySideBySide;

// Two packages of one set with the same small file: the first one's copy is
// unpacked, and every small file of the second one that is its own.
class FirstCopyStaysTest final : public mp::test::Test {
public:
  FirstCopyStaysTest() : Test("functional.archive.first-copy-stays", Category::Functional) {}
  using T = SolidRar4Test;
  void run() override {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mp-archive-first-copy";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const std::string in = "OrganInstallationPackages\\000123\\";
    std::ofstream(dir / "01_Copies.rar", std::ios::binary) << T::rar4({{in + "info.xml", "first"}, {in + "a.png", "a"}}, false);
    std::ofstream(dir / "02_Copies.rar", std::ios::binary)
        << T::rar4({{in + "info.xml", "second"}, {in + "b.png", "b"}, {in + "c.png", "c"}}, false);
    mp::OrganArchive a;
    std::string error;
    std::vector<std::string> damaged;
    MP_CHECK(a.open((dir / "01_Copies.rar").string(), error) && a.archives().size() == 2, "both open: " + error);
    MP_CHECK(a.unpackSmallFiles((dir / "out").string(), error, damaged) && damaged.empty(), "unpacked: " + error);
    const fs::path out = dir / "out" / "OrganInstallationPackages" / "000123";
    const std::vector<std::pair<std::string, std::string>> wanted = {
        {"info.xml", "first"}, {"a.png", "a"}, {"b.png", "b"}, {"c.png", "c"}};
    for (const auto& [name, text] : wanted) {
      std::ifstream file(out / name, std::ios::binary);
      const std::string got(std::istreambuf_iterator<char>(file), {});
      MP_CHECK(got == text, name + " holds \"" + got + "\"");
    }
    fs::remove_all(dir, ec);
  }
};
static FirstCopyStaysTest g_firstCopyStays;

// A RAR 4 package whose names are stored in Unicode, read in the C locale, as
// a program started from the macOS Finder is (#565, Kdousov): every file is
// listed and read, the one with an accent in its name too.
class Rar4UnicodeNamesTest final : public mp::test::Test {
public:
  Rar4UnicodeNamesTest() : Test("functional.archive.rar4-unicode-names", Category::Functional) {}
  using T = SolidRar4Test;
  // The name as RAR 4 stores it with the Unicode flag: the ASCII form, a nul,
  // then the UTF-16 form, every character as two bytes (flag bits 2).
  static std::string unicodeName(const std::string& ascii, const std::u16string& wide) {
    std::string out = ascii + std::string(1, '\0') + std::string(1, '\0');
    for (size_t i = 0; i < wide.size(); i += 4) {
      out += '\xaa';
      for (size_t j = i; j < std::min(wide.size(), i + 4); ++j) {
        out += static_cast<char>(wide[j] & 0xff);
        out += static_cast<char>(wide[j] >> 8);
      }
    }
    return out;
  }
  void run() override {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mp-rar4-unicode-names";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const std::u16string accented = u"OrganInstallationPackages\\000123\\Kdou\u0161ov.wav";
    const std::string accentedUtf8 = "OrganInstallationPackages/000123/Kdou\xc5\xa1ov.wav";
    const std::vector<std::string> data = {T::pattern(1, 3000), T::pattern(2, 2000), T::pattern(3, 1000)};
    std::string b("Rar!\x1a\x07\x00", 7);
    b += T::header(std::string("\x73", 1) + T::le(0, 2) + T::le(13, 2) + std::string(6, '\0'));
    auto add = [&](const std::string& name, unsigned flags, const std::string& d) {
      b += T::header(std::string("\x74", 1) + T::le(0x8000 | flags, 2) +
                     T::le(32 + static_cast<uint32_t>(name.size()), 2) + T::le(static_cast<uint32_t>(d.size()), 4) +
                     T::le(static_cast<uint32_t>(d.size()), 4) + std::string("\x02", 1) + T::le(T::crc32(d), 4) +
                     T::le(0x5A2E0000u, 4) + std::string("\x14\x30", 2) +
                     T::le(static_cast<uint32_t>(name.size()), 2) + T::le(0x20, 4) + name);
      b += d;
    };
    add("OrganInstallationPackages\\000123\\before.wav", 0, data[0]);
    add(unicodeName("OrganInstallationPackages\\000123\\Kdou_ov.wav", accented), 0x0200, data[1]);
    add("OrganInstallationPackages\\000123\\after.wav", 0, data[2]);
    b += T::header(std::string("\x7b", 1) + T::le(0x4000, 2) + T::le(7, 2));
    const fs::path file = dir / "unicode.rar";
    std::ofstream(file, std::ios::binary) << b;

#ifndef _WIN32
    const std::string was = std::setlocale(LC_CTYPE, nullptr);
    std::setlocale(LC_CTYPE, "C");
#endif
    mp::OrganArchive a;
    std::string error;
    const bool indexed = a.discover(file.string(), error) && a.inspect(error) && a.index(error);
    MP_CHECK(indexed, "the package is indexed: " + error);
    const std::vector<std::string> names = {"OrganInstallationPackages/000123/before.wav", accentedUtf8,
                                            "OrganInstallationPackages/000123/after.wav"};
    std::unordered_set<std::string> wanted;
    for (const auto& n : names) wanted.insert(mp::OrganArchive::key(n));
    std::map<std::string, std::string> got;
    if (indexed)
      a.read(0, wanted,
             [&got](const std::string& k, std::vector<char>&& d) {
               got[k] = std::string(d.begin(), d.end());
               return true;
             },
             error);
#ifndef _WIN32
    MP_CHECK(std::string(std::setlocale(LC_CTYPE, nullptr)) == "C", "the program's own locale is left as it was");
    std::setlocale(LC_CTYPE, was.c_str());
#endif
    MP_CHECK(error.empty(), "read with no error: " + error);
    for (size_t i = 0; i < names.size(); ++i) {
      const auto it = got.find(mp::OrganArchive::key(names[i]));
      MP_CHECK(it != got.end() && it->second == data[i], "arrives whole: " + names[i]);
    }
    fs::remove_all(dir, ec);
  }
};
static Rar4UnicodeNamesTest g_rar4UnicodeNames;

// A split RAR 4 set is listed volume by volume, side by side, from each
// volume's own headers, and its small files unpacked from the volume each
// begins in (#321: Ashton's 11 volumes, one after another, took 451 s to list
// and 458 s more to reach its last image). Three volumes; a sample runs from
// the first into the second, so the second volume begins with the rest of a
// file, which its own walk passes over.
class SplitRar4Test final : public mp::test::Test {
public:
  SplitRar4Test() : Test("functional.archive.split-rar4-at-once", Category::Functional) {}
  using T = SolidRar4Test;
  static std::string file(const std::string& name, const std::string& part, uint32_t full,
                          unsigned flags, uint32_t crc) {
    return T::header(std::string("\x74", 1) + T::le(0x8000 | flags, 2) +
                     T::le(32 + static_cast<uint32_t>(name.size()), 2) +
                     T::le(static_cast<uint32_t>(part.size()), 4) + T::le(full, 4) +
                     std::string("\x02", 1) + T::le(crc, 4) + T::le(0x5A2E0000u, 4) +
                     std::string("\x14\x30", 2) + T::le(static_cast<uint32_t>(name.size()), 2) +
                     T::le(0x20, 4) + name) +
           part;
  }
  static std::string whole(const std::string& name, const std::string& data) {
    return file(name, data, static_cast<uint32_t>(data.size()), 0, T::crc32(data));
  }
  static std::string volume(bool first, bool last, const std::string& files) {
    return std::string("Rar!\x1a\x07\x00", 7) +
           T::header(std::string("\x73", 1) + T::le(first ? 0x0101 : 0x0001, 2) + T::le(13, 2) +
                     std::string(6, '\0')) +
           files + T::header(std::string("\x7b", 1) + T::le(last ? 0x4000 : 0x4001, 2) + T::le(7, 2));
  }
  void run() override {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mp-split-rar4";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const std::string big = T::pattern(9, 60000), xml = "<Hauptwerk>split</Hauptwerk>\n";
    const std::string a = T::pattern(1, 3000), b = T::pattern(2, 4000), c = T::pattern(3, 5000);
    const std::string p = "OrganInstallationPackages\\000321\\";
    std::ofstream(dir / "Set.rar", std::ios::binary)
        << volume(true, false,
                  whole(p + "pipe1.wav", T::pattern(4, 20000)) + whole(p + "Images\\a.png", a) +
                      file(p + "big.wav", big.substr(0, 25000), 60000, 0x0002, T::crc32(big.substr(0, 25000))));
    std::ofstream(dir / "Set.r00", std::ios::binary)
        << volume(false, false,
                  file(p + "big.wav", big.substr(25000), 60000, 0x0001, T::crc32(big)) +
                      whole(p + "Images\\b.png", b) + whole("OrganDefinitions\\Set.Organ_Hauptwerk_xml", xml));
    std::ofstream(dir / "Set.r01", std::ios::binary)
        << volume(false, true, whole(p + "pipe3.wav", T::pattern(5, 20000)) + whole(p + "Images\\c.png", c));

    mp::OrganArchive arc;
    std::string error;
    const fs::path out = dir / "out";
    MP_CHECK(arc.discover((dir / "Set.rar").string(), error) && arc.inspect(error) &&
                 arc.index(error, {}, out.string()),
             "the set is listed: " + error);
    bool atOnce = false;
    for (const auto& line : arc.report())
      if (line.find("volumes at a time") != std::string::npos) atOnce = true;
    MP_CHECK(atOnce, "its volumes are listed side by side");
    std::vector<std::string> names;
    for (const auto& e : arc.entries()) names.push_back(e.path);
    const std::string q = "OrganInstallationPackages/000321/";
    MP_CHECK(names == std::vector<std::string>({q + "pipe1.wav", q + "Images/a.png", q + "big.wav",
                                                q + "Images/b.png", "OrganDefinitions/Set.Organ_Hauptwerk_xml",
                                                q + "pipe3.wav", q + "Images/c.png"}),
             "every file once, in the set's order, the one across two volumes too");
    MP_CHECK(arc.find(q + "big.wav") != nullptr && arc.find(q + "big.wav")->size == 60000,
             "a file across two volumes has its whole size");
    const fs::path early = out / "OrganInstallationPackages" / "000321" / "Images";
    MP_CHECK(fs::exists(early / "a.png") && fs::exists(early / "b.png") && fs::exists(early / "c.png") &&
                 fs::exists(out / "OrganDefinitions" / "Set.Organ_Hauptwerk_xml"),
             "each volume's small files are out when the listing ends, the second's past the rest of a file");
    std::vector<std::string> damaged;
    MP_CHECK(arc.unpackSmallFiles(out.string(), error, damaged) && damaged.empty(), "unpacked: " + error);
    auto slurp = [](const fs::path& f) {
      std::ifstream in(f, std::ios::binary);
      return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const fs::path img = out / "OrganInstallationPackages" / "000321" / "Images";
    MP_CHECK(slurp(img / "a.png") == a && slurp(img / "b.png") == b && slurp(img / "c.png") == c &&
                 slurp(out / "OrganDefinitions" / "Set.Organ_Hauptwerk_xml") == xml,
             "the artwork and the definition come out whole, from every volume");
    MP_CHECK(!fs::exists(out / "OrganInstallationPackages" / "000321" / "big.wav"), "and no sample");

    // The sample that runs from the first volume into the second reads whole
    // (#321: Ashton's four unreadable samples each crossed a volume's end).
    std::string got;
    error.clear();
    MP_CHECK(arc.read(0, {mp::OrganArchive::key(q + "big.wav")},
                      [&got](const std::string&, std::vector<char>&& bytes) {
                        got.assign(bytes.begin(), bytes.end());
                        return true;
                      },
                      error) &&
                 got == big,
             "a sample across two volumes reads whole: " + error + ", " + std::to_string(got.size()) +
                 " bytes");
    fs::remove_all(dir, ec);
  }
};
static SplitRar4Test g_splitRar4;

// A definition published as a package of its own, beside the packages that
// hold its samples, under other names (#345: BurtonBerlinDemo_ODF beside
// BurtonBerlinSurround1 and 2). Opened from either end, the definition and the
// packages it names come together; a package it does not name, and an organ
// with another name, stay out.
class DefinitionPackageTest final : public mp::test::Test {
public:
  DefinitionPackageTest() : Test("functional.archive.definition-package", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    using T = SolidRar4Test;
    const fs::path dir = fs::temp_directory_path() / "mp-definition-package";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    auto put = [&](const std::string& name, const std::vector<std::pair<std::string, std::string>>& files) {
      std::ofstream(dir / name, std::ios::binary) << T::rar4(files, false);
    };
    const std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"RequiredInstallationPackage\"><o><a>2261</a></o><o><a>2262</a></o></ObjectList>"
        "</Hauptwerk>";
    put("HillBurtonDemo_ODF.CompPkg.Hauptwerk.rar", {{"OrganDefinitions\\Hill.Organ_Hauptwerk_xml", odf}});
    put("HillBurtonSurround1.CompPkg.Hauptwerk.rar",
        {{"OrganInstallationPackages\\002261\\a.wav", T::pattern(1, 100)}});
    put("HillBurtonSurround2.CompPkg.Hauptwerk.rar",
        {{"OrganInstallationPackages\\002262\\b.wav", T::pattern(2, 100)}});
    put("HillBurtonOther.CompPkg.Hauptwerk.rar", {{"OrganInstallationPackages\\009999\\c.wav", T::pattern(3, 100)}});
    put("Elsewhere.CompPkg.Hauptwerk.rar", {{"OrganInstallationPackages\\002261\\d.wav", T::pattern(4, 100)}});

    auto opened = [&](const std::string& name) {
      mp::OrganArchive a;
      std::string error;
      std::set<std::string> names;
      if (!a.discover((dir / name).string(), error)) return names;
      for (const auto& group : a.archives()) names.insert(fs::path(group.front()).filename().string());
      return names;
    };
    const std::set<std::string> all = {"HillBurtonDemo_ODF.CompPkg.Hauptwerk.rar",
                                       "HillBurtonSurround1.CompPkg.Hauptwerk.rar",
                                       "HillBurtonSurround2.CompPkg.Hauptwerk.rar"};
    MP_CHECK(opened("HillBurtonDemo_ODF.CompPkg.Hauptwerk.rar") == all,
             "the definition package brings the two packages it names, and no others");
    MP_CHECK(opened("HillBurtonSurround1.CompPkg.Hauptwerk.rar") == all,
             "a sample package brings the definition that needs it, and the definition's other package");
    MP_CHECK(opened("Elsewhere.CompPkg.Hauptwerk.rar").size() == 1,
             "an organ under another name stays apart, though it carries the same package");
    fs::remove_all(dir, ec);
  }
};
static DefinitionPackageTest g_definitionPackage;

// A patch beside a set's parts: Patch01_AVO-Vorosbereny holds three corrected
// samples of package 002546 and no definition, beside the two demo parts that
// hold the definition and the rest. Opened from the patch or from a part, the
// three come together, the patch first, so its copy of a sample is the one
// read. A patch to another package stays out.
class PatchBesideSetTest final : public mp::test::Test {
public:
  PatchBesideSetTest() : Test("functional.archive.patch-beside-set", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    using T = SolidRar4Test;
    const fs::path dir = fs::temp_directory_path() / "mp-patch-beside-set";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    auto put = [&](const std::string& name, const std::vector<std::pair<std::string, std::string>>& files) {
      std::ofstream(dir / name, std::ios::binary) << T::rar4(files, false);
    };
    const std::string p = "OrganInstallationPackages\\002546\\";
    put("01_AVO-Vorosbereny_demo.Organ.CompPkg.Hauptwerk.rar",
        {{p + "front\\051-d#.wav", T::pattern(1, 100)},
         {"OrganDefinitions\\Vorosbereny.Organ_Hauptwerk_xml", "<Hauptwerk>v</Hauptwerk>"}});
    put("02_AVO-Vorosbereny_demo.Organ.CompPkg.Hauptwerk.rar", {{p + "rear\\051-d#.wav", T::pattern(2, 100)}});
    put("Patch01_AVO-Vorosbereny.Organ.CompPkg.Hauptwerk.rar",
        {{p + "front\\051-d#.wav", T::pattern(9, 100)}, {p + "rear\\051-d#.wav", T::pattern(8, 100)}});
    put("Patch02_AVO-Other.Organ.CompPkg.Hauptwerk.rar",
        {{"OrganInstallationPackages\\009999\\a.wav", T::pattern(3, 100)}});

    const std::string patch = "Patch01_AVO-Vorosbereny.Organ.CompPkg.Hauptwerk.rar";
    for (const std::string opened : {patch, std::string("01_AVO-Vorosbereny_demo.Organ.CompPkg.Hauptwerk.rar")}) {
      mp::OrganArchive arc;
      std::string error;
      MP_CHECK(arc.discover((dir / opened).string(), error) && arc.inspect(error) && arc.index(error),
               opened + " opens: " + error);
      std::vector<std::string> names;
      std::string listed;
      for (const auto& group : arc.archives()) {
        names.push_back(fs::path(group.front()).filename().string());
        listed += " " + names.back();
      }
      MP_CHECK(names.size() == 3 && names.front() == patch,
               opened + ": the patch and both parts, the patch first:" + listed);
      MP_CHECK(arc.find("OrganDefinitions/Vorosbereny.Organ_Hauptwerk_xml") != nullptr,
               opened + ": the definition is found in a part");
      for (const char* s : {"front/051-d#.wav", "rear/051-d#.wav"}) {
        const auto* e = arc.find(std::string("OrganInstallationPackages/002546/") + s);
        MP_CHECK(e != nullptr && e->archive == 0, opened + ": the patch's " + s + " is the one read");
      }
    }
    fs::remove_all(dir, ec);
  }
};
static PatchBesideSetTest g_patchBesideSet;

// Two volumes from different copies of a set: the first ends partway through
// one file and the second continues another. The file across them is lost,
// and the player is told the volumes do not belong together (St Mary
// Portsea's demo).
class MismatchedRar4Test final : public mp::test::Test {
public:
  MismatchedRar4Test() : Test("functional.archive.rar4-volumes-mismatched", Category::Functional) {}
  using T = SolidRar4Test;
  using S = SplitRar4Test;
  void run() override {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mp-mismatched-rar4";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const std::string big = T::pattern(9, 60000), other = T::pattern(7, 60000);
    const std::string xml = "<Hauptwerk>mismatched</Hauptwerk>\n";
    std::ofstream(dir / "Set.rar", std::ios::binary)
        << S::volume(true, false,
                     S::whole("OrganDefinitions\\Set.Organ_Hauptwerk_xml", xml) +
                         S::file("077-F.wav", big.substr(0, 25000), 60000, 0x0002, T::crc32(big.substr(0, 25000))));
    std::ofstream(dir / "Set.r00", std::ios::binary)
        << S::volume(false, true,
                     S::file("074-D.wav", other.substr(25000), 60000, 0x0001, T::crc32(other)) +
                         S::whole("pipe2.wav", T::pattern(5, 20000)));

    mp::OrganArchive arc;
    std::string error;
    MP_CHECK(arc.discover((dir / "Set.rar").string(), error) && arc.inspect(error) && arc.index(error),
             "the set is listed: " + error);
    error.clear();
    bool got2 = false;
    const bool read = arc.read(0, {mp::OrganArchive::key("077-F.wav"), mp::OrganArchive::key("pipe2.wav")},
                               [&got2](const std::string& k, std::vector<char>&&) {
                                 if (k == mp::OrganArchive::key("pipe2.wav")) got2 = true;
                                 return true;
                               },
                               error);
    MP_CHECK(!read, "the file across the two volumes does not read");
    MP_CHECK(error.find("Set.r00 does not follow Set.rar: Set.rar ends partway through 077-F.wav, "
                        "and Set.r00 continues 074-D.wav") != std::string::npos,
             "the error names both volumes and both files: " + error);
    MP_CHECK(got2, "the next volume's own files still read");
    fs::remove_all(dir, ec);
  }
};
static MismatchedRar4Test g_mismatchedRar4;

// A cancelled load stops the archive walk at the next file it passes, wanted
// or not (#1139): with a few stops chosen, the next wanted sample in a solid
// set can lie gigabytes on, and the load ran there before it heard the cancel.
class ArchiveReadStopsTest final : public mp::test::Test {
public:
  ArchiveReadStopsTest() : Test("functional.archive.read-stops-between-files", Category::Functional) {}
  using T = SolidRar4Test;
  using S = SplitRar4Test;
  void run() override {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mp-archive-read-stops";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    std::string files = S::whole("OrganDefinitions\\Set.Organ_Hauptwerk_xml", "<Hauptwerk>stops</Hauptwerk>\n") +
                        S::whole("first.wav", T::pattern(3, 4000));
    for (int i = 0; i < 6; ++i) files += S::whole("skipped" + std::to_string(i) + ".wav", T::pattern(4 + i, 4000));
    files += S::whole("last.wav", T::pattern(11, 4000));
    // One archive on its own: a main header without the volume flag.
    std::ofstream(dir / "Set.rar", std::ios::binary)
        << std::string("Rar!\x1a\x07\x00", 7) +
               T::header(std::string("\x73", 1) + T::le(0, 2) + T::le(13, 2) + std::string(6, '\0')) + files +
               T::header(std::string("\x7b", 1) + T::le(0x4000, 2) + T::le(7, 2));

    mp::OrganArchive arc;
    std::string error;
    MP_CHECK(arc.discover((dir / "Set.rar").string(), error) && arc.inspect(error) && arc.index(error),
             "the set is listed: " + error);
    const std::unordered_set<std::string> wanted = {mp::OrganArchive::key("first.wav"),
                                                    mp::OrganArchive::key("last.wav")};
    std::vector<std::string> got;
    auto deliver = [&got](const std::string& k, std::vector<char>&&) {
      got.push_back(k);
      return true;
    };

    // Not stopped: both wanted files arrive.
    error.clear();
    MP_CHECK(arc.read(0, wanted, deliver, error, [] { return false; }) && got.size() == 2,
             "both files read when nothing stops the walk: " + error);

    // Stopped once the first file is in: the walk ends among the skipped
    // files, asked once for each file it passes.
    got.clear();
    error.clear();
    int askedAfterStop = 0;
    const bool read = arc.read(0, wanted, deliver, error, [&] {
      if (got.empty()) return false;
      ++askedAfterStop;
      return true;
    });
    MP_CHECK(read && error.empty(), "a stopped walk is no error: " + error);
    MP_CHECK(got == std::vector<std::string>({mp::OrganArchive::key("first.wav")}),
             "the file past the skipped ones never arrives: " + std::to_string(got.size()) + " delivered");
    MP_CHECK(askedAfterStop == 1, "the walk ends at the first file after the stop: asked " +
                                      std::to_string(askedAfterStop) + " times after it");
    fs::remove_all(dir, ec);
  }
};
static ArchiveReadStopsTest g_archiveReadStops;

// A package is read by as many threads as processors, each with a share of its
// files; a solid one by one thread, which begins before the others. Every file
// arrives once, with its own bytes.
class ArchiveSharesTest final : public mp::test::Test {
public:
  ArchiveSharesTest() : Test("functional.archive.shares", Category::Functional) {}
  using T = SolidRar4Test;
  void run() override {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mp-archive-shares";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    std::vector<std::pair<std::string, std::string>> loose, chained;
    std::map<std::string, std::string> all;
    for (int i = 0; i < 30; ++i) {
      loose.push_back({"Loose\\P" + std::to_string(i) + ".wav", T::pattern(i, 1000 + 700 * (i % 7))});
      if (i < 12) chained.push_back({"Chained\\P" + std::to_string(i) + ".wav", T::pattern(50 + i, 9000)});
    }
    for (const auto* files : {&loose, &chained})
      for (const auto& [name, bytes] : *files) all[mp::OrganArchive::key(name)] = bytes;
    std::ofstream(dir / "01_Shared.rar", std::ios::binary) << T::rar4(loose, false);
    std::ofstream(dir / "02_Shared.rar", std::ios::binary) << T::rar4(chained, true);

    mp::OrganArchive arc;
    std::string error;
    MP_CHECK(arc.open((dir / "01_Shared.rar").string(), error) && arc.archives().size() == 2, "both packages open: " + error);
    std::vector<std::unordered_set<std::string>> wanted(2);
    for (const auto& e : arc.entries()) wanted[e.archive].insert(mp::OrganArchive::key(e.path));
    const size_t solid = mp::inspectArchive(arc.archives()[0].front()).solid ? 0 : 1;

    for (const size_t threads : {size_t(1), size_t(4), size_t(16), size_t(100)}) {
      const std::string label = std::to_string(threads) + " threads: ";
      const auto shares = arc.shares(wanted, threads);
      size_t ofSolid = 0, ofLoose = 0, names = 0;
      std::set<std::string> different;
      for (const auto& s : shares) {
        ++(s.archive == solid ? ofSolid : ofLoose);
        names += s.wanted.size();
        different.insert(s.wanted.begin(), s.wanted.end());
        int64_t bytes = 0;
        for (const auto& name : s.wanted) bytes += static_cast<int64_t>(all.at(name).size());
        MP_CHECK(bytes == s.bytes && !s.wanted.empty(), label + "a share knows its size");
      }
      MP_CHECK(names == all.size() && different.size() == all.size(), label + "every file is in one share: " + std::to_string(names));
      MP_CHECK(ofSolid == 1, label + "the solid package is one share");
      MP_CHECK(ofLoose <= threads && 2 * ofLoose >= std::min(threads, loose.size()), label + "the other is cut in " + std::to_string(ofLoose));
      MP_CHECK(std::is_sorted(shares.begin(), shares.end(), [](const auto& x, const auto& y) { return x.bytes > y.bytes; }),
               label + "the largest comes first");

      std::mutex lock;
      std::map<std::string, std::string> got;
      std::atomic<size_t> next{0};
      std::atomic<int> twice{0}, bad{0};
      std::vector<std::thread> pool;
      for (int t = 0; t < 4; ++t)
        pool.emplace_back([&] {
          for (size_t s; (s = next++) < shares.size();) {
            std::string why;
            if (!arc.read(shares[s].archive, shares[s].wanted,
                          [&](const std::string& name, std::vector<char>&& bytes) {
                            const std::lock_guard<std::mutex> hold(lock);
                            if (!got.emplace(name, std::string(bytes.begin(), bytes.end())).second) ++twice;
                            return true;
                          },
                          why))
              ++bad;
          }
        });
      for (auto& t : pool) t.join();
      MP_CHECK(bad == 0 && twice == 0 && got == all, label + "every file arrives once, with its own bytes");
    }
    wanted[1 - solid].clear();
    MP_CHECK(arc.shares(wanted, 8).size() == 1 && arc.shares({}, 8).empty(), "a package with nothing wanted has no share");
    fs::remove_all(dir, ec);
  }
};
static ArchiveSharesTest g_archiveShares;

// The checksum of a package's files is taken sixteen bytes at a time. It is
// right for every length, and one changed bit anywhere is still noticed.
class ArchiveChecksumTest final : public mp::test::Test {
public:
  ArchiveChecksumTest() : Test("functional.archive.checksum", Category::Functional) {}
  using T = SolidRar4Test;
  void run() override {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mp-archive-checksum";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    // The files of a package that arrive without a word against them.
    const auto sound = [&](const std::string& package) {
      std::ofstream(dir / "Checked.rar", std::ios::binary) << package;
      mp::OrganArchive arc;
      std::string error;
      size_t files = 0;
      if (!arc.open((dir / "Checked.rar").string(), error)) return files;
      std::unordered_set<std::string> wanted;
      for (const auto& e : arc.entries()) wanted.insert(mp::OrganArchive::key(e.path));
      arc.read(0, wanted, [&](const std::string&, std::vector<char>&&) { return ++files > 0; }, error);
      return files;
    };
    std::vector<std::pair<std::string, std::string>> files;
    for (int n = 1; n <= 70; ++n) files.push_back({"L" + std::to_string(n) + ".wav", T::pattern(n, n)});
    for (int n : {65535, 65536, 65537, 200003}) files.push_back({"L" + std::to_string(n) + ".wav", T::pattern(n, n)});
    MP_CHECK(sound(T::rar4(files, false)) == files.size(), "files of every length have the checksum their package gives");

    const std::string one = T::pattern(7, 37);
    const std::string package = T::rar4({{"One.wav", one}}, false);
    const size_t at = package.find(one);
    MP_CHECK(at != std::string::npos && sound(package) == 1, "one file, whole");
    for (size_t i = 0; i < one.size(); ++i) {
      std::string damaged = package;
      damaged[at + i] = static_cast<char>(damaged[at + i] ^ (1 << (i % 8)));
      MP_CHECK(sound(damaged) == 0, "a bit changed in byte " + std::to_string(i) + " is noticed");
    }
    fs::remove_all(dir, ec);
  }
};
static ArchiveChecksumTest g_archiveChecksum;

// A volume of the right size with a bad stretch inside: its headers stop
// making sense partway through. The files after that point are lost, and the
// player is told which volume to download again (St Mary Portsea's demo,
// whose .r00 was unreadable from 57.9 MB on).
class DamagedRar4VolumeTest final : public mp::test::Test {
public:
  DamagedRar4VolumeTest() : Test("functional.archive.rar4-volume-damaged", Category::Functional) {}
  using T = SolidRar4Test;
  using S = SplitRar4Test;
  void run() override {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mp-damaged-rar4";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const std::string big = T::pattern(9, 60000), xml = "<Hauptwerk>damaged</Hauptwerk>\n";
    std::ofstream(dir / "Set.rar", std::ios::binary)
        << S::volume(true, false,
                     S::whole("OrganDefinitions\\Set.Organ_Hauptwerk_xml", xml) +
                         S::file("big.wav", big.substr(0, 25000), 60000, 0x0002, T::crc32(big.substr(0, 25000))));
    // The second volume: the rest of big.wav, one whole file, then a run of
    // zeros where the next header should be, as a download leaves a stretch
    // it never wrote.
    std::string second = S::volume(false, true,
                                   S::file("big.wav", big.substr(25000), 60000, 0x0001, T::crc32(big)) +
                                       S::whole("pipe2.wav", T::pattern(5, 20000)) +
                                       S::whole("pipe3.wav", T::pattern(6, 20000)));
    std::ofstream(dir / "Set.r00", std::ios::binary) << second;

    // Listed whole, as from a saved index; then the bad stretch, same size.
    mp::OrganArchive arc;
    std::string error;
    MP_CHECK(arc.discover((dir / "Set.rar").string(), error) && arc.inspect(error) && arc.index(error),
             "the set is listed: " + error);
    const size_t at = second.find("pipe3.wav") - 32;  // the header of pipe3.wav
    std::fill(second.begin() + static_cast<std::ptrdiff_t>(at), second.end(), '\0');
    std::ofstream(dir / "Set.r00", std::ios::binary | std::ios::trunc) << second;
    error.clear();
    bool got2 = false;
    const bool read = arc.read(0,
                               {mp::OrganArchive::key("big.wav"), mp::OrganArchive::key("pipe2.wav"),
                                mp::OrganArchive::key("pipe3.wav")},
                               [&got2](const std::string& k, std::vector<char>&&) {
                                 if (k == mp::OrganArchive::key("pipe2.wav")) got2 = true;
                                 return true;
                               },
                               error);
    MP_CHECK(got2, "the files before the damage read");
    MP_CHECK(!read, "the file after the damage does not");
    char atMb[32];
    std::snprintf(atMb, sizeof atMb, "%.1f MB", static_cast<double>(at) / 1e6);
    MP_CHECK(error.find(std::string("Set.r00 is damaged from ") + atMb + " on") != std::string::npos &&
                 error.find("Download that volume again.") != std::string::npos,
             "the error names the volume and where it breaks: " + error);
    fs::remove_all(dir, ec);
  }
};
static DamagedRar4VolumeTest g_damagedRar4Volume;

// A set opened once from one disk and later from a copy on another is read
// from the copy: its saved index follows the volumes by name and size, not
// by the place they were first opened (Buckeburg, copied from D to C, still
// read its samples from D).
class ArchiveMovedTest final : public mp::test::Test {
public:
  ArchiveMovedTest() : Test("functional.archive.moved", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mp-archive-moved";
    fs::remove_all(dir);
    fs::create_directories(dir / "first");
    fs::create_directories(dir / "copy");
    const std::string body = SolidRar4Test::rar4(
        {{"OrganDefinitions/Tiny.Organ_Hauptwerk_xml", "<Hauptwerk/>"},
         {"OrganInstallationPackages/000123/pipe.wav", SolidRar4Test::pattern(1, 5000)}},
        false);
    std::ofstream(dir / "first" / "Set.rar", std::ios::binary) << body;
    std::string error;
    const std::string index = (dir / "index.txt").string();
    {
      mp::OrganArchive a;
      MP_CHECK(a.discover((dir / "first" / "Set.rar").string(), error) && a.index(error) && a.saveIndex(index),
               "indexed where it was first opened: " + error);
    }
    fs::copy_file(dir / "first" / "Set.rar", dir / "copy" / "Set.rar");
    fs::remove(dir / "first" / "Set.rar");
    {
      mp::OrganArchive a;
      MP_CHECK(a.discover((dir / "copy" / "Set.rar").string(), error), "the copy is found: " + error);
      MP_CHECK(a.loadIndexFor(index), "the saved index serves the copy, the first place gone");
      MP_CHECK(!a.archives().empty() && fs::path(a.archives()[0][0]) == dir / "copy" / "Set.rar",
               "and it is read from the copy");
      MP_CHECK(a.find("OrganInstallationPackages/000123/pipe.wav") != nullptr, "with every file");
    }
    std::ofstream(dir / "copy" / "Set.rar", std::ios::binary | std::ios::app) << "x";
    {
      mp::OrganArchive a;
      MP_CHECK(a.discover((dir / "copy" / "Set.rar").string(), error) && !a.loadIndexFor(index),
               "a volume of another size is not the same set");
    }
    fs::remove_all(dir);
  }
};
static ArchiveMovedTest g_archiveMoved;

// The package chooser lists .7z and .zip beside .rar: a jOrgan set comes as
// a .7z. Picked there, it said "no archive found at <its path>"; it now names
// the format and the way in, the organ definition inside.
class SevenZipPickedTest final : public mp::test::Test {
public:
  SevenZipPickedTest() : Test("functional.archive.7z-zip-picked", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mp-archive-7z";
    fs::remove_all(dir);
    fs::create_directories(dir);
    std::ofstream(dir / "j3.20_Hinners_1905.7z", std::ios::binary) << std::string("7z\xBC\xAF\x27\x1C", 6);
    std::ofstream(dir / "GOSet.zip", std::ios::binary) << "PK\x03\x04";
    for (const char* name : {"j3.20_Hinners_1905.7z", "GOSet.zip"}) {
      mp::OrganArchive a;
      std::string error;
      MP_CHECK(!a.discover((dir / name).string(), error), std::string(name) + " is not opened");
      MP_CHECK(error.find(name) != std::string::npos && error.find("Extract it") != std::string::npos &&
                   error.find(".disposition") != std::string::npos,
               std::string("the message names the file and the way in: ") + error);
      MP_CHECK(error.find(std::string(name).find(".7z") != std::string::npos ? "7-Zip archive" : "ZIP archive") !=
                   std::string::npos,
               "and the format: " + error);
    }
    mp::OrganArchive a;
    std::string error;
    MP_CHECK(!a.discover((dir / "Nothing.rar").string(), error) && error.find("no archive found") == 0,
             "a missing package keeps its message: " + error);
    fs::remove_all(dir);
  }
};
static SevenZipPickedTest g_sevenZipPicked;

// A RAR 4 volume can be padded after its end-of-archive block -- St.
// Maximin's first volume has 18 zero bytes there. Read as one stream with the
// next volume, the padding sat where that volume's marker belongs, and
// libarchive stopped at the first file split across the boundary: "Bad RAR
// file", and the set never opened. Each volume is now read only as far as its
// end block. Built here byte by byte, a file split across the two volumes.
class PaddedVolumeTest final : public mp::test::Test {
public:
  PaddedVolumeTest() : Test("functional.archive.padded-volumes", Category::Functional) {}
  using T = SolidRar4Test;
  static std::string file(const std::string& name, const std::string& data, uint32_t total,
                          uint32_t crc, unsigned flags) {
    return T::header(std::string("\x74", 1) + T::le(0x8000 | flags, 2) +
                     T::le(32 + static_cast<uint32_t>(name.size()), 2) +
                     T::le(static_cast<uint32_t>(data.size()), 4) + T::le(total, 4) +
                     std::string("\x02", 1) + T::le(crc, 4) + T::le(0x5A2E0000u, 4) +
                     std::string("\x14\x30", 2) + T::le(static_cast<uint32_t>(name.size()), 2) +
                     T::le(0x20, 4) + name) +
           data;
  }
  static std::string volume(unsigned mainFlags, const std::string& files, unsigned endFlags) {
    return std::string("Rar!\x1a\x07\x00", 7) +
           T::header(std::string("\x73", 1) + T::le(mainFlags, 2) + T::le(13, 2) + std::string(6, '\0')) +
           files + T::header(std::string("\x7b", 1) + T::le(endFlags, 2) + T::le(7, 2));
  }
  void run() override {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mp-padded-volumes";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const std::string a = T::pattern(4, 3000), b = T::pattern(5, 9000);
    const std::string b1 = b.substr(0, 4000), b2 = b.substr(4000);
    const std::string bName = "OrganInstallationPackages\\000123\\split.wav";
    const uint32_t total = static_cast<uint32_t>(b.size());
    const std::string crcOf1 = b1;  // a part's own CRC; the last part carries the whole file's
    std::ofstream(dir / "Pad.rar", std::ios::binary)
        << volume(0x0101,
                  file("OrganDefinitions\\Pad.Organ_Hauptwerk_xml", a, static_cast<uint32_t>(a.size()),
                       T::crc32(a), 0) +
                      file(bName, b1, total, T::crc32(crcOf1), 0x0002),
                  0x0001)
        << std::string(18, '\0');
    std::ofstream(dir / "Pad.r00", std::ios::binary)
        << volume(0x0001, file(bName, b2, total, T::crc32(b), 0x0001), 0x0000);

    mp::OrganArchive arc;
    std::string error;
    MP_CHECK(arc.discover((dir / "Pad.rar").string(), error) && arc.archives().size() == 1 &&
                 arc.archives()[0].size() == 2,
             "the two volumes are one set: " + error);
    MP_CHECK(arc.inspect(error), "the set passes inspection: " + error);
    MP_CHECK(arc.index(error), "the padding after the first volume's end is not read as the "
                               "second volume: " + error);
    MP_CHECK(arc.entries().size() == 2, "both files are listed");
    std::string got;
    const std::unordered_set<std::string> wanted = {mp::OrganArchive::key("OrganInstallationPackages/000123/split.wav")};
    MP_CHECK(arc.read(0, wanted,
                      [&got](const std::string&, std::vector<char>&& bytes) {
                        got.assign(bytes.begin(), bytes.end());
                        return true;
                      },
                      error),
             "read: " + error);
    MP_CHECK(got == b, "the file split across the volumes comes out whole");
    fs::remove_all(dir, ec);
  }
};
static PaddedVolumeTest g_paddedVolumes;

// A GrandOrgue wave tremulant is the pipes recorded with it running: those
// takes make a twin rank that the tremulant's switch swaps in. And an attack
// for quick repetition is chosen by the time since the pipe let go.
class GrandOrgueTakesTest final : public mp::test::Test {
public:
  GrandOrgueTakesTest() : Test("functional.odf.grandorgue-takes", Category::Functional) {}
  void run() override {
    const std::string organ =
        "[Organ]\nChurchName=T\nHasPedals=N\nNumberOfManuals=1\nNumberOfRanks=1\n"
        "NumberOfTremulants=1\nNumberOfWindchestGroups=1\n"
        "[Tremulant001]\nName=Trem\nTremulantType=Wave\n"
        "[WindchestGroup001]\nName=W\nNumberOfTremulants=1\nTremulant001=1\n"
        "[Rank001]\nName=P\nFirstMidiNoteNumber=36\nNumberOfLogicalPipes=1\nWindchestGroup=1\n"
        "Pipe001=plain.wav\nPipe001IsTremulant=0\nPipe001AttackCount=2\n"
        "Pipe001Attack001=trem.wav\nPipe001Attack001IsTremulant=1\n"
        "Pipe001Attack002=quick.wav\nPipe001Attack002IsTremulant=0\n"
        "Pipe001Attack002MaxTimeSinceLastRelease=150\n"
        "[Manual001]\nName=I\nNumberOfLogicalKeys=1\nNumberOfAccessibleKeys=1\n"
        "FirstAccessibleKeyMIDINoteNumber=36\nNumberOfStops=1\nStop001=1\nNumberOfTremulants=1\n"
        "Tremulant001=1\n"
        "[Stop001]\nName=P\nNumberOfRanks=1\nRank001=1\nNumberOfAccessiblePipes=1\n";
    const auto rep = mp::convertGrandOrgueText(organ);
    MP_CHECK(rep.ok, rep.error);
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(rep.xml, "t.organ", o, m, d), "converted definition must load");
    MP_CHECK(m.ranks.count(1001) && m.ranks.count(61001), "the tremulant takes make a twin rank");
    const auto& entry = m.stops.at(2001).ranks.at(0);
    MP_CHECK(entry.alternateRankId == 61001 && entry.alternateSwitchId != 0 &&
                 entry.retriggerOnAlternate,
             "the stop swaps to the twin on the tremulant's switch, re-sounding held notes");
    const std::unordered_set<mp::Id> drawn{2001};
    const std::unordered_set<mp::Id> tremOn{entry.alternateSwitchId};
    MP_CHECK(mp::resolvePipes(m, 2, 36, drawn).at(0).rankId == 1001, "without it, the plain take");
    MP_CHECK(mp::resolvePipes(m, 2, 36, drawn, &tremOn).at(0).rankId == 61001,
             "with it, the take recorded with the tremulant");
    // The plain rank: the normal attack for a note after a rest, the quick
    // one only within 150 ms of the pipe letting go.
    const auto& attacks = m.ranks.at(1001).pipes.at(0).layers.at(0).attacks;
    MP_CHECK(attacks.size() == 2, "the plain rank has the plain and the quick attack");
    MP_CHECK(attacks[0].minTimeSinceCloseMs == 151 && attacks[1].minTimeSinceCloseMs == 0,
             "after a rest of more than 150 ms the normal attack, sooner the quick one");
    MP_CHECK(m.ranks.at(61001).pipes.at(0).layers.at(0).attacks.size() == 1,
             "the twin has only the tremulant take");
    MP_CHECK(m.tremulantPipes.empty(), "a wave tremulant modulates nothing itself");
  }
};
static GrandOrgueTakesTest g_grandOrgueTakes;

#ifdef MP_TEST_HAS_AUDIO
// A composite definition plays a package that comes with another organ
// (#289): the Jehmlich composite plays the Kecskemet set's samples, which are
// in that set's archive in the folder beside it. The archive is found by the
// package in its headers, joined, and the pipe sounds; the place is kept for
// the next load.
class CompositeDefinitionTest final : public mp::test::Test {
public:
  CompositeDefinitionTest() : Test("functional.archive.composite-definition", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    const fs::path base = fs::temp_directory_path() / "mp-composite";
    std::error_code ec;
    fs::remove_all(base, ec);
    fs::create_directories(base / "Composite" / "OrganDefinitions");
    fs::create_directories(base / "Composite" / "Kecskemet");
    fs::create_directories(base / "Composite" / "Elsewhere");
    fs::create_directories(base / "Beside");

    // The other organ's archive: one looping tone, in a package no real set
    // uses, so only this archive carries it, whatever this machine has opened.
    juce::MemoryBlock wav;
    {
      juce::WavAudioFormat fmt;
      auto* os = new juce::MemoryOutputStream(wav, false);
      juce::StringPairArray meta;
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", "1000");
      meta.set("Loop0End", "47000");
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os, 48000.0, 1, 16, meta, 0));
      juce::AudioBuffer<float> tone(1, 48000);
      for (int i = 0; i < 48000; ++i)
        tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 130.81 * i / 48000.0)));
      w->writeFromAudioSampleBuffer(tone, 0, 48000);
    }
    const std::string tone(static_cast<const char*>(wav.getData()), wav.getSize());
    std::ofstream(base / "Composite" / "Kecskemet" / "01_Kecskemet_demo.Organ.CompPkg.Hauptwerk.rar", std::ios::binary)
        << SolidRar4Test::rar4({{"OrganInstallationPackages\\900289\\Principal\\036-C.wav", tone}}, false);
    // An organ carrying another package stays out, its name outside ASCII:
    // on Windows a name in the system's code page stopped the search.
    std::ofstream(base / "Composite" / "Elsewhere" / mp::pathOf("V\xc3\xb6r\xc3\xb6sbereny.CompPkg.Hauptwerk.rar"), std::ios::binary)
        << SolidRar4Test::rar4({{"OrganInstallationPackages\\009999\\x.wav", tone}}, false);

    const fs::path odf = base / "Composite" / "OrganDefinitions" / "Composite.Organ_Hauptwerk_xml";
    std::ofstream(odf) <<
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Composite</Identification_Name>"
        "<Identification_UniqueOrganID>289</Identification_UniqueOrganID></_General></ObjectList>"
        "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
        "<InstallationPackageID>900289</InstallationPackageID><Name>Kecskemet</Name></RequiredInstallationPackage></ObjectList>"
        "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>900289</InstallationPackageID>"
        "<SampleFilename>Principal\\036-C.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
        "<Pitch_ExactSamplePitch>130.81</Pitch_ExactSamplePitch></Sample>"
        "<Sample><SampleID>102</SampleID><InstallationPackageID>900288</InstallationPackageID>"
        "<SampleFilename>Own\\037-C#.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
        "<Pitch_ExactSamplePitch>138.59</Pitch_ExactSamplePitch></Sample></ObjectList>"
        "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>Principal</Name></Rank>"
        "<Rank><RankID>202</RankID><Name>Own</Name></Rank></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\"><Pipe_SoundEngine01><PipeID>301</PipeID><RankID>201</RankID>"
        "<NormalMIDINoteNumber>36</NormalMIDINoteNumber></Pipe_SoundEngine01>"
        "<Pipe_SoundEngine01><PipeID>302</PipeID><RankID>202</RankID>"
        "<NormalMIDINoteNumber>37</NormalMIDINoteNumber></Pipe_SoundEngine01></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\"><Pipe_SoundEngine01_Layer><LayerID>401</LayerID>"
        "<PipeID>301</PipeID></Pipe_SoundEngine01_Layer>"
        "<Pipe_SoundEngine01_Layer><LayerID>402</LayerID><PipeID>302</PipeID></Pipe_SoundEngine01_Layer></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\"><Pipe_SoundEngine01_AttackSample><UniqueID>501</UniqueID>"
        "<LayerID>401</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>"
        "<Pipe_SoundEngine01_AttackSample><UniqueID>502</UniqueID><LayerID>402</LayerID><SampleID>102</SampleID>"
        "</Pipe_SoundEngine01_AttackSample></ObjectList>"
        "<ObjectList ObjectType=\"Keyboard\"><Keyboard><KeyboardID>701</KeyboardID><Name>Great</Name>"
        "<DefaultInputOutputKeyboardAsgnCode>2</DefaultInputOutputKeyboardAsgnCode>"
        "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey>"
        "<Hint_PrimaryAssociatedDivisionID>801</Hint_PrimaryAssociatedDivisionID></Keyboard></ObjectList>"
        "<ObjectList ObjectType=\"Division\"><Division><DivisionID>801</DivisionID><Name>Great</Name></Division></ObjectList>"
        "<ObjectList ObjectType=\"Stop\"><Stop><StopID>901</StopID><Name>Principal 8</Name><DivisionID>801</DivisionID>"
        "<ControllingSwitchID>1101</ControllingSwitchID></Stop></ObjectList>"
        "<ObjectList ObjectType=\"StopRank\"><StopRank><StopID>901</StopID><RankID>201</RankID>"
        "<MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
        "<NumberOfMappedDivisionInputNodes>61</NumberOfMappedDivisionInputNodes></StopRank>"
        "<StopRank><StopID>901</StopID><RankID>202</RankID>"
        "<MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
        "<NumberOfMappedDivisionInputNodes>61</NumberOfMappedDivisionInputNodes></StopRank></ObjectList>"
        "<ObjectList ObjectType=\"Switch\"><Switch><SwitchID>1101</SwitchID><Name>Principal 8</Name>"
        "<Latching>Y</Latching></Switch></ObjectList></Hauptwerk>";

    // The composite's own sample, in its own package beside the definition.
    fs::create_directories(base / "Composite" / "OrganInstallationPackages" / "900288" / "Own");
    std::ofstream(base / "Composite" / "OrganInstallationPackages" / "900288" / "Own" / "037-C#.wav", std::ios::binary)
        << tone;
    const juce::File odfFile(juce::String(odf.string()));
    for (int round = 0; round < 2; ++round) {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(odfFile);
      proc.prepareToPlay(48000.0, 256);
      const auto r = proc.loadOrgan(odfFile, 0, false);
      MP_CHECK(r.ok, "the composite loads");
      MP_CHECK(r.samples.missing == 0, "its sample comes from the other organ's archive, round " + std::to_string(round) +
                                           ": " + std::to_string(r.samples.missing) + " missing");
      bool warned = false;
      for (const auto& w : r.diagnostics.warnings) warned = warned || w.find("900289") != std::string::npos;
      MP_CHECK(!warned, "and the package is not reported as missing");
      proc.clearChannelAssignments();
      proc.setKeyboardForChannel(1, 701);
      proc.setStopEngaged(901, true);
      juce::AudioBuffer<float> buf(2, 256);
      juce::MidiBuffer on;
      on.addEvent(juce::MidiMessage::noteOn(1, 36, 0.8f), 0);
      proc.processBlock(buf, on);
      for (int i = 0; i < 4; ++i) {
        juce::MidiBuffer none;
        proc.processBlock(buf, none);
      }
      MP_CHECK(proc.voiceStats().activeVoices == 1, "and the pipe sounds");
      settings.deleteFile();
    }
    std::string record;
    std::getline(std::ifstream(base / "Composite" / "joined-packages.txt"), record);
    MP_CHECK(record.find("01_Kecskemet_demo") != std::string::npos, "the place is kept for the next load: " + record);

    // Elsewhere: in the package folder, then where the player points to.
    int asked = 0;
    std::string askedFor;
    bool unreported = true;
    auto load = [&](const fs::path& packageFolder, std::function<std::string()> answer) {
      mp::MasterpieceProcessor proc;
      proc.usePackageDirectory(juce::File(juce::String(packageFolder.string())));
      if (answer)
        proc.packageAsker = [&, answer](const std::string& package, const std::string& name, const std::string&) {
          ++asked;
          askedFor = package + " " + name;
          return answer();
        };
      proc.prepareToPlay(48000.0, 256);
      const auto r = proc.loadOrgan(odfFile, 0, false);
      proc.settingsFileFor(odfFile).deleteFile();
      MP_CHECK(r.ok, "the composite loads");
      unreported = true;
      for (const auto& w : r.diagnostics.warnings) unreported = unreported && w.find("900289") == std::string::npos;
      return r.samples.missing;
    };
    const fs::path stored = base / "Store" / "Kecskemet" / "01_Kecskemet_demo.Organ.CompPkg.Hauptwerk.rar";
    fs::create_directories(stored.parent_path());
    fs::rename(base / "Composite" / "Kecskemet" / "01_Kecskemet_demo.Organ.CompPkg.Hauptwerk.rar", stored);
    fs::remove(base / "Composite" / "joined-packages.txt");
    MP_CHECK(load(base / "Store", nullptr) == 0, "a folder in the package folder holds the other organ");

    const fs::path far = base / "Beside" / "deep" / "far" / "01_Kecskemet_demo.Organ.CompPkg.Hauptwerk.rar";
    fs::create_directories(far.parent_path());
    fs::rename(stored, far);
    fs::remove(base / "Composite" / "joined-packages.txt");
    MP_CHECK(load(base / "Store", [&] { return far.string(); }) == 0, "the archive the player chose plays");
    MP_CHECK(asked == 1 && askedFor == "900289 Kecskemet", "asked once, by number and name: " + askedFor);
    MP_CHECK(load({}, [&] { return std::string(); }) == 0 && asked == 1, "and kept: not asked again");

    fs::remove(far);
    fs::remove(base / "Composite" / "joined-packages.txt");
    load({}, [&] { return std::string(); });
    MP_CHECK(asked == 2 && !unreported, "played without it when the player says so, and the package reported");
    load({}, [&] { return std::string(); });
    MP_CHECK(asked == 2, "and that answer is kept: not asked again");
    MP_CHECK(fs::remove(base / "Composite" / "packages-played-without.txt"), "kept beside the organ");

    // Four levels below the folder beside the organ: further than the search goes.
    const fs::path installed = base / "Beside" / "deep" / "far" / "Installed";
    fs::create_directories(installed / "OrganInstallationPackages" / "900289" / "Principal");
    std::ofstream(installed / "OrganInstallationPackages" / "900289" / "Principal" / "036-C.wav", std::ios::binary)
        << tone;
    MP_CHECK(load({}, [&] { return installed.string(); }) == 0 && asked == 3, "the folder the player chose plays");
    MP_CHECK(load({}, nullptr) == 0, "and is kept for the next load");

    // A cache written while the package was missing holds the composite's own
    // sample only; once the package is found the load reads it again.
    fs::remove_all(installed);
    fs::remove(base / "Composite" / "package-folders.txt");
    fs::remove(base / "Composite" / "joined-packages.txt");
    auto loaded = [&] {
      mp::MasterpieceProcessor proc;
      proc.setCacheMode(mp::SampleLibrary::CacheMode::Single);
      proc.prepareToPlay(48000.0, 256);
      const auto r = proc.loadOrgan(odfFile, 0, false);
      proc.settingsFileFor(odfFile).deleteFile();
      return r.samples.loaded;
    };
    MP_CHECK(loaded() == 1, "without the package, its own sample");
    std::ofstream(base / "Composite" / "Kecskemet" / "01_Kecskemet_demo.Organ.CompPkg.Hauptwerk.rar", std::ios::binary)
        << SolidRar4Test::rar4({{"OrganInstallationPackages\\900289\\Principal\\036-C.wav", tone}}, false);
    const int both = loaded();
    MP_CHECK(both == 2, "with it found, both samples, not the cache of one: " + std::to_string(both));
    fs::remove_all(base, ec);
  }
};
static CompositeDefinitionTest g_compositeDefinition;

// A package found away from the organ brings its console images as well as
// its samples: out of an archive joined to the organ, unpacked once, and out
// of a folder. An organ folder set by hand to a place without the packages
// drew no console at all.
class ConsoleImagesElsewhereTest final : public mp::test::Test {
public:
  ConsoleImagesElsewhereTest() : Test("functional.archive.console-images-elsewhere", Category::Functional) {}

  static std::string png(juce::Colour colour) {
    juce::Image img(juce::Image::RGB, 40, 60, true);
    img.clear(img.getBounds(), colour);
    juce::MemoryOutputStream out;
    juce::PNGImageFormat().writeImageToStream(img, out);
    return {static_cast<const char*>(out.getData()), out.getDataSize()};
  }

  void run() override {
    namespace fs = std::filesystem;
    juce::MessageManager::getInstance();
    const fs::path base = fs::temp_directory_path() / "mp-console-elsewhere";
    std::error_code ec;
    fs::remove_all(base, ec);
    const fs::path organ = base / "Library" / "Organ", empty = base / "Library" / "ByHand",
                   store = base / "Library" / "Archives";
    fs::create_directories(organ / "OrganDefinitions");
    fs::create_directories(empty);
    fs::create_directories(store);
    const juce::File dataBefore = mp::dataFolder();
    mp::setDataFolder(juce::File(juce::String(base.string())).getChildFile("data"));
    struct Restore {
      juce::File data;
      ~Restore() { mp::setDataFolder(data); }
    } restore{dataBefore};

    juce::MemoryBlock wav;
    {
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::AudioFormatWriter> w(
          fmt.createWriterFor(new juce::MemoryOutputStream(wav, false), 48000.0, 1, 16, {}, 0));
      juce::AudioBuffer<float> tone(1, 4800);
      tone.clear();
      tone.setSample(0, 10, 0.5f);
      w->writeFromAudioSampleBuffer(tone, 0, 4800);
    }
    const std::string tone(static_cast<const char*>(wav.getData()), wav.getSize());
    const fs::path archive = store / "01_Farorgan.CompPkg.Hauptwerk.rar";
    std::ofstream(archive, std::ios::binary)
        << SolidRar4Test::rar4({{"OrganInstallationPackages\\900301\\pipe\\036-C.wav", tone},
                                {"OrganInstallationPackages\\900301\\Images\\Knob.png", png(juce::Colours::red)}},
                               false);
    const fs::path odf = organ / "OrganDefinitions" / "Elsewhere.Organ_Hauptwerk_xml";
    std::ofstream(odf) <<
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Elsewhere</Identification_Name>"
        "<Identification_UniqueOrganID>301</Identification_UniqueOrganID></_General></ObjectList>"
        "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
        "<InstallationPackageID>900301</InstallationPackageID><Name>Core</Name></RequiredInstallationPackage></ObjectList>"
        "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>900301</InstallationPackageID>"
        "<SampleFilename>pipe\\036-C.wav</SampleFilename></Sample></ObjectList>"
        "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>Principal</Name></Rank></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\"><Pipe_SoundEngine01><PipeID>301</PipeID><RankID>201</RankID>"
        "<NormalMIDINoteNumber>36</NormalMIDINoteNumber></Pipe_SoundEngine01></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\"><Pipe_SoundEngine01_Layer><LayerID>401</LayerID>"
        "<PipeID>301</PipeID></Pipe_SoundEngine01_Layer></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\"><Pipe_SoundEngine01_AttackSample><UniqueID>501</UniqueID>"
        "<LayerID>401</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample></ObjectList>"
        "<ObjectList ObjectType=\"DisplayPage\"><DisplayPage><PageID>1</PageID><Name>Console</Name></DisplayPage></ObjectList>"
        "<ObjectList ObjectType=\"ImageSet\"><ImageSet><ImageSetID>10</ImageSetID><Name>Knob</Name>"
        "<InstallationPackageID>900301</InstallationPackageID></ImageSet></ObjectList>"
        // The case differs from the file's, as sets made on Windows have it.
        "<ObjectList ObjectType=\"ImageSetElement\"><ImageSetElement><ImageSetID>10</ImageSetID>"
        "<ImageIndexWithinSet>1</ImageIndexWithinSet><BitmapFilename>\\images\\knob.png</BitmapFilename></ImageSetElement></ObjectList>"
        "<ObjectList ObjectType=\"ImageSetInstance\"><ImageSetInstance><ImageSetInstanceID>20</ImageSetInstanceID>"
        "<Name>Knob</Name><ImageSetID>10</ImageSetID><DefaultImageIndexWithinSet>1</DefaultImageIndexWithinSet>"
        "<DisplayPageID>1</DisplayPageID><ScreenLayerNumber>1</ScreenLayerNumber>"
        "<LeftXPosPixels>0</LeftXPosPixels><TopYPosPixels>0</TopYPosPixels></ImageSetInstance></ObjectList></Hauptwerk>";
    const juce::File odfFile(juce::String(odf.string()));

    // The colour drawn in the middle of the knob, after a load.
    auto drawn = [&](const fs::path& byHand, bool graphicsOnly) {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      const juce::File settings = proc.settingsFileFor(odfFile);
      settings.deleteFile();
      if (!byHand.empty()) {
        settings.getParentDirectory().createDirectory();
        settings.replaceWithText("root " + juce::String(byHand.string()) + "\n");
      }
      const auto r = proc.loadOrgan(odfFile, 0, graphicsOnly);
      MP_CHECK(r.ok, "the organ loads");
      MP_CHECK(byHand.empty() || proc.organRootDir() == juce::File(juce::String(byHand.string())).getFullPathName().toStdString(),
               "with the folder set by hand");
      if (!graphicsOnly) MP_CHECK(r.samples.missing == 0, "its sample is found");
      mp::ui::ConsoleView console(proc);
      console.setSize(100, 100);
      const auto shot = console.createComponentSnapshot(console.getLocalBounds(), true, 1.0f);
      settings.deleteFile();
      return shot.getPixelAt(20, 30).withAlpha(1.0f);
    };
    const fs::path artwork = base / "data" / "Artwork";
    auto unpacked = [&] {
      size_t n = 0;
      for (fs::recursive_directory_iterator it(artwork, ec), end; !ec && it != end; it.increment(ec))
        if (it->path().filename() == "Knob.png") ++n;
      return n;
    };

    MP_CHECK(drawn(empty, false) == juce::Colours::red, "a folder set by hand: the image comes out of the joined archive");
    MP_CHECK(unpacked() == 1, "unpacked in the Artwork folder");
    MP_CHECK(!fs::exists(empty / "OrganInstallationPackages"), "and the folder set by hand gets no images");
    MP_CHECK(drawn(empty, true) == juce::Colours::red, "a load of the console alone finds it again");
    MP_CHECK(drawn({}, false) == juce::Colours::red, "the same from the organ's own folder");
    MP_CHECK(unpacked() == 1, "and it is unpacked once");

    // Unpacked in part: done again.
    for (fs::directory_iterator it(artwork, ec), end; !ec && it != end; it.increment(ec)) {
      fs::remove(it->path() / "complete.txt");
      fs::remove_all(it->path() / "OrganInstallationPackages");
    }
    MP_CHECK(drawn({}, false) == juce::Colours::red, "an unpack that did not finish is done again");

    // The organ's own image wins over the one found elsewhere.
    const fs::path own = organ / "OrganInstallationPackages" / "900301" / "Images";
    fs::create_directories(own);
    std::ofstream(own / "Knob.png", std::ios::binary) << png(juce::Colours::blue);
    MP_CHECK(drawn({}, false) == juce::Colours::blue, "the organ's own image comes first");
    MP_CHECK(drawn(empty, false) == juce::Colours::blue,
             "and a folder set by hand without images falls back on the definition's own");
    fs::remove_all(organ / "OrganInstallationPackages");

    // A package in a folder of its own, no archive anywhere.
    fs::remove(archive);
    fs::remove_all(artwork);
    for (const auto& dir : {organ, empty}) fs::remove(dir / "joined-packages.txt");
    const fs::path package = base / "Library" / "Unpacked" / "OrganInstallationPackages" / "900301";
    fs::create_directories(package / "pipe");
    fs::create_directories(package / "Images");
    std::ofstream(package / "pipe" / "036-C.wav", std::ios::binary) << tone;
    std::ofstream(package / "Images" / "Knob.png", std::ios::binary) << png(juce::Colours::lime);
    MP_CHECK(drawn(empty, false) == juce::Colours::lime, "the image comes from the folder the package was found in");
    MP_CHECK(!fs::exists(artwork), "with nothing unpacked");
    fs::remove_all(base, ec);
  }
};
static ConsoleImagesElsewhereTest g_consoleImagesElsewhere;

// An organ whose folders and archive are named outside ASCII. On Windows a
// path made from a UTF-8 string went through the system's code page: the
// archive "AVO-Vörösbereny_IR" was "not found", and an organ under such a
// folder would have found none of its samples. On Linux and macOS the names
// were already right; this holds them there and checks them on Windows.
class PathsOutsideAsciiTest final : public mp::test::Test {
public:
  PathsOutsideAsciiTest() : Test("functional.paths.outside-ascii", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    const fs::path base = fs::temp_directory_path() / "mp-utf8";
    std::error_code ec;
    fs::remove_all(base, ec);
    // Names spelt in UTF-8 bytes: MSVC reads a source file in the system's
    // code page, and a letter written as itself would arrive as two.
    const fs::path folder = base / mp::pathOf("V\xc3\xb6r\xc3\xb6sbereny");
    const fs::path samples = folder / "OrganInstallationPackages" / "900290" / mp::pathOf("Princip\xc3\xa1l");
    fs::create_directories(folder / "OrganDefinitions");
    fs::create_directories(samples);

    juce::MemoryBlock wav;
    {
      juce::WavAudioFormat fmt;
      auto* os = new juce::MemoryOutputStream(wav, false);
      juce::StringPairArray meta;
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", "1000");
      meta.set("Loop0End", "47000");
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os, 48000.0, 1, 16, meta, 0));
      juce::AudioBuffer<float> tone(1, 48000);
      for (int i = 0; i < 48000; ++i)
        tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 130.81 * i / 48000.0)));
      w->writeFromAudioSampleBuffer(tone, 0, 48000);
    }
    const std::string tone(static_cast<const char*>(wav.getData()), wav.getSize());
    std::ofstream(samples / "036-C.wav", std::ios::binary) << tone;

    const std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>V\xc3\xb6r\xc3\xb6sbereny</Identification_Name>"
        "<Identification_UniqueOrganID>290</Identification_UniqueOrganID></_General></ObjectList>"
        "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>900290</InstallationPackageID>"
        "<SampleFilename>Princip\xc3\xa1l\\036-C.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
        "<Pitch_ExactSamplePitch>130.81</Pitch_ExactSamplePitch></Sample></ObjectList>"
        "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>Principal</Name></Rank></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\"><Pipe_SoundEngine01><PipeID>301</PipeID><RankID>201</RankID>"
        "<NormalMIDINoteNumber>36</NormalMIDINoteNumber></Pipe_SoundEngine01></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\"><Pipe_SoundEngine01_Layer><LayerID>401</LayerID>"
        "<PipeID>301</PipeID></Pipe_SoundEngine01_Layer></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\"><Pipe_SoundEngine01_AttackSample><UniqueID>501</UniqueID>"
        "<LayerID>401</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample></ObjectList>"
        "<ObjectList ObjectType=\"Keyboard\"><Keyboard><KeyboardID>701</KeyboardID><Name>Great</Name>"
        "<DefaultInputOutputKeyboardAsgnCode>2</DefaultInputOutputKeyboardAsgnCode>"
        "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey>"
        "<Hint_PrimaryAssociatedDivisionID>801</Hint_PrimaryAssociatedDivisionID></Keyboard></ObjectList>"
        "<ObjectList ObjectType=\"Division\"><Division><DivisionID>801</DivisionID><Name>Great</Name></Division></ObjectList>"
        "<ObjectList ObjectType=\"Stop\"><Stop><StopID>901</StopID><Name>Principal 8</Name><DivisionID>801</DivisionID>"
        "<ControllingSwitchID>1101</ControllingSwitchID></Stop></ObjectList>"
        "<ObjectList ObjectType=\"StopRank\"><StopRank><StopID>901</StopID><RankID>201</RankID>"
        "<MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
        "<NumberOfMappedDivisionInputNodes>61</NumberOfMappedDivisionInputNodes></StopRank></ObjectList>"
        "<ObjectList ObjectType=\"Switch\"><Switch><SwitchID>1101</SwitchID><Name>Principal 8</Name>"
        "<Latching>Y</Latching></Switch></ObjectList></Hauptwerk>";
    const fs::path definition = folder / "OrganDefinitions" / mp::pathOf("V\xc3\xb6r\xc3\xb6sbereny.Organ_Hauptwerk_xml");
    std::ofstream(definition, std::ios::binary) << odf;


    auto fileOf = [](const fs::path& p) { return juce::File(juce::String::fromUTF8(mp::utf8Of(p).c_str())); };
    {
      mp::MasterpieceProcessor proc;
      const juce::File odfFile = fileOf(definition);
      proc.prepareToPlay(48000.0, 256);
      const auto r = proc.loadOrgan(odfFile, 0, false);
      proc.settingsFileFor(odfFile).deleteFile();
      MP_CHECK(r.ok, "an organ in a folder named outside ASCII loads: " + r.error);
      MP_CHECK(r.samples.loaded == 1 && r.samples.missing == 0,
               "and finds its sample: " + std::to_string(r.samples.loaded) + " loaded, " +
                   std::to_string(r.samples.missing) + " missing");
    }

    // The same organ in an archive named outside ASCII.
    const fs::path archive = base / mp::pathOf("AVO-V\xc3\xb6r\xc3\xb6sbereny_demo.Organ.CompPkg.Hauptwerk.rar");
    std::ofstream(archive, std::ios::binary) << SolidRar4Test::rar4(
        {{"OrganDefinitions\\Vorosbereny.Organ_Hauptwerk_xml", odf},
         {"OrganInstallationPackages\\900290\\Princip\xc3\xa1l\\036-C.wav", tone}},
        false);
    mp::OrganArchive opened;
    std::string error;
    MP_CHECK(opened.discover(mp::utf8Of(archive), error), "an archive named outside ASCII is found: " + error);
    {
      mp::MasterpieceProcessor proc;
      juce::String openError;
      const auto definitions = proc.openPackagedOrgan(fileOf(archive), openError);
      MP_CHECK(definitions.size() == 1, "and opens: " + openError.toStdString());
      if (definitions.size() == 1) {
        proc.prepareToPlay(48000.0, 256);
        const auto r = proc.loadOrgan(definitions[0], 0, false);
        proc.settingsFileFor(definitions[0]).deleteFile();
        MP_CHECK(r.ok && r.samples.loaded == 1, "and plays its sample from the archive: " +
                                                    std::to_string(r.samples.loaded) + " loaded");
      }
    }
    fs::remove_all(base, ec);
  }
};
static PathsOutsideAsciiTest g_pathsOutsideAscii;

// Organs opened from their archives are unpacked beside the sample caches
// when the player chose a folder for them, so the program's large files go
// to one drive of the player's choice (#1166). A set unpacked before the
// choice stays where it is, and is not unpacked a second time.
class PackagedOnCacheDriveTest final : public mp::test::Test {
public:
  PackagedOnCacheDriveTest() : Test("functional.archive.packaged-on-cache-drive", Category::Functional) {}

  void run() override {
    const auto base =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-packaged-on-cache-drive");
    base.deleteRecursively();
    const auto data = base.getChildFile("data"), cache = base.getChildFile("cache");
    data.createDirectory();
    struct Restore {
      juce::File previous, base;
      ~Restore() {
        mp::setDataFolder(previous);
        base.deleteRecursively();
      }
    } restore{mp::dataFolder(), base};
    mp::setDataFolder(data);

    const juce::File minimal(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    const auto archive = base.getChildFile("Test.Organ.CompPkg.Hauptwerk.rar");
    {
      const auto bytes = SolidRar4Test::rar4(
          {{"OrganDefinitions\\Test.Organ_Hauptwerk_xml", minimal.loadFileAsString().toStdString()}}, false);
      archive.replaceWithData(bytes.data(), bytes.size());
    }
    auto openIn = [&](const juce::File& chosen) {
      mp::MasterpieceProcessor proc;
      proc.setCacheDirectory(chosen);
      juce::String error;
      const auto definitions = proc.openPackagedOrgan(archive, error);
      MP_CHECK(definitions.size() == 1, "the package opens: " + error.toStdString());
      return definitions.isEmpty() ? juce::File() : definitions[0];
    };

    const auto first = openIn({});
    MP_CHECK(first.isAChildOf(data.getChildFile("Packaged")),
             "with no folder chosen, unpacked in the program's folder: " + first.getFullPathName().toStdString());

    const auto again = openIn(cache);
    MP_CHECK(again == first, "a folder chosen later leaves the set where it was: " +
                                 again.getFullPathName().toStdString());

    data.getChildFile("Packaged").deleteRecursively();
    const auto moved = openIn(cache);
    MP_CHECK(moved.isAChildOf(cache.getChildFile("Packaged")),
             "a set unpacked now goes beside the caches: " + moved.getFullPathName().toStdString());

    mp::MasterpieceProcessor proc;
    proc.setCacheDirectory(cache);
    MP_CHECK(proc.packagedRoots().size() == 2 && proc.packagedRoots()[0] == cache.getChildFile("Packaged"),
             "both places are counted, the chosen one first");
  }
};
static PackagedOnCacheDriveTest g_packagedOnCacheDrive;

// A Hauptwerk 3 package carries its definition encrypted (.hbx): opening it
// says the definition is encrypted, with its name, and not that there is none
// (Haverhill).
class EncryptedDefinitionTest final : public mp::test::Test {
public:
  EncryptedDefinitionTest() : Test("functional.archive.encrypted-definition", Category::Functional) {}

  void run() override {
    const auto base =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-encrypted-definition");
    base.deleteRecursively();
    base.createDirectory();
    const auto data = base.getChildFile("data");
    data.createDirectory();
    struct Restore {
      juce::File previous, base;
      ~Restore() {
        mp::setDataFolder(previous);
        base.deleteRecursively();
      }
    } restore{mp::dataFolder(), base};
    mp::setDataFolder(data);

    const auto open = [&](const char* name, const std::vector<std::pair<std::string, std::string>>& files) {
      const auto archive = base.getChildFile(name);
      const auto bytes = SolidRar4Test::rar4(files, false);
      archive.replaceWithData(bytes.data(), bytes.size());
      mp::MasterpieceProcessor proc;
      juce::String error;
      const auto definitions = proc.openPackagedOrgan(archive, error);
      MP_CHECK(definitions.isEmpty(), std::string(name) + " opens no definition");
      return error.toStdString();
    };

    for (const std::string name : {"Old-Evaluation.Organ.Hauptwerk.hbx", "Evaluation.Organ_Hauptwerk_hbx"}) {
      const auto encrypted =
          open("Old.Organ.CompPkg.Hauptwerk.rar",
               {{"OrganDefinitions\\" + name, std::string(64, 'x')},
                {"OrganInstallationPackages\\000958\\PackageID000958.InstallationPackageDefinition.Hauptwerk.xml",
                 "<Hauptwerk/>"}});
      MP_CHECK(encrypted.find("is encrypted (" + name + ")") != std::string::npos,
               "the encrypted definition is named: " + encrypted);
      MP_CHECK(encrypted.find("no organ definition file") == std::string::npos,
               "and not reported missing: " + encrypted);
    }

    const auto none = open("Samples.Organ.CompPkg.Hauptwerk.rar",
                           {{"OrganInstallationPackages\\000959\\Principal\\036-C.wav", std::string(64, 'x')}});
    MP_CHECK(none.find("no organ definition file") != std::string::npos,
             "a package with no definition still says so: " + none);
  }
};
static EncryptedDefinitionTest g_encryptedDefinition;

// A GrandOrgue definition kept in a Hauptwerk package's sample folder
// (Norrfjarden, #637): its root is that folder, two below the one the package
// was unpacked into, and it names its samples from there. Opened from the
// package, it read none of them and every stop was silent. Nor did it find one
// written "./Principal/036-C.wav", which a disk opens as it stands.
class GrandOrgueInPackageFolderTest final : public mp::test::Test {
public:
  GrandOrgueInPackageFolderTest()
    : Test("functional.archive.grandorgue-in-sample-folder", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    const fs::path base = fs::temp_directory_path() / "mp-go-in-sample-folder";
    std::error_code ec;
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);

    juce::MemoryBlock wav;
    {
      juce::WavAudioFormat fmt;
      auto* os = new juce::MemoryOutputStream(wav, false);
      juce::StringPairArray meta;
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", "1000");
      meta.set("Loop0End", "47000");
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os, 48000.0, 1, 16, meta, 0));
      juce::AudioBuffer<float> tone(1, 48000);
      for (int i = 0; i < 48000; ++i)
        tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 130.81 * i / 48000.0)));
      w->writeFromAudioSampleBuffer(tone, 0, 48000);
    }
    const std::string tone(static_cast<const char*>(wav.getData()), wav.getSize());
    const std::string organ =
        "[Organ]\r\nChurchName=T\r\nHasPedals=N\r\nNumberOfManuals=1\r\nNumberOfRanks=1\r\n"
        "NumberOfWindchestGroups=1\r\n[WindchestGroup001]\r\nName=W\r\n"
        "[Rank001]\r\nName=P\r\nFirstMidiNoteNumber=36\r\nNumberOfLogicalPipes=3\r\n"
        "Pipe001=Principal\\036-C.wav\r\n"
        "Pipe002=./Principal/037-C#.wav\r\n"
        "Pipe003=..\\900291\\.\\Principal\\038-D.wav\r\n"
        "[Manual001]\r\nName=I\r\nNumberOfLogicalKeys=3\r\nNumberOfAccessibleKeys=3\r\n"
        "FirstAccessibleKeyMIDINoteNumber=36\r\nNumberOfStops=1\r\nStop001=1\r\n"
        "[Stop001]\r\nName=Principal\r\nNumberOfRanks=1\r\nRank001=1\r\nNumberOfAccessiblePipes=3\r\n";
    const fs::path archive = base / "Nested.Organ.CompPkg.Hauptwerk.rar";
    std::ofstream(archive, std::ios::binary) << SolidRar4Test::rar4(
        {{"OrganInstallationPackages\\900291\\Nested.organ", organ},
         {"OrganInstallationPackages\\900291\\Principal\\036-C.wav", tone},
         {"OrganInstallationPackages\\900291\\Principal\\037-C#.wav", tone},
         {"OrganInstallationPackages\\900291\\Principal\\038-D.wav", tone}},
        false);

    mp::MasterpieceProcessor proc;
    juce::String openError;
    const auto definitions =
        proc.openPackagedOrgan(juce::File(juce::String::fromUTF8(mp::utf8Of(archive).c_str())), openError);
    MP_CHECK(definitions.size() == 1, "the package opens: " + openError.toStdString());
    if (definitions.size() == 1) {
      proc.prepareToPlay(48000.0, 256);
      const auto r = proc.loadOrgan(definitions[0], 0, false);
      const juce::File unpacked = definitions[0].getParentDirectory().getParentDirectory().getParentDirectory();
      proc.settingsFileFor(definitions[0]).deleteFile();
      MP_CHECK(r.ok, "the definition loads: " + r.error);
      MP_CHECK(r.samples.loaded == 3 && r.samples.missing == 0,
               "and plays its samples from the package: " + std::to_string(r.samples.loaded) + " loaded, " +
                   std::to_string(r.samples.missing) + " missing");
      if (unpacked.getChildFile("masterpiece-archive.txt").existsAsFile()) unpacked.deleteRecursively();
    }
    fs::remove_all(base, ec);
  }
};
static GrandOrgueInPackageFolderTest g_grandOrgueInPackageFolder;
#endif  // MP_TEST_HAS_AUDIO
