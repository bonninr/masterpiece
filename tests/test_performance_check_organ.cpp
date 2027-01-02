// The performance check (#1422) on a loaded organ: every stop drawn and the
// voice limit that follows the computer off while it plays, the chord on the
// organ's own keys, and at the end the player's registration and settings
// back, every key up, and a report to copy.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_core/TestSound.h"
#include "../src/mp_ui/PerformanceCheckWindow.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>
#include <memory>
#include <string>

using mp::test::Category;

namespace {

class PerformanceCheckOrganTest final : public mp::test::Test {
public:
  PerformanceCheckOrganTest() : Test("functional.diagnostics.performance-check", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-performance-check");
    root.deleteRecursively();
    const auto defs = root.getChildFile("OrganDefinitions");
    const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    defs.createDirectory();
    pkg.createDirectory();
    const juce::File odf = defs.getChildFile("minimal.Organ_Hauptwerk_xml");
    juce::File(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml").copyFileTo(odf);
    for (const char* name : {"001-C.wav", "001-C_Trem.wav"}) {
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile(name).createOutputStream());
      juce::StringPairArray meta;
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", "1000");
      meta.set("Loop0End", "47000");
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
      juce::AudioBuffer<float> tone(1, 48000);
      for (int i = 0; i < 48000; ++i)
        tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 130.81 * i / 48000.0)));
      w->writeFromAudioSampleBuffer(tone, 0, 48000);
    }
    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
    const bool autoWas = proc.autoVoiceLimit();
    proc.setAutoVoiceLimit(true);
    const bool everyWas = proc.everyProcessor(), quickWas = proc.quickSleep();
    MP_CHECK(!proc.stopEngaged(901), "the stop is in before the check");
    // A small limit of the player's: the check measures past it.
    const int polyphonyWas = proc.polyphonyLimit();
    proc.setPolyphonyLimit(128);

    juce::AudioBuffer<float> buf(2, 256);
    const auto block = [&] {
      buf.clear();
      juce::MidiBuffer none;
      proc.processBlock(buf, none);
    };

    mp::ui::ProcessorPerfRig rig(proc);
    mp::PerformanceCheck::Timing t;
    t.settleMs = 50;
    t.strikeMs = 30;
    t.levelMs = 100;
    mp::PerformanceCheck check(rig, t);
    int64_t now = 0;
    check.start(now, {mp::PerformanceCheck::Option::EveryProcessor, mp::PerformanceCheck::Option::QuickSleep});
    MP_CHECK(rig.keyCount() == 61, "the chord can reach the manual's 61 keys: " + std::to_string(rig.keyCount()));
    MP_CHECK(proc.stopEngaged(901), "the full organ: the stop drawn");
    MP_CHECK(!proc.autoVoiceLimit(), "the voice limit that follows the computer off while it measures");
    MP_CHECK(proc.polyphonyLifted() && proc.voicePoolSize() > 128 && rig.voiceLimit() > 128,
             "the player's limit lifted while it measures: a pool of " + std::to_string(proc.voicePoolSize()));
    MP_CHECK(proc.polyphonyLimit() == 128, "and the player's limit is still the one to save");
    int most = 0;
    bool sawOther = false;
    for (int i = 0; i < 20000 && check.running(); ++i) {
      now += 10;
      block();
      check.tick(now);
      most = std::max(most, proc.soundingVoices());
      if (proc.everyProcessor() != everyWas) sawOther = true;
    }
    MP_CHECK(check.done() && !check.running(), "the check ends");
    MP_CHECK(check.runs().size() >= 6, "your settings and two options, twice: " + std::to_string(check.runs().size()));
    MP_CHECK(most > 0, "the chord sounded the organ: " + std::to_string(most) + " voices");
    MP_CHECK(sawOther, "every logical processor turned the other way for its run");
    MP_CHECK(!proc.stopEngaged(901), "the registration back: the stop in again");
    MP_CHECK(proc.autoVoiceLimit(), "the voice limit that follows the computer on again");
    MP_CHECK(proc.everyProcessor() == everyWas && proc.quickSleep() == quickWas, "the player's settings back");
    // What the program itself tries on this computer.
    for (const auto o : mp::ui::ProcessorPerfRig::available())
      MP_CHECK(o == mp::PerformanceCheck::Option::EveryProcessor ||
                   (o == mp::PerformanceCheck::Option::Realtime && mp::MasterpieceProcessor::realtimeThreadsSupported()) ||
                   (o == mp::PerformanceCheck::Option::QuickSleep &&
                    (juce::SystemStats::getOperatingSystemType() & juce::SystemStats::MacOSX) != 0),
               "real-time threads, every processor, and quick sleep on a Mac");
    MP_CHECK(!proc.polyphonyLifted() && proc.voicePool() == 128 && proc.voicePoolSize() == 128,
             "the player's limit back, the pool built again at it: " + std::to_string(proc.voicePoolSize()));
    // Apply: the voices the computer reached, as the polyphony limit.
    {
      mp::PerformanceCheck::Run late;
      late.voices = 900;
      late.late = true;
      MP_CHECK(mp::ui::applyPerfVoices(proc, late) == 900 && proc.polyphonyLimit() == 900,
               "a run ended by a late block sets the limit to its voices");
      mp::PerformanceCheck::Run top;
      top.voices = 300;
      top.reachedTop = true;
      MP_CHECK(mp::ui::applyPerfVoices(proc, top) == 0 && proc.polyphonyLimit() == 900,
               "a run that ran out of keys first lowers no limit");
    }
    proc.setPolyphonyLimit(polyphonyWas);
    for (int i = 0; i < 2000 && proc.soundingVoices() > 0; ++i) block();
    MP_CHECK(proc.soundingVoices() == 0, "every key up: silence after the releases");
    const auto report = mp::ui::perfCheckReport(proc, check);
    MP_CHECK(report.contains("Your settings again") && report.contains(quickWas ? "Quick sleep off" : "Quick sleep on") &&
                 report.contains("Voice limit") && report.contains("Build: ") &&
                 report.contains("Operating system: ") && report.contains("CPU: ") &&
                 report.contains("logical processors") && report.contains("Loading: ") && report.contains("-bit") &&
                 (report.contains("stereo") || report.contains("mono")) && report.contains("compression") && report.contains("releases "),
             "a report to copy:\n" + report.toStdString());
    // The sound settings that change the voices (#1622).
    MP_CHECK(report.contains("Polyphony limit: ") && report.contains("Prefetch: ") &&
                 report.contains("Sound realism: Fastest"),
             "the report names the polyphony limit, prefetch and sound realism:\n" + report.toStdString());
    proc.setWindRealism(3);
    proc.setPipeFlow(1.5f);
    const auto changed = mp::ui::perfCheckReport(proc, check);
    MP_CHECK(changed.contains("Sound realism: Most realistic") && changed.contains("Pipe wind flow: 150%"),
             "a changed realism and wind flow show:\n" + changed.toStdString());
    proc.setWindRealism(1);
    proc.setPipeFlow(1.0f);

    proc.setAutoVoiceLimit(autoWas);
    proc.releaseResources();
    settings.deleteFile();
    root.deleteRecursively();
  }
};
static PerformanceCheckOrganTest g_performanceCheckOrgan;

// The silent check renders its own engine at the player's rate and block.
// Read back as 0, its pacer rendered empty blocks and the generated organ
// sounded no voice: every run measured nothing.
class BenchCheckRateTest final : public mp::test::Test {
public:
  BenchCheckRateTest() : Test("functional.diagnostics.bench-check-rate", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    mp::MasterpieceProcessor player;
    player.setRateAndBufferSizeDetails(44100.0, 128);
    player.prepareToPlay(44100.0, 128);
    mp::ui::BenchCheck check(player);
    check.start();
    const auto* bench = check.bench();
    MP_CHECK(bench != nullptr && bench->getSampleRate() == 44100.0 && bench->getBlockSize() == 128,
             "the bench engine runs at the player's rate and block: " +
                 std::to_string(bench != nullptr ? bench->getSampleRate() : 0.0) + ", " +
                 std::to_string(bench != nullptr ? bench->getBlockSize() : 0));
    check.stop();
  }
};
static BenchCheckRateTest g_benchCheckRate;

// A Hauptwerk definition that lists each key in the KeyboardKey table and
// states no key count for its manual, as Friesach, Alessandria, Washington
// and Bückeburg do: the check found no key to play on them.
class PerformanceCheckListedKeysTest final : public mp::test::Test {
public:
  PerformanceCheckListedKeysTest()
      : Test("functional.diagnostics.performance-check-listed-keys", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-performance-check-keys");
    root.deleteRecursively();
    const auto defs = root.getChildFile("OrganDefinitions");
    const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    defs.createDirectory();
    pkg.createDirectory();
    juce::String text = juce::File(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml").loadFileAsString();
    const int firstNote = 30;
    MP_CHECK(text.contains("<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys>"), "the fixture generates its keys");
    text = text.replace("      <KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys>\n", "")
               .replace("      <KeyGen_MIDINoteNumberOfFirstKey>30</KeyGen_MIDINoteNumberOfFirstKey>\n", "")
               .replace("<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys>", "")
               .replace("<KeyGen_MIDINoteNumberOfFirstKey>30</KeyGen_MIDINoteNumberOfFirstKey>", "");
    juce::String keys = "  <ObjectList ObjectType=\"KeyboardKey\">\n";
    for (int i = 0; i < 61; ++i)
      keys << "    <KeyboardKey><KeyboardID>701</KeyboardID><SwitchID>" << (5000 + i)
           << "</SwitchID><NormalMIDINoteNumber>" << (firstNote + i) << "</NormalMIDINoteNumber></KeyboardKey>\n";
    keys << "  </ObjectList>\n";
    text = text.replace("  <ObjectList ObjectType=\"Division\">", keys + "  <ObjectList ObjectType=\"Division\">");
    const juce::File odf = defs.getChildFile("listed-keys.Organ_Hauptwerk_xml");
    MP_CHECK(odf.replaceWithText(text), "the definition written");
    for (const char* name : {"001-C.wav", "001-C_Trem.wav"}) {
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile(name).createOutputStream());
      juce::StringPairArray meta;
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", "1000");
      meta.set("Loop0End", "47000");
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
      juce::AudioBuffer<float> tone(1, 48000);
      for (int i = 0; i < 48000; ++i)
        tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 130.81 * i / 48000.0)));
      w->writeFromAudioSampleBuffer(tone, 0, 48000);
    }
    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
    const auto& kbs = proc.organModel().keyboards;
    MP_CHECK(!kbs.empty() && kbs.begin()->second.numKeys == 0, "the manual states no key count");

    mp::ui::ProcessorPerfRig rig(proc);
    rig.save();
    MP_CHECK(rig.keyCount() == 61, "the chord can reach the 61 listed keys: " + std::to_string(rig.keyCount()));
    rig.fullOrgan();
    juce::AudioBuffer<float> buf(2, 256);
    const auto block = [&] {
      buf.clear();
      juce::MidiBuffer none;
      proc.processBlock(buf, none);
    };
    // The fixture's one pipe is on note 36, at the bottom: every key held.
    rig.hold(rig.keyCount());
    int most = 0;
    for (int i = 0; i < 40; ++i) {
      block();
      most = std::max(most, proc.soundingVoices());
    }
    MP_CHECK(most > 0, "the listed keys sound the organ: " + std::to_string(most) + " voices");
    rig.restore();
    proc.releaseResources();
    settings.deleteFile();
    root.deleteRecursively();
  }
};
static PerformanceCheckListedKeysTest g_performanceCheckListedKeys;

// The bench organ the first-start check plays (TestSound.h): written, kept
// for the next check, loaded, and every key of both manuals sounds.
class BenchOrganTest final : public mp::test::Test {
public:
  BenchOrganTest() : Test("functional.diagnostics.bench-organ", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-bench-organ");
    root.deleteRecursively();
    MP_CHECK(mp::benchOrganFor(4, 16000).stopsPerManual == 12 && mp::benchOrganFor(16, 4000).stopsPerManual == 12 &&
                 mp::benchOrganFor(8, 7900).stopsPerManual == 32,
             "the large one only for a processor and a memory with room for it");
    mp::BenchOrganOptions o;
    o.stopsPerManual = 2;
    const auto made = mp::writeBenchOrgan(root.getFullPathName().toStdString(), o);
    MP_CHECK(made.ok && made.samples == 2 * 2 * 16, "written: " + made.error + ", " + std::to_string(made.samples) + " samples");
    const auto again = mp::writeBenchOrgan(root.getFullPathName().toStdString(), o);
    MP_CHECK(again.ok && again.samples == 0, "kept for the next check");
    const juce::File odf(juce::String(made.organFile.string()));
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the bench organ loads");
    MP_CHECK(proc.organModel().keyboards.size() == 2, "two manuals");
    mp::ui::ProcessorPerfRig rig(proc);
    rig.save();
    MP_CHECK(rig.keyCount() == 120, "the chord reaches 120 keys: " + std::to_string(rig.keyCount()));
    rig.fullOrgan();
    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer none;
    rig.hold(10);
    int most = 0;
    for (int i = 0; i < 40; ++i) {
      buf.clear();
      proc.processBlock(buf, none);
      most = std::max(most, proc.soundingVoices());
    }
    MP_CHECK(most >= 10 * 2, "ten keys on two stops sound: " + std::to_string(most) + " voices");
    rig.restore();
    const auto settings = proc.settingsFileFor(odf);
    proc.releaseResources();
    settings.deleteFile();
    root.deleteRecursively();
  }
};
static BenchOrganTest g_benchOrgan;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO

// The switches a stop waits on (#1581), as Nancy wires its Anches: the
// player's switch into an inner one, that one the condition of each reed's
// wire. A knob gates its own stop alone; a tremulant stays out.
class StopGateSwitchesTest final : public mp::test::Test {
public:
  StopGateSwitchesTest() : Test("functional.diagnostics.check-stop-gates", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    const auto stop = [&m](mp::Id id, mp::Id node) {
      mp::Stop s;
      s.stopId = id;
      s.controllingSwitchId = node;
      m.stops[id] = s;
    };
    const auto wire = [&m](mp::Id from, mp::Id to, mp::Id condition = 0) {
      mp::SwitchLinkage l;
      l.sourceSwitchId = from;
      l.destSwitchId = to;
      l.conditionSwitchId = condition;
      m.switchLinkages.push_back(l);
    };
    stop(100, 10);
    stop(101, 11);
    stop(102, 12);
    wire(1, 10, 6);  // Trompette: its knob, on the Anches
    wire(2, 11, 6);  // Clairon: its knob, on the Anches
    wire(3, 12, 7);  // Voix humaine: its knob, on the tremulant
    wire(4, 11, 7);
    wire(5, 6);      // Anches: the player's switch into the inner one
    mp::Switch trem;
    trem.switchId = 7;
    trem.isTremulant = true;
    m.switches[7] = trem;
    const auto gates = mp::ui::stopGateSwitches(m, {1, 2, 3, 4, 5, 7});
    MP_CHECK(gates.size() == 1 && gates.front() == 5,
             "the Anches alone: " + std::to_string(gates.size()) + " switches");
    MP_CHECK(mp::ui::stopGateSwitches(m, {1, 2, 3}).empty(), "a switch the player cannot draw stays out");
  }
};
static StopGateSwitchesTest g_stopGateSwitches;
