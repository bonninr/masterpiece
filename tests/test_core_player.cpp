#include "test_core.h"

#ifdef MP_TEST_HAS_AUDIO
// #323: each kind of file dialog starts where it was last used, and that is
// kept for the next session.
class DialogFolderTest final : public mp::test::Test {
public:
  DialogFolderTest() : Test("functional.settings.dialog-folders", Category::Functional) {}
  void run() override {
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp dialog folder");
    dir.createDirectory();
    juce::File global;
    juce::String before;
    bool existed = false;
    {
      mp::MasterpieceProcessor p;
      global = p.globalSettingsFile();
      existed = global.existsAsFile();
      before = existed ? global.loadFileAsString() : juce::String();
      global.getParentDirectory().createDirectory();
      MP_CHECK(p.dialogFolder("ir-test") == juce::File(), "a dialog never used starts at the default");
      p.rememberDialogFolder("ir-test", dir.getChildFile("room.wav"));
      MP_CHECK(p.dialogFolder("ir-test") == dir, "a file picked makes its folder the start");
      MP_CHECK(p.dialogFolder("midi-test") == juce::File(), "and only for its own kind");
    }
    {
      mp::MasterpieceProcessor p;
      p.loadGlobalDefaults();
      MP_CHECK(p.dialogFolder("ir-test") == dir, "kept for the next session, a folder with a space in it");
    }
    if (existed) global.replaceWithText(before);
    else global.deleteFile();
    dir.deleteRecursively();
  }
};
static DialogFolderTest g_dialogFolder;

// A plugin's project keeps the organ it played (#398).
class PluginStateTest final : public mp::test::Test {
public:
  PluginStateTest() : Test("functional.plugin.state-keeps-organ", Category::Functional) {}
  void run() override {
    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-plugin-state");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File odf = dir.getChildFile("state.Organ_Hauptwerk_xml");
    odf.replaceWithText("<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
                        "<ObjectList ObjectType=\"_General\"><_General><Identification_UniqueOrganID>3981"
                        "</Identification_UniqueOrganID><Identification_Name>State</Identification_Name>"
                        "</_General></ObjectList></Hauptwerk>");
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the organ loads");
    juce::MemoryBlock state;
    proc.getStateInformation(state);
    MP_CHECK(state.getSize() > 0, "the project gets a state");
    const auto xml = juce::AudioProcessor::getXmlFromBinary(state.getData(), static_cast<int>(state.getSize()));
    MP_CHECK(xml != nullptr && juce::File(xml->getStringAttribute("organ")) == odf, "naming the organ it played");
    proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));  // the same organ: nothing to do
    proc.settingsFileFor(odf).deleteFile();
    dir.deleteRecursively();
  }
};
static PluginStateTest g_pluginState;

// Issue #43: temperament, pitch and transposer, chosen by the player over the
// organ's own, saved for the organ and shown on the console's displays.
class TuningControlsTest final : public mp::test::Test {
public:
  TuningControlsTest() : Test("functional.tuning.player-controls", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    const bool had = settings.existsAsFile();
    const juce::String kept = had ? settings.loadFileAsString() : juce::String();
    settings.deleteFile();

    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
    MP_CHECK(proc.temperamentChoice().empty() && proc.transpose() == 0 &&
                 std::abs(proc.masterPitchHz() - proc.nativePitchHz()) < 1e-9,
             "an organ starts on its own tuning");
    MP_CHECK(proc.temperamentName() == "Original",
             "a set that names no temperament shows Original, got " + proc.temperamentName());

    // #1718: a Hauptwerk temperament file, chosen like a Scala one.
    {
      const juce::File hw = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                .getChildFile("mp-test-equal.Temperament_Hauptwerk_xml");
      juce::String xml("<Hauptwerk FileFormat=\"Temperament\" FileFormatVersion=\"2.00\">"
                       "<ObjectList ObjectType=\"_General\"><_General><Name>Test equal</Name></_General></ObjectList>"
                       "<ObjectList ObjectType=\"note\">");
      for (int n = 0; n < 128; ++n)
        xml << "<note><MIDINoteNumberOnEightFootStop>" << n << "</MIDINoteNumberOnEightFootStop><PitchHz>"
            << juce::String(440.0 * std::pow(2.0, (n - 69) / 12.0), 9) << "</PitchHz></note>";
      xml << "</ObjectList></Hauptwerk>";
      hw.replaceWithText(xml);
      MP_CHECK(proc.setTemperament("hauptwerk:" + hw.getFullPathName().toStdString()) &&
                   proc.temperamentName() == "Test equal",
               "a Hauptwerk temperament file can be chosen, got " + proc.temperamentName());
      hw.deleteFile();
      std::string missing;
      MP_CHECK(!proc.setTemperament("hauptwerk:" + hw.getFullPathName().toStdString(), &missing) &&
                   !missing.empty(),
               "a missing one is refused, saying why");
      proc.setTemperament("");
    }

    MP_CHECK(proc.setTemperament("Werckmeister III") && proc.temperamentName() == "Werckmeister III",
             "a temperament from the library can be chosen");
    std::string why;
    MP_CHECK(!proc.setTemperament("No such tuning", &why) && !why.empty() &&
                 proc.temperamentName() == "Werckmeister III",
             "an unknown one is refused and changes nothing");
    proc.setMasterPitchHz(415.0);
    proc.setTranspose(2);
    proc.setTranspose(40);
    MP_CHECK(proc.transpose() == 12, "the transposer stops at an octave");
    proc.setTranspose(-2);

    const auto lcd = proc.lcdState();
    MP_CHECK(lcd.temperament == "Werckmeister III" && std::abs(lcd.pitchHz - 415.0) < 1e-9 &&
                 lcd.transpose == -2,
             "the console's displays show what is in force");

    MP_CHECK(proc.saveSettings(), "saved for this organ");
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads again");
    MP_CHECK(proc.temperamentName() == "Werckmeister III" && proc.transpose() == -2 &&
                 std::abs(proc.masterPitchHz() - 415.0) < 0.01,
             "and comes back with its tuning");

    proc.setTemperament("");
    proc.stepTemperament(1);
    MP_CHECK(proc.temperamentChoice() == mp::temperamentLibrary().front().name,
             "stepping from the organ's own reaches the first in the library");
    proc.stepTemperament(-1);
    proc.stepTemperament(-1);
    MP_CHECK(proc.temperamentChoice() == mp::temperamentLibrary().back().name,
             "and stepping back goes round, rather than stopping");

    if (had) settings.replaceWithText(kept);
    else settings.deleteFile();
  }
};
static TuningControlsTest g_tuningControls;

// A default voicing EQ for the speakers, which every organ plays until one is
// saved for it; an organ's own EQ is kept as saved, off and flat too (#401).
class VoicingEqDefaultTest final : public mp::test::Test {
public:
  VoicingEqDefaultTest() : Test("functional.settings.voicing-eq-default", Category::Functional) {}
  void run() override {
    const juce::File global = mp::dataFolder().getChildFile("settings.mpglobal");
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();
    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-eq-default");
    dir.deleteRecursively();
    dir.createDirectory();
    auto organ = [&dir](const char* name, int id) {
      const juce::File f = dir.getChildFile(juce::String(name) + ".Organ_Hauptwerk_xml");
      f.replaceWithText("<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
                        "<ObjectList ObjectType=\"_General\"><_General><Identification_UniqueOrganID>" +
                        juce::String(id) + "</Identification_UniqueOrganID><Identification_Name>" + name +
                        "</Identification_Name></_General></ObjectList></Hauptwerk>");
      return f;
    };
    const juce::File a = organ("EQ A", 3911), b = organ("EQ B", 3912);
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(a, 0, true).ok, "the first organ loads");
      mp::VoicingEqSettings eq;
      eq.on = true;
      eq.gainDb = -3.0;
      proc.setVoicingEq(eq);
      MP_CHECK(proc.saveVoicingEqAsDefault(), "the EQ is saved as the default");
      MP_CHECK(proc.loadOrgan(b, 0, true).ok, "the second organ loads");
      MP_CHECK(proc.voicingEq().on && proc.voicingEq().gainDb == -3.0 && !proc.organHasOwnVoicingEq(),
               "an organ with no EQ of its own plays the default");
      proc.setVoicingEq({});  // off and flat, saved for this organ
      MP_CHECK(proc.saveVoicingEqForOrgan(), "the organ's own EQ is saved");
      MP_CHECK(proc.loadOrgan(a, 0, true).ok && proc.voicingEq().on, "the other organ still plays the default");
      MP_CHECK(proc.loadOrgan(b, 0, true).ok && !proc.voicingEq().on && proc.organHasOwnVoicingEq(),
               "and this one keeps its own, off as it was saved");
      MP_CHECK(proc.resetVoicingEqToDefault() && proc.voicingEq().on, "Reset brings the default back");
      MP_CHECK(proc.loadOrgan(b, 0, true).ok && proc.voicingEq().on && !proc.organHasOwnVoicingEq(),
               "and the organ's own is forgotten");
      proc.settingsFileFor(a).deleteFile();
      proc.settingsFileFor(b).deleteFile();
    }
    {
      mp::MasterpieceProcessor proc;  // the next start
      proc.loadGlobalDefaults();
      MP_CHECK(proc.defaultVoicingEq().on && proc.defaultVoicingEq().gainDb == -3.0, "the default EQ is kept");
    }
    if (had) global.replaceWithText(before);
    else global.deleteFile();
    dir.deleteRecursively();
  }
};
static VoicingEqDefaultTest g_voicingEqDefault;

// The voicing EQ's presets: the program's ten fixed, the player's own kept in
// the general settings, a preset recalled by id, by name and in turn, and a
// MIDI button for each.
class VoicingEqPresetsTest final : public mp::test::Test {
public:
  VoicingEqPresetsTest() : Test("functional.settings.voicing-eq-presets", Category::Functional) {}
  void run() override {
    using mp::VoicingEqPresets;
    MP_CHECK(VoicingEqPresets::factory().size() == 11, "eleven presets come with the program");
    for (size_t i = 0; i < VoicingEqPresets::factory().size(); ++i) {
      const auto& p = VoicingEqPresets::factory()[i];
      MP_CHECK(p.id == static_cast<int>(i) + 1 && p.factory() && p.eq.on, "numbered 1 to 11, and they turn the EQ on");
      for (double b : p.eq.bandsDb) MP_CHECK(std::fabs(b) <= 6.0, "gentle: no band past 6 dB");
    }

    VoicingEqPresets bank;
    mp::VoicingEqSettings eq;
    eq.bandsDb[7] = 4.0;  // 4 kHz
    eq.gainDb = -2.0;
    MP_CHECK(bank.matching(eq) == 0, "an EQ that is no preset matches none");
    const int mine = bank.add("Living room", eq);
    MP_CHECK(mine == VoicingEqPresets::kFirstOwn && bank.matching(eq) == mine, "the player's own from 101, and found");
    MP_CHECK(bank.matching(VoicingEqPresets::factory()[1].eq) == 2, "Brighter is found by its curve");
    MP_CHECK(!bank.update(2, eq) && !bank.rename(2, "x") && !bank.remove(2), "the program's cannot be changed");
    MP_CHECK(bank.findNamed("Living room") != nullptr && bank.findNamed("Chiff")->id == 3, "found by name");
    // Bass reduction (D#1771): the pedal's lowest notes leave, the low middle stays.
    {
      const auto& cheap = VoicingEqPresets::factory()[10];
      MP_CHECK(cheap.name == "Bass reduction" && cheap.eq.type[0] == mp::EqBandType::HighPass,
               "Bass reduction is preset 11, with a cut-off as its lowest band");
      const double at32 = mp::VoicingEq::responseDb(cheap.eq, 32.7), at65 = mp::VoicingEq::responseDb(cheap.eq, 65.4);
      const double at130 = mp::VoicingEq::responseDb(cheap.eq, 130.8), at1k = mp::VoicingEq::responseDb(cheap.eq, 1000.0);
      MP_CHECK(at32 < -10.0 && at65 < -1.0 && at65 > -6.0, "16-foot C falls by more than 10 dB, 8-foot C by a little");
      MP_CHECK(at130 > 0.5 && at130 < 2.5 && std::fabs(at1k) < 0.5, "the low middle keeps its body, the rest is untouched");
      MP_CHECK(bank.matching(cheap.eq) == 11, "found by its curve and its cut-off");
    }
    MP_CHECK(bank.step(11, 1) == mine && bank.step(mine, 1) == 1 && bank.step(1, -1) == mine,
             "next and previous go round the whole list");
    const int second = bank.add("Church", {});
    MP_CHECK(bank.remove(mine) && bank.add("Again", {}) == second + 1, "an id is not given twice");

    // The settings file's lines read back as they were.
    VoicingEqPresets read;
    for (const auto& line : bank.toLines()) {
      const auto key = line.substr(0, line.find(' '));
      const auto value = line.substr(line.find(' ') + 1);
      if (key == "eqpreset") MP_CHECK(read.readLine(value), "a preset's line reads");
      else if (key == "eqpresetnext") read.readNext(std::stoi(value));
    }
    MP_CHECK(read.own().size() == 2 && read.own()[0].name == "Church" && read.own()[1].name == "Again",
             "names with their spaces and order come back");
    MP_CHECK(read.add("Next", {}) == second + 2, "and so does the next id");
    MP_CHECK(!read.readLine("5 0 0 0 0 0 0 0 0 0 0 0 Not mine"), "an id of the program's is not taken from the file");

    // Through the processor and the general settings file.
    const juce::File global = mp::dataFolder().getChildFile("settings.mpglobal");
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();
    int id = 0;
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      proc.loadGlobalDefaults();
      MP_CHECK(proc.recallVoicingEqPreset(3) && proc.voicingEq().on && proc.currentVoicingEqPreset() == 3,
               "Chiff is recalled and turns the EQ on");
      MP_CHECK(proc.recallVoicingEqPresetNamed("Warm") && proc.currentVoicingEqPreset() == 4, "and Warm by name");
      MP_CHECK(proc.stepVoicingEqPreset(1) == 5, "Next goes on to Less boom");
      auto edited = proc.voicingEq();
      edited.bandsDb[9] = 1.5;
      proc.setVoicingEq(edited);
      MP_CHECK(proc.currentVoicingEqPreset() == 0, "moving a slider leaves every preset");
      id = proc.saveVoicingEqPreset("My speakers");
      MP_CHECK(id >= VoicingEqPresets::kFirstOwn && proc.currentVoicingEqPreset() == id, "saved as the player's own");
      MP_CHECK(proc.renameVoicingEqPreset(id, "Study"), "and renamed");
    }
    {
      mp::MasterpieceProcessor proc;  // the next start
      proc.loadGlobalDefaults();
      const auto* p = proc.voicingEqPresets().find(id);
      MP_CHECK(p != nullptr && p->name == "Study" && std::fabs(p->eq.bandsDb[9] - 1.5) < 0.01,
               "the player's preset is kept with its name and curve");
      MP_CHECK(proc.deleteVoicingEqPreset(id), "and can be deleted");
    }
    {
      mp::MasterpieceProcessor proc;
      proc.loadGlobalDefaults();
      MP_CHECK(proc.voicingEqPresets().find(id) == nullptr, "and stays deleted");
    }
    if (had) global.replaceWithText(before);
    else global.deleteFile();

    // A MIDI button for a preset is the console's, and fires on the press.
    MP_CHECK(mp::MidiMap::isConsoleTarget(mp::MidiTargetKind::VoicingEqPreset) &&
                 mp::MidiMap::isConsoleTarget(mp::MidiTargetKind::VoicingEqPresetNext),
             "the same button on every organ");
  }
};
static VoicingEqPresetsTest g_voicingEqPresets;

// #53: a level set on the organ's own settings page was back at its default
// after a restart. Moving a control the organ marks RememberStateFromLastLoad
// wrote nothing unless something else saved the file later, and remembered
// switches were never written at all. Now a move is written once the player
// stops, touching only its own lines, and both come back on the next load.
class RememberedStateTest final : public mp::test::Test {
public:
  RememberedStateTest() : Test("functional.settings.remembered-state", Category::Functional) {}
  void run() override {
    // The expression fixture, with its blower switch and one control marked
    // as remembered, as Nancy marks its levels and its blower-on-load switch.
    auto xml = juce::File(juce::String(MP_TEST_FIXTURES_DIR) + "/m24.expression.Organ_Hauptwerk_xml")
                   .loadFileAsString()
                   .replace("\r\n", "\n")
                   .replace("<Switch><SwitchID>3</SwitchID><Name>Blower</Name></Switch>",
                            "<Switch><SwitchID>3</SwitchID><Name>Blower</Name><Latching>Y</Latching>"
                            "<RememberStateFromLastLoad>Y</RememberStateFromLastLoad></Switch>")
                   .replace("<ControlID>3</ControlID>\n      <Name>Unknown Control</Name>",
                            "<ControlID>3</ControlID>\n      <Name>Unknown Control</Name>\n"
                            "      <RememberStateFromLastLoad>Y</RememberStateFromLastLoad>");
    MP_CHECK(xml.contains("<Latching>Y</Latching><RememberState") &&
                 xml.contains("Unknown Control</Name>\n      <RememberState"),
             "the fixture was marked");
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("mp-remembered-state");
    dir.createDirectory();
    const auto odf = dir.getChildFile("remembered.Organ_Hauptwerk_xml");
    odf.replaceWithText(xml);

    // The file is named after the organ as loaded -- one with no unique id is
    // keyed by its path -- so ask a processor that has it open. A temporary
    // organ, so there is nothing of the player's here to keep.
    juce::File settings;
    {
      mp::MasterpieceProcessor p;
      p.loadOrgan(odf, 0, /*graphicsOnly=*/true);
      settings = p.settingsFileFor(odf);
    }
    settings.getParentDirectory().createDirectory();
    // A line the player kept on purpose, which this writer must not touch.
    settings.replaceWithText("# Masterpiece per-organ settings\nstream 1\n");

    {
      mp::MasterpieceProcessor p;
      p.loadOrgan(odf, 0, /*graphicsOnly=*/true);
      MP_CHECK(!p.saveRememberedStateIfPending(), "loading the organ is not the player moving anything");
      p.setControlValue(3, 77);
      p.setSwitchEngaged(3, true);
      p.setSwitchEngaged(1, true);  // not remembered
      MP_CHECK(!p.saveRememberedStateIfSettled(60000), "nothing is written while the player is still moving");
      MP_CHECK(p.saveRememberedStateIfPending(), "and it is written once they stop");
    }
    const auto text = settings.loadFileAsString();
    MP_CHECK(text.contains("stream 1"), "the rest of the file is left as it was");
    MP_CHECK(text.contains("control 3 77") && text.contains("switch 3 1"),
             "the remembered control and switch are written");
    MP_CHECK(!text.contains("switch 1 "), "a switch the organ does not remember is not");
    {
      mp::MasterpieceProcessor p;
      p.loadOrgan(odf, 0, /*graphicsOnly=*/true);
      MP_CHECK(p.continuousControlValue(3) == 77, "the level comes back after a restart");
      MP_CHECK(p.switchEngaged(3), "and so does the remembered switch");
      MP_CHECK(!p.switchEngaged(1), "the other one starts where the organ puts it");
    }
    settings.deleteFile();
    dir.deleteRecursively();
  }
};
static RememberedStateTest g_rememberedState;
#endif // MP_TEST_HAS_AUDIO

#ifdef MP_TEST_HAS_AUDIO
// #53: loading an organ while the audio thread is running. The loader rebuilds
// the whole engine -- a crash report showed the audio thread in
// WindSolver::integrate() reading what WindSolver::reset() was freeing -- so
// the audio thread must stand aside for the length of a load. Here it renders
// without pause, with notes, while organs load one after another.
class LoadWhilePlayingTest final : public mp::test::Test {
public:
  LoadWhilePlayingTest() : Test("functional.load.while-playing", Category::Functional) {}
  void run() override {
    const juce::String dir(MP_TEST_FIXTURES_DIR);
    const juce::File organs[] = {juce::File(dir + "/minimal.Organ_Hauptwerk_xml"),
                                 juce::File(dir + "/m24.expression.Organ_Hauptwerk_xml"),
                                 juce::File(dir + "/m22.tuning.Organ_Hauptwerk_xml")};
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(organs[0], 0, false).ok, "the first organ loads");

    std::atomic<bool> stop{false};
    std::atomic<int> blocks{0};
    std::thread audio([&] {
      juce::AudioBuffer<float> buf(2, 256);
      juce::MidiBuffer midi;
      int n = 0;
      while (!stop.load()) {
        midi.clear();
        if (n % 8 == 0) midi.addEvent(juce::MidiMessage::noteOn(1, 60 + (n / 8) % 12, 0.8f), 0);
        if (n % 8 == 4) midi.addEvent(juce::MidiMessage::noteOff(1, 60 + (n / 8) % 12), 0);
        proc.processBlock(buf, midi);
        ++n;
        blocks.fetch_add(1);
      }
    });
    bool allLoaded = true;
    for (int i = 0; i < 12; ++i) allLoaded = proc.loadOrgan(organs[i % 3], 0, false).ok && allLoaded;
    stop.store(true);
    audio.join();
    MP_CHECK(allLoaded, "every load succeeded with the audio thread running throughout");
    MP_CHECK(blocks.load() > 0, "and the audio thread rendered meanwhile");
    // What stops the crash: while a load rebuilds the engine the audio thread
    // stands aside, answering its blocks with silence. A race cannot be relied
    // on to show itself on organs this small; that it stood aside can.
    MP_CHECK(proc.blocksSkippedForLoad() > 0,
             "blocks that arrived during a load were answered with silence (" +
                 std::to_string(proc.blocksSkippedForLoad()) + ")");

    // After a load the engine plays again -- and a host that hands over a
    // bigger block than it prepared for must not make the swell box's
    // scratch buffer overflow (m24 has an enclosure).
    MP_CHECK(proc.loadOrgan(organs[1], 0, false).ok, "the organ with a swell box loads");
    juce::MidiBuffer midi;
    for (int frames : {256, 1024}) {
      juce::AudioBuffer<float> buf(2, frames);
      for (int n = 0; n < 16; ++n) proc.processBlock(buf, midi);
    }
    MP_CHECK(true, "blocks after the loads, one bigger than prepared, run normally");
  }
};
static LoadWhilePlayingTest g_loadWhilePlaying;
#endif // MP_TEST_HAS_AUDIO

#ifdef MP_TEST_HAS_AUDIO
// Organ settings, Stops: a stop left out is remembered with the organ and not
// loaded the next time, and the memory figures shown before a load come from
// the sample files' headers at the engine's current settings.
class StopLoadChoiceTest final : public mp::test::Test {
public:
  StopLoadChoiceTest() : Test("functional.load.stop-choice", Category::Functional) {}

  static juce::File writeWav(const juce::File& f, int channels, int bits, int frames) {
    juce::WavAudioFormat wav;
    f.deleteFile();
    std::unique_ptr<juce::FileOutputStream> out(f.createOutputStream());
    std::unique_ptr<juce::AudioFormatWriter> w(
        wav.createWriterFor(out.get(), 48000.0, static_cast<unsigned>(channels), bits, {}, 0));
    if (w != nullptr) {
      out.release();
      juce::AudioBuffer<float> buf(channels, frames);
      buf.clear();
      w->writeFromAudioSampleBuffer(buf, 0, frames);
    }
    return f;
  }

  void run() override {
    // The choice itself, through a load and back.
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    const bool had = settings.existsAsFile();
    const juce::String kept = had ? settings.loadFileAsString() : juce::String();
    settings.deleteFile();

    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the fixture loads");
    MP_CHECK(proc.stopLoaded(901) && proc.excludedStops().empty(), "every stop is loaded at first");
    proc.setExcludedStops({901});
    MP_CHECK(proc.saveSettings(), "the choice is saved with the organ");
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "and the organ loads again");
    // The organ before is let go, not kept beside the new one (#163).
    MP_CHECK(proc.sampleLibrary().generationsHeld() == 1,
             "a reload holds one organ's samples, not two");
    MP_CHECK(proc.excludedStops().count(901) == 1, "remembering the choice");
    MP_CHECK(!proc.stopLoaded(901), "so the stop left out was not loaded");
    proc.setExcludedStops({});
    proc.saveSettings();
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok && proc.stopLoaded(901),
             "and ticking it again brings it back on the next load");

    // A single rank, the finest choice (#53): left out whichever stop plays
    // it, and a stop with none of its ranks is counted as not loaded.
    std::set<mp::Id> ranksOf901;
    for (const auto& e : proc.organModel().stops.at(901).ranks) ranksOf901.insert(e.rankId);
    MP_CHECK(!ranksOf901.empty(), "the stop has ranks");
    proc.setExcludedRanks(ranksOf901);
    MP_CHECK(proc.saveSettings() && proc.loadOrgan(odf, 0, false).ok, "saved and loaded again");
    MP_CHECK(proc.excludedRanks() == ranksOf901, "the ranks left out are remembered");
    if (ranksOf901.size() < proc.organModel().ranks.size()) {
      MP_CHECK(proc.ranksLeftOut() == ranksOf901, "and left out");
      MP_CHECK(!proc.stopLoaded(901), "and their stop is counted as not loaded");
    } else {
      MP_CHECK(proc.ranksLeftOut().empty() && proc.stopLoaded(901),
               "but never every rank: an organ with none would be silent");
    }
    proc.setExcludedRanks({});
    proc.saveSettings();
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok && proc.stopLoaded(901) && proc.ranksLeftOut().empty(),
             "ticking them again brings them back");

    // The Loading tab, closed without saving (#90): the next load of this
    // organ keeps the choice instead of reading the old one back.
    const auto before = proc.sampleStorage();
    const auto other = before == mp::SampleStorage::Int16 ? mp::SampleStorage::Float32 : mp::SampleStorage::Int16;
    proc.setSampleStorage(other);
    proc.keepLoadingChoiceForSession();
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok && proc.sampleStorage() == other,
             "a Loading choice kept for the session survives the next load");
    proc.setSampleStorage(before);
    proc.keepLoadingChoiceForSession();

    // And the rest of the tab the organ's file also holds (#591): changed
    // after the file was saved, kept, and the organ loaded again.
    MP_CHECK(proc.saveSettings(), "the organ's file holds the choices as they are");
    const double rateWas = proc.loadSampleRate();
    const auto cacheWas = proc.cacheMode();
    const auto releasesWas = proc.releaseChoice();
    const int releaseMsWas = proc.releaseMaxMs();
    const int cutoffWas = proc.releaseCutoffDb();
    const double rateNow = rateWas == 44100.0 ? 48000.0 : 44100.0;
    const auto cacheNow = cacheWas == mp::SampleLibrary::CacheMode::Off ? mp::SampleLibrary::CacheMode::Single
                                                                       : mp::SampleLibrary::CacheMode::Off;
    const auto releasesNow = releasesWas == mp::SampleLibrary::ReleaseChoice::Longest
                                 ? mp::SampleLibrary::ReleaseChoice::Shortest
                                 : mp::SampleLibrary::ReleaseChoice::Longest;
    const int releaseMsNow = releaseMsWas == 1500 ? 2500 : 1500;
    const int cutoffNow = cutoffWas == -60 ? -70 : -60;
    proc.setLoadSampleRate(rateNow);
    proc.setCacheMode(cacheNow);
    proc.setReleaseChoice(releasesNow);
    proc.setReleaseMaxMs(releaseMsNow);
    proc.setReleaseCutoffDb(cutoffNow);
    proc.keepLoadingChoiceForSession();
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads again");
    MP_CHECK(proc.loadSampleRate() == rateNow, "the sample rate kept for the session survives the load");
    MP_CHECK(proc.cacheMode() == cacheNow, "the sample cache kept for the session survives the load");
    MP_CHECK(proc.releaseChoice() == releasesNow, "the releases kept for the session survive the load");
    MP_CHECK(proc.releaseMaxMs() == releaseMsNow, "the release length kept for the session survives the load");
    MP_CHECK(proc.releaseCutoffDb() == cutoffNow, "the release cutoff kept for the session survives the load");
    proc.setLoadSampleRate(rateWas);
    proc.setCacheMode(cacheWas);
    proc.setReleaseChoice(releasesWas);
    proc.setReleaseMaxMs(releaseMsWas);
    proc.setReleaseCutoffDb(cutoffWas);
    proc.keepLoadingChoiceForSession();
    if (had) settings.replaceWithText(kept);
    else settings.deleteFile();

    // The memory figures, from real headers.
    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                               .getChildFile("mp-stop-choice");
    dir.createDirectory();
    const juce::File stereo = writeWav(dir.getChildFile("stereo24.wav"), 2, 24, 48000);
    const juce::File mono = writeWav(dir.getChildFile("mono16.wav"), 1, 16, 24000);

    mp::SampleLibrary::ShapeJob job;
    job.path = stereo.getFullPathName().toStdString();
    const auto s24 = mp::SampleLibrary::readShape(job);
    MP_CHECK(s24.channels == 2 && s24.frames == 48000, "a stereo file's shape comes from its header");
    job.path = mono.getFullPathName().toStdString();
    job.releaseOnly = true;
    const auto m16 = mp::SampleLibrary::readShape(job);
    MP_CHECK(m16.channels == 1 && m16.frames == 24000 && m16.releaseOnly, "and a mono one's");

    mp::SampleLibrary lib;
    lib.setStorage(mp::SampleStorage::Int16);
    MP_CHECK(lib.residentBytes(s24) == 48000LL * 2 * 2, "16-bit: two bytes a sample");
    lib.setStorage(mp::SampleStorage::Float32);
    MP_CHECK(lib.residentBytes(s24) == 48000LL * 2 * 4, "float: four");
    lib.setLoadMono(true);
    MP_CHECK(lib.residentBytes(s24) == 48000LL * 1 * 4, "mono halves a stereo sample");
    lib.setLoadMono(false);
    lib.setStreamReleases(true);
    lib.setStreamHeadFrames(8000);
    MP_CHECK(lib.residentBytes(m16) == 8000LL * 1 * 4, "a streamed release keeps only its head");
    // Or a share of it, never less than the head (#120).
    lib.setStreamHeadPercent(50);
    MP_CHECK(lib.residentBytes(m16) == 12000LL * 1 * 4, "half of a 24000-frame release");
    lib.setStreamHeadPercent(25);
    MP_CHECK(lib.residentBytes(m16) == 8000LL * 1 * 4, "a quarter is less than the head, so the head");
    lib.setStreamHeadPercent(0);

    // A release only in the package the organ was opened from is read out of
    // the archive whole, with no file to stream its tail from (#594).
    mp::SampleLibrary::ShapeJob packaged;
    packaged.path = dir.getChildFile("in-the-package.wav").getFullPathName().toStdString();
    packaged.releaseOnly = true;
    packaged.packageBytes = 24000LL * 2 * 3;
    const auto p24 = mp::SampleLibrary::readShape(packaged);
    MP_CHECK(p24.frames == 24000 && p24.channels == 2 && p24.fromPackage,
             "a sample only in the package is sized from its entry");
    MP_CHECK(lib.residentBytes(p24) == 24000LL * 2 * 4,
             "a release from the package is counted whole while releases stream");
    lib.setStreamReleases(false);
    MP_CHECK(lib.residentBytes(p24) == 24000LL * 2 * 4, "and whole when they do not");
    lib.setStreamReleases(true);
    MP_CHECK(lib.residentBytes(m16) == 8000LL * 1 * 4, "a release on disk still streams");

    job.path = dir.getChildFile("not-there.wav").getFullPathName().toStdString();
    MP_CHECK(lib.residentBytes(mp::SampleLibrary::readShape(job)) == 0,
             "a missing file costs nothing, since nothing will be loaded for it");
    dir.deleteRecursively();
  }
};
static StopLoadChoiceTest g_stopLoadChoice;

// The release buffer chosen on the Loading tab (#548): kept with the organ,
// built at the next load, counted in the memory figures, and Automatic again
// when set back.
class ReleaseBufferChoiceTest final : public mp::test::Test {
public:
  ReleaseBufferChoiceTest() : Test("functional.load.release-buffer", Category::Functional) {}

  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    // Memory to spare, whatever this computer has free: a ring is shortened
    // only when memory runs short, and that is the watchdog's test.
    proc.memoryProbe = [] { return int64_t{1} << 40; };
    const juce::File settings = proc.settingsFileFor(odf);
    const bool had = settings.existsAsFile();
    const juce::String kept = had ? settings.loadFileAsString() : juce::String();
    settings.deleteFile();

    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the fixture loads");
    MP_CHECK(proc.releaseBufferSeconds() == 0.0, "Automatic at first");
    proc.setStreamReleases(true);
    const int64_t automaticBytes = proc.voicePoolBytes(256);

    // A fixture with nothing to stream is not timed, so its rings keep the
    // longest length, which a shorter choice undercuts.
    MP_CHECK(proc.streamSeconds() > 1.0, "the rings start at the longest length");
    proc.setReleaseBufferSeconds(1.0);
    MP_CHECK(proc.voicePoolBytes(256) < automaticBytes,
             "the memory figure follows the choice before the load");
    MP_CHECK(proc.saveSettings(), "the choice is saved with the organ");
    MP_CHECK(settings.loadFileAsString().contains("releasebuffer 1.00"),
             "as a line of the organ's file");

    proc.setReleaseBufferSeconds(0.0);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads again");
    MP_CHECK(proc.releaseBufferSeconds() == 1.0, "the choice is read back with the organ");
    MP_CHECK(proc.streamSeconds() == 1.0,
             "and the rings are built at that length, " + std::to_string(proc.streamSeconds()));

    proc.setReleaseBufferSeconds(0.5);
    proc.keepLoadingChoiceForSession();
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok && proc.streamSeconds() == 0.5,
             "a choice kept for the session is the length of the next load");

    proc.setReleaseBufferSeconds(0.0);
    proc.keepLoadingChoiceForSession();
    MP_CHECK(proc.saveSettings() && proc.loadOrgan(odf, 0, false).ok &&
                 proc.releaseBufferSeconds() == 0.0,
             "and Automatic again when set back");

    if (had) settings.replaceWithText(kept);
    else settings.deleteFile();
  }
};
static ReleaseBufferChoiceTest g_releaseBufferChoice;

// The voices built after a load stay under the memory limit with the samples
// (#650). With releases streaming and nothing long enough to stream, the
// rings kept their 2 s length where the load had counted the shortest:
// Giubiasco on an iPad held 1158 MB of samples under a limit of 1300 MB, then
// 1125 MB of voices, and iPadOS ended the program.
class VoicePoolUnderLimitTest final : public mp::test::Test {
public:
  VoicePoolUnderLimitTest() : Test("functional.load.voice-pool-under-limit", Category::Functional) {}

  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    // The system has memory to spare: only the limit can hold the pool back.
    proc.memoryProbe = [] { return int64_t{1} << 40; };
    const juce::File settings = proc.settingsFileFor(odf);
    const bool had = settings.existsAsFile();
    const juce::String kept = had ? settings.loadFileAsString() : juce::String();
    settings.deleteFile();

    proc.setStreamReleases(true);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the fixture loads with releases streaming");
    const int voices = proc.voicePool();
    const int64_t longest = proc.voicePoolBytes(voices, proc.streamSeconds());
    const int64_t shortest = proc.voicePoolBytes(voices, 0.25);
    MP_CHECK(proc.streamSeconds() > 1.0 && longest > 2 * shortest,
             "with memory to spare the rings keep the longest length");

    // A limit with room for the shortest rings and little more.
    const int limitMB = static_cast<int>((shortest + (int64_t{64} << 20)) >> 20) + 1;
    proc.overrideMemoryLimitMB(limitMB);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the fixture loads under the limit");
    const int64_t limit = int64_t{limitMB} << 20;
    const int64_t pool = proc.voicePoolBytes(proc.voicePool(), proc.streamSeconds());
    MP_CHECK(proc.streamSeconds() < 1.0,
             "the rings are shortened to fit, " + std::to_string(proc.streamSeconds()) + " s");
    MP_CHECK(pool + proc.sampleLibrary().residentBytes() <= limit,
             "the voices and the samples stay under the limit: " + std::to_string(pool >> 20) +
                 " MB of voices under " + std::to_string(limitMB) + " MB");

    proc.overrideMemoryLimitMB(0);
    if (had) settings.replaceWithText(kept);
    else settings.deleteFile();
  }
};
static VoicePoolUnderLimitTest g_voicePoolUnderLimit;

// A channel no manual claims plays the default manual only while nothing says
// what the channels are; once they are set, it plays nothing -- a console's
// piston buttons, sending notes on a channel of their own, played the manual.
class UnclaimedChannelTest final : public mp::test::Test {
public:
  UnclaimedChannelTest() : Test("functional.midi.unclaimed-channel", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    const bool had = settings.existsAsFile();
    const juce::String kept = had ? settings.loadFileAsString() : juce::String();
    settings.deleteFile();
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the fixture loads");
    proc.clearChannelAssignments();
    MP_CHECK(proc.keyboardForChannel(9) == 701,
             "an organ that declares no channels, nothing set: any channel plays the manual");
    proc.setKeyboardForChannel(1, 701);
    MP_CHECK(proc.keyboardForChannel(1) == 701, "the channel set plays it");
    MP_CHECK(proc.keyboardForChannel(9) == 0, "and a channel nothing claims plays nothing");
    if (had) settings.replaceWithText(kept);
    else settings.deleteFile();
  }
};
static UnclaimedChannelTest g_unclaimedChannel;

// A manual moved to a channel of its own leaves the organ's default channel
// for it (#585): Pedal, lower and upper manual moved to 11, 12 and 13 still
// played from 1, 2 and 3 as well. A manual left on its default keeps it, and
// a manual placed for one console only keeps its default on the others.
class MovedManualChannelTest final : public mp::test::Test {
public:
  MovedManualChannelTest() : Test("functional.midi.moved-manual-leaves-its-channel", Category::Functional) {}
  void run() override {
    // Manual I (701) on channel 2 and the Pedal (702) on channel 1 by default.
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/recorder-keyboards.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    const bool had = settings.existsAsFile();
    const juce::String kept = had ? settings.loadFileAsString() : juce::String();
    settings.deleteFile();
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the fixture loads");
    proc.clearChannelAssignments();
    MP_CHECK(proc.keyboardForChannel(2) == 701 && proc.keyboardForChannel(1) == 702,
             "the organ's own channels to begin with");

    proc.setKeyboardForChannel(12, 701, 0, false);
    MP_CHECK(proc.keyboardForChannel(12) == 701, "channel 12 plays Manual I");
    MP_CHECK(proc.keyboardForChannel(2) == 0, "and channel 2 no longer does");
    MP_CHECK(proc.keyboardForChannel(1) == 702, "the Pedal, left alone, keeps channel 1");

    proc.setKeyboardForChannel(11, 702, 0, false);
    MP_CHECK(proc.keyboardForChannel(11) == 702 && proc.keyboardForChannel(1) == 0,
             "the Pedal moved to 11 leaves channel 1");

    // Placed for console 5 only: the on-screen keys still find it on its
    // default. Console 6, set to nothing, plays nothing (#942).
    proc.clearChannelAssignments();
    proc.setKeyboardForChannel(12, 701, 5, false);
    MP_CHECK(proc.keyboardForChannel(12, 5) == 701, "console 5 plays Manual I on 12");
    MP_CHECK(proc.keyboardForChannel(2, 5) == 0, "and not on 2");
    MP_CHECK(proc.keyboardForChannel(2) == 701, "the on-screen keys still play it on 2");
    MP_CHECK(proc.keyboardForChannel(2, 6) == 0 && proc.keyboardForChannel(12, 6) == 0,
             "console 6, set to nothing, plays it on neither");

    if (had) settings.replaceWithText(kept);
    else settings.deleteFile();
  }
};
static MovedManualChannelTest g_movedManualChannel;

// A piston that makes a keyboard play another manual: one or two keyboards
// playing an organ with more (#90, "virtual keyboards").
class ManualButtonTest final : public mp::test::Test {
public:
  ManualButtonTest() : Test("functional.midi.manual-buttons", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    const bool had = settings.existsAsFile();
    const juce::String kept = had ? settings.loadFileAsString() : juce::String();
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the fixture loads");
    proc.clearChannelAssignments();
    proc.setKeyboardForChannel(1, 701);
    MP_CHECK(proc.keyboardForChannel(5) == 0, "channel 5 plays nothing to begin with");

    mp::MidiBinding piston;
    piston.source.kind = mp::MidiSourceKind::Note;
    piston.source.channel = 16;
    piston.source.number = 60;
    piston.targetKind = mp::MidiTargetKind::RouteKeyboard;
    piston.targetId = mp::routeKeyboardTarget(701, 5);
    proc.midiMap().bind(piston);

    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer press;
    press.addEvent(juce::MidiMessage::noteOn(16, 60, 0.8f), 0);
    proc.processBlock(buf, press);
    MP_CHECK(proc.keyboardForChannel(5) == 701, "the piston makes channel 5 play the manual");
    MP_CHECK(proc.keyboardForChannel(1) == 701,
             "channel 1 keeps it: two keyboards can play one manual (#190)");
    juce::MidiBuffer release;
    release.addEvent(juce::MidiMessage::noteOff(16, 60), 0);
    proc.processBlock(buf, release);
    MP_CHECK(proc.keyboardForChannel(5) == 701, "letting go of the piston changes nothing");

    mp::MidiMap copy;
    MP_CHECK(copy.fromText(proc.midiMap().toText()) &&
                 copy.actionFor(piston.source, 127).kind == mp::MidiTargetKind::RouteKeyboard,
             "the piston is saved and read back");
    if (had) settings.replaceWithText(kept);
    else settings.deleteFile();
  }
};
static ManualButtonTest g_manualButtons;

// A piston sent as system exclusive by a console plugged in as a MIDI device
// (#210): the device queue held three bytes a message and dropped the rest,
// so a SysEx mapping never heard a real console.
class DeviceSysExTest final : public mp::test::Test {
public:
  DeviceSysExTest() : Test("functional.midi.device-sysex", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    const bool had = settings.existsAsFile();
    const juce::String kept = had ? settings.loadFileAsString() : juce::String();
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
    MP_CHECK(!proc.organModel().switches.empty(), "the fixture has a switch");
    if (proc.organModel().switches.empty()) return;
    const mp::Id sw = proc.organModel().switches.begin()->first;

    // Johannus General Cancel: F0 00 4A 4F 48 41 53 00 10 06 F7.
    const uint8_t body[] = {0x00, 0x4A, 0x4F, 0x48, 0x41, 0x53, 0x00, 0x10, 0x06};
    mp::MidiBinding b;
    b.source.kind = mp::MidiSourceKind::SysEx;
    b.source.number = mp::sysExId(body, static_cast<int>(sizeof body));
    b.targetKind = mp::MidiTargetKind::Switch;
    b.targetId = sw;
    b.trigger = mp::MidiTrigger::Toggle;
    b.latching = true;
    proc.midiMap().bind(b);

    const bool before = proc.switchEngaged(sw);
    const int device = proc.registerMidiDevice("Johannus");
    proc.pushMidi(device, juce::MidiMessage::createSysExMessage(body, static_cast<int>(sizeof body)));
    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer none;
    proc.processBlock(buf, none);
    MP_CHECK(proc.switchEngaged(sw) != before, "the console's SysEx piston reaches its mapping");

    if (had) settings.replaceWithText(kept);
    else settings.deleteFile();
  }
};
static DeviceSysExTest g_deviceSysEx;

// A SysEx piston learned from a console, saved, and read back by a later run
// whose devices come up in another order (#217): the mapping still fires from
// that console.
class DeviceSysExReloadTest final : public mp::test::Test {
public:
  DeviceSysExReloadTest() : Test("functional.midi.device-sysex-reload", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    const uint8_t body[] = {0x00, 0x4A, 0x4F, 0x48, 0x41, 0x53, 0x00, 0x10, 0x06};
    const auto message = juce::MidiMessage::createSysExMessage(body, static_cast<int>(sizeof body));
    juce::String saved;
    mp::Id sw = 0;
    {
      mp::MasterpieceProcessor first;
      first.prepareToPlay(48000.0, 256);
      MP_CHECK(first.loadOrgan(odf, 0, true).ok, "the fixture loads");
      if (first.organModel().switches.empty()) return;
      sw = first.organModel().switches.begin()->first;
      const int johannus = first.registerMidiDevice("Johannus_Opus 2");
      first.midiMap().beginLearn(mp::MidiTargetKind::Switch, sw, true);
      first.pushMidi(johannus, message);
      juce::AudioBuffer<float> buf(2, 256);
      juce::MidiBuffer none;
      first.processBlock(buf, none);
      first.serviceMidiRequests();  // the learn is written on the message thread
      MP_CHECK(!first.midiMap().learning(), "the piston is learned from the console");
      saved = first.midiMap().toText();
    }
    MP_CHECK(saved.contains("sysex"), "the map holds the SysEx mapping");

    mp::MasterpieceProcessor second;
    second.prepareToPlay(48000.0, 256);
    MP_CHECK(second.loadOrgan(odf, 0, true).ok, "the fixture loads again");
    const int other = second.registerMidiDevice("Keyboard");
    const int johannus = second.registerMidiDevice("Johannus_Opus 2");
    MP_CHECK(other != johannus, "the console has another id this time");
    MP_CHECK(second.midiMap().fromText(saved.toStdString()), "the saved map reads back");
    const bool before = second.switchEngaged(sw);
    second.pushMidi(johannus, message);
    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer none;
    second.processBlock(buf, none);
    MP_CHECK(second.switchEngaged(sw) != before, "after a restart the console's piston still fires");
  }
};
static DeviceSysExReloadTest g_deviceSysExReload;

// A small page fills the window (#451): the artwork is measured by its
// own bounds, a small page may fill the window, and a full-size page is
// fitted as it always was.
class PageFitTest final : public mp::test::Test {
public:
  PageFitTest() : Test("functional.ui.page-fit", Category::Functional) {}
  void run() override {
    // A page drawn on a sheet with a margin: it starts at (40, 30).
    const juce::Rectangle<int> art(40, 30, 640, 360);
    const juce::Rectangle<int> first(0, 0, 1280, 720);
    const juce::Rectangle<int> area(0, 0, 1000, 700);

    // A small panel of its own: magnified as the console is, and no
    // further, so it keeps its own size beside the first page.
    const float capped = mp::ui::ConsoleView::fitScale(art, first, area);
    MP_CHECK(std::abs(capped - std::min(1000.0f / 1280.0f, 700.0f / 720.0f)) < 0.001f,
             "a small page is not magnified beyond the first page's fit");

    // The player can ask for the small pages to fill the window.
    const float filled = mp::ui::ConsoleView::fitScale(art, first, area, true);
    MP_CHECK(std::abs(filled - std::min(1000.0f / 640.0f, 700.0f / 360.0f)) < 0.001f,
             "and then it fills the window, measured by its own bounds");

    // Where the page is drawn does not change its size: the artwork is
    // measured from where it starts, not from the origin.
    const juce::Rectangle<int> atOrigin(0, 0, 640, 360);
    MP_CHECK(std::abs(mp::ui::ConsoleView::fitScale(art, art, area, true) -
                      mp::ui::ConsoleView::fitScale(atOrigin, atOrigin, area, true)) < 0.001f,
             "a page drawn away from the origin is the same size");

    // And it is drawn from its own top-left: the artwork's corners land on
    // the holder's corners at any scale.
    const auto t = mp::ui::ConsoleView::artworkTransform(art, filled);
    float x0 = static_cast<float>(art.getX()), y0 = static_cast<float>(art.getY());
    float x1 = static_cast<float>(art.getRight()), y1 = static_cast<float>(art.getBottom());
    t.transformPoint(x0, y0);
    t.transformPoint(x1, y1);
    MP_CHECK(std::abs(x0) < 0.01f && std::abs(y0) < 0.01f,
             "the artwork's top-left is drawn at the holder's: " + std::to_string(x0) + ", " + std::to_string(y0));
    MP_CHECK(std::abs(x1 - 640.0f * filled) < 0.01f && std::abs(y1 - 360.0f * filled) < 0.01f,
             "and its far corner at its size times the scale: " + std::to_string(x1) + ", " + std::to_string(y1));

    // A page of the first page's own size: as it was before.
    const float whole = mp::ui::ConsoleView::fitScale(first, first, area);
    MP_CHECK(std::abs(whole - std::min(1000.0f / 1280.0f, 700.0f / 720.0f)) < 0.001f,
             "a full-size page is fitted as before");
  }
};
static PageFitTest g_pageFit;

// The console display's setup is kept: it was the settings tab's, cleared
// each time the tab opened (#396).
class ConsoleDisplayKeptTest final : public mp::test::Test {
public:
  ConsoleDisplayKeptTest() : Test("functional.midi.console-display-kept", Category::Functional) {}
  void run() override {
    const juce::File global = mp::dataFolder().getChildFile("settings.mpglobal");
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();
    {
      mp::MasterpieceProcessor proc;
      mp::MasterpieceProcessor::LcdSetup lcd;
      lcd.on = true;
      lcd.displayNumber = 3;
      // Prefix 7D: Hauptwerk panels of two lines of 16, lines 3 and 4 on the next display.
      lcd.prefix = "7D";
      lcd.lines = {2, 5, 6, 8};
      proc.setLcdSetup(lcd);
      const auto& hw = proc.lcdPanels().panels();
      MP_CHECK(hw.size() == 2 && hw[0].hardwareId == 3 && hw[1].hardwareId == 4 && hw[0].lineWidth == 16 &&
                   hw[0].lines.size() == 2 && hw[1].lines.size() == 2,
               "four lines fill two Hauptwerk displays");
      lcd.lines = {2, 5, 1, 1};
      proc.setLcdSetup(lcd);
      MP_CHECK(proc.lcdPanels().panels().size() == 1, "blank lines 3 and 4 need no second display");
      lcd.width = 20;
      lcd.prefix = "00 21 7F";
      lcd.lines = {2, 5, 6, 8};
      proc.setLcdSetup(lcd);
      MP_CHECK(proc.lcdPanels().panels().size() == 1 && proc.lcdPanels().panels()[0].lines.size() == 4,
               "the setup builds the display");
    }
    {
      mp::MasterpieceProcessor proc;  // the next start
      proc.loadGlobalDefaults();
      const auto& lcd = proc.lcdSetup();
      const std::array<int, 4> lines{2, 5, 6, 8};
      MP_CHECK(lcd.on && lcd.displayNumber == 3 && lcd.width == 20 && lcd.prefix == "00 21 7F" &&
                   lcd.lines == lines,
               "the console display comes back as it was set up");
      MP_CHECK(proc.lcdPanels().panels().size() == 1, "and drives the display at once");
      MP_CHECK(!proc.lcdState().combinationSet.empty(), "the combination set line has its name");
    }
    if (had) global.replaceWithText(before);
    else global.deleteFile();
  }
};
static ConsoleDisplayKeptTest g_consoleDisplayKept;

// Telling consoles apart across runs, as GrandOrgue does (MidiDevices.h).
class MidiDeviceMatchTest final : public mp::test::Test {
public:
  MidiDeviceMatchTest() : Test("functional.midi.device-matching", Category::Functional) {}
  void run() override {
    {
      mp::MidiDeviceMap m;
      const int a = m.claim("Johannus MIDI 1");
      const int b = m.claim("Johannus MIDI 1");
      MP_CHECK(a != b, "two identical consoles stay two devices");
      MP_CHECK(m.nameFor(b) == "Johannus MIDI 1-1", "the second is named <name>-1, as GrandOrgue names it");
    }
    {
      // Two keyboards of one model on Linux: same name, same serial number,
      // known by their USB sockets. Plugged in again in the other order, ALSA
      // numbers them the other way round, and each keeps its own mappings.
      mp::MidiDeviceMap saved;
      const int left = saved.claim("GarageKey MIDI 1", "usb-0000:00:1d.0-1.1.1/0");
      const int right = saved.claim("GarageKey MIDI 1", "usb-0000:00:1d.0-1.1.2/0");
      mp::MidiDeviceMap m;
      MP_CHECK(m.idFor(saved.nameFor(left), saved.identifierFor(left)) == left &&
                   m.idFor(saved.nameFor(right), saved.identifierFor(right)) == right,
               "the saved keyboards read back in their order");
      MP_CHECK(m.claim("GarageKey MIDI 1", "usb-0000:00:1d.0-1.1.2/0") == right,
               "the keyboard plugged in first is found by its socket");
      MP_CHECK(m.claim("GarageKey MIDI 1", "usb-0000:00:1d.0-1.1.1/0") == left,
               "and so is the other");
    }
    {
      // The same two keyboards moved to another USB controller (the box,
      // 2026-10-09: 1d.0 to 1a.0): no saved socket is in use, so the names
      // decide, whether the map is read before the devices open or after.
      mp::MidiDeviceMap saved;
      const int left = saved.claim("GarageKey MIDI 1", "usb-0000:00:1d.0-1.1.1/0");
      const int right = saved.claim("GarageKey MIDI 1", "usb-0000:00:1d.0-1.1.2/0");
      mp::MidiDeviceMap before;
      const int l1 = before.idFor(saved.nameFor(left), saved.identifierFor(left));
      const int r1 = before.idFor(saved.nameFor(right), saved.identifierFor(right));
      MP_CHECK(before.claim("GarageKey MIDI 1", "usb-0000:00:1a.0-1.1.1/0") == l1 &&
                   before.claim("GarageKey MIDI 1", "usb-0000:00:1a.0-1.1.2/0") == r1,
               "moved keyboards keep their mappings when the map is read first");
      mp::MidiDeviceMap after;
      const int l2 = after.claim("GarageKey MIDI 1", "usb-0000:00:1a.0-1.1.1/0");
      const int r2 = after.claim("GarageKey MIDI 1", "usb-0000:00:1a.0-1.1.2/0");
      MP_CHECK(after.idFor(saved.nameFor(left), saved.identifierFor(left)) == l2 &&
                   after.idFor(saved.nameFor(right), saved.identifierFor(right)) == r2,
               "and when the devices open first");
      // One keyboard still in its saved socket keeps it; the name never
      // takes a device whose socket a saved mapping names.
      mp::MidiDeviceMap partial;
      const int l3 = partial.idFor(saved.nameFor(left), saved.identifierFor(left));
      const int r3 = partial.idFor(saved.nameFor(right), saved.identifierFor(right));
      MP_CHECK(partial.claim("GarageKey MIDI 1", "usb-0000:00:1d.0-1.1.2/0") == r3 &&
                   partial.claim("GarageKey MIDI 1", "usb-0000:00:1a.0-1.1.5/0") == l3,
               "a keyboard in its saved socket keeps it, the moved one takes the other");
    }
    {
      // What a person reads: twins by their USB socket, or numbered.
      mp::MidiDeviceMap m;
      const int a = m.claim("GarageKey MIDI 1", "usb-0000:00:1d.0-1.1.1/0");
      const int b = m.claim("GarageKey MIDI 1", "usb-0000:00:1d.0-1.1.2/0");
      const int c = m.claim("SE49 MIDI1", "usb-0000:00:1d.0-1.1.3/0");
      MP_CHECK(m.displayName(a) == "GarageKey MIDI 1 (USB 1.1.1)" &&
                   m.displayName(b) == "GarageKey MIDI 1 (USB 1.1.2)",
               "two keyboards of one model are shown with their sockets, got " +
                   m.displayName(a) + " / " + m.displayName(b));
      MP_CHECK(m.displayName(c) == "SE49 MIDI1", "a device with a name of its own keeps it");
      mp::MidiDeviceMap n;
      n.claim("Viscount");
      const int second = n.claim("Viscount");
      MP_CHECK(n.displayName(second) == "Viscount #2", "without a socket the twin is numbered");
    }
    {
      // A second console saved as "<name>-2" by 0.7.7 still finds it.
      mp::MidiDeviceMap m;
      const int first = m.idFor("Johannus MIDI 1");
      const int second = m.idFor("Johannus MIDI 1-2");
      MP_CHECK(m.claim("Johannus MIDI 1") == first && m.claim("Johannus MIDI 1") == second,
               "a map saved with the older numbering keeps both consoles");
    }
    {
      // Saved with their identifiers, then plugged into each other's sockets.
      mp::MidiDeviceMap m;
      const int great = m.idFor("Johannus", "usb-port-1");
      const int swell = m.idFor("Johannus-2", "usb-port-2");
      MP_CHECK(m.claim("Johannus", "usb-port-2") == swell, "the identifier finds the right console");
      MP_CHECK(m.claim("Johannus-2", "usb-port-1") == great, "and the other one");
      MP_CHECK(m.claim("Johannus", "usb-port-2") == swell, "a device opened twice keeps its id");
    }
    {
      mp::MidiDeviceMap m;
      const int saved = m.idFor("Johannus");
      MP_CHECK(m.claim("2- Johannus") == saved, "Windows' numbering in front is ignored");
      mp::MidiDeviceMap n;
      const int savedToo = n.idFor("Viscount");
      MP_CHECK(n.claim("Viscount-3") == savedToo, "JUCE's numbering after is ignored");
    }
    {
      mp::MidiDeviceMap m;
      const int a49 = m.claim("Roland A-49");
      MP_CHECK(m.claim("Roland A-88") != a49, "two models with numbers in their names stay apart");
    }
    {
      mp::MidiMap map;
      mp::MidiBinding b;
      b.source.kind = mp::MidiSourceKind::ControlChange;
      b.source.channel = 1;
      b.source.number = 7;
      b.source.deviceId = map.devices().claim("Console A", "\\\\?\\USB#VID_1234 PID_1");
      b.targetKind = mp::MidiTargetKind::ContinuousControl;
      b.targetId = 5;
      map.bind(b);
      mp::MidiMap reread;
      const int later = reread.devices().claim("Console A", "\\\\?\\USB#VID_1234 PID_1");
      MP_CHECK(reread.fromText(map.toText()), "a map with an identifier reads back");
      mp::MidiSource s = b.source;
      s.deviceId = later;
      MP_CHECK(reread.actionFor(s, 64).targetId == 5, "and its mapping fires from that console");
    }
  }
};
static MidiDeviceMatchTest g_midiDeviceMatch;

// The console's own mappings (generals, cancel, stepper) come from a file of
// their own, read into a map of its own and copied over (#217). The copy kept
// that map's device numbers, which name other devices in the organ's map, so
// after a restart a General learned from a console never fired again.
class ConsoleMapDeviceTest final : public mp::test::Test {
public:
  ConsoleMapDeviceTest() : Test("functional.midi.console-map-device", Category::Functional) {}
  void run() override {
    mp::MidiMap organ;
    organ.devices().claim("Midi Through Port-0");
    const int usb = organ.devices().claim("USB MIDI Interface MIDI 1");

    mp::MidiMap console;
    MP_CHECK(console.fromText("sysex 0 1374303242 general-cancel 0 0 0 momentary 0 127 "
                              "USB_MIDI_Interface_MIDI_1\n"),
             "the console's file reads");
    MP_CHECK(console.bindings().size() == 1, "with its one mapping");
    if (console.bindings().empty()) return;
    organ.bindFrom(console, console.bindings().front());

    mp::MidiSource s;
    s.kind = mp::MidiSourceKind::SysEx;
    s.number = 1374303242;
    s.deviceId = usb;
    MP_CHECK(organ.actionFor(s, 127).kind == mp::MidiTargetKind::PlayerGeneralCancel,
             "General Cancel fires from the console it was learned from");
    s.deviceId = organ.devices().lookup("Midi Through Port-0");
    MP_CHECK(!organ.actionFor(s, 127).valid(), "and from no other device");
  }
};
static ConsoleMapDeviceTest g_consoleMapDevice;
// An input the app opens itself, such as its JACK MIDI port, can be switched
// off like the system's inputs (#225).
class OwnMidiInputTest final : public mp::test::Test {
public:
  OwnMidiInputTest() : Test("functional.midi.own-input-switch", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    const bool had = settings.existsAsFile();
    const juce::String kept = had ? settings.loadFileAsString() : juce::String();
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
    if (proc.organModel().switches.empty()) return;
    const mp::Id sw = proc.organModel().switches.begin()->first;
    mp::MidiBinding b;
    b.source.kind = mp::MidiSourceKind::ControlChange;
    b.source.channel = 1;
    b.source.number = 80;
    b.targetKind = mp::MidiTargetKind::Switch;
    b.targetId = sw;
    b.trigger = mp::MidiTrigger::Toggle;
    b.latching = true;
    proc.midiMap().bind(b);

    const int jack = proc.registerOwnMidiInput("JACK MIDI");
    MP_CHECK(proc.ownMidiInputs().contains("JACK MIDI"), "the JACK port is listed with the inputs");
    const bool wasOn = proc.midiInputEnabled("JACK MIDI");
    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer none;
    auto press = [&] {
      proc.pushMidi(jack, juce::MidiMessage::controllerEvent(1, 80, 127));
      proc.processBlock(buf, none);
      proc.pushMidi(jack, juce::MidiMessage::controllerEvent(1, 80, 0));
      proc.processBlock(buf, none);
    };
    proc.setMidiInputEnabled("JACK MIDI", false);
    const bool before = proc.switchEngaged(sw);
    press();
    MP_CHECK(proc.switchEngaged(sw) == before, "a switched-off input is not heard");
    proc.setMidiInputEnabled("JACK MIDI", true);
    press();
    MP_CHECK(proc.switchEngaged(sw) != before, "switched on again, it is");
    proc.setMidiInputEnabled("JACK MIDI", wasOn);

    if (had) settings.replaceWithText(kept);
    else settings.deleteFile();
  }
};
static OwnMidiInputTest g_ownMidiInput;

// An input the player switched off stays off at the next start (#230).
class MidiInputKeptOffTest final : public mp::test::Test {
public:
  MidiInputKeptOffTest() : Test("functional.midi.input-kept-off", Category::Functional) {}
  void run() override {
    const juce::String name = "Masterpiece test console 230";
    {
      mp::MasterpieceProcessor first;
      first.setMidiInputEnabled(name, false);
    }
    mp::MasterpieceProcessor second;
    second.readMidiInputSwitches();
    MP_CHECK(!second.midiInputEnabled(name), "the input is still off at the next start");
    MP_CHECK(second.midiInputEnabled("Some other console"), "an input never switched off plays");
    second.setMidiInputEnabled(name, true);
    mp::MasterpieceProcessor third;
    third.readMidiInputSwitches();
    MP_CHECK(third.midiInputEnabled(name), "switched on again, it stays on");
  }
};
static MidiInputKeptOffTest g_midiInputKeptOff;

// The console's MIDI output and the echo to it are kept: the output was the
// settings window's, and closed with it (#395). A port that is not plugged
// in keeps its name for when it is.
class MidiOutputKeptTest final : public mp::test::Test {
public:
  MidiOutputKeptTest() : Test("functional.midi.output-kept", Category::Functional) {}
  void run() override {
    const juce::File global = mp::dataFolder().getChildFile("settings.mpglobal");
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(!proc.openMidiOutput("A console that is not plugged in"), "a port that is not there does not open");
      proc.setMidiFeedbackEnabled(true);
    }
    {
      mp::MasterpieceProcessor proc;  // the next start
      proc.loadGlobalDefaults();
      MP_CHECK(proc.midiOutputName() == "A console that is not plugged in", "the output's name is kept");
      MP_CHECK(proc.midiFeedbackEnabled(), "and the echo to the console");
      MP_CHECK(proc.openMidiOutput({}) && proc.midiOutput() == nullptr, "None closes it");
      // Two consoles, such as two pad controllers (#942): both names kept.
      MP_CHECK(!proc.openMidiOutputs({"Pads left", "Pads right", "Pads left"}),
               "ports that are not there do not open");
    }
    {
      mp::MasterpieceProcessor proc;
      proc.loadGlobalDefaults();
      MP_CHECK(proc.midiOutputNames() == juce::StringArray({"Pads left", "Pads right"}),
               "both outputs are kept, once each, in order");
      proc.loadGlobalDefaults();
      MP_CHECK(proc.midiOutputNames().size() == 2, "a second read adds none");
      MP_CHECK(proc.openMidiOutputs({}) && proc.midiOutputNames().isEmpty(), "None closes them all");
    }
    if (had) global.replaceWithText(before);
    else global.deleteFile();
  }
};
static MidiOutputKeptTest g_midiOutputKept;

// Two pad controllers of one model: Linux names their ports alike, and the
// output menu listed one row for both, so only the first could be chosen
// (#980). Each port gets a label of its own, by the USB socket it is plugged
// into, and a choice saved by name still finds its port.
class MidiOutputTwinsTest final : public mp::test::Test {
public:
  MidiOutputTwinsTest() : Test("functional.midi.output-twins", Category::Functional) {}
  void run() override {
    using Info = juce::MidiDeviceInfo;
    // The sockets as the Linux identifier gives them, by ALSA port.
    juce::StringPairArray sockets;
    sockets.set("24-0", "usb-0000:00:1d.0-1.2/0");
    sockets.set("24-1", "usb-0000:00:1d.0-1.2/1");
    sockets.set("28-0", "usb-0000:00:1d.0-1.3/0");
    sockets.set("28-1", "usb-0000:00:1d.0-1.3/1");
    const auto lasting = [&](const Info& p) { return sockets.getValue(p.identifier, {}); };
    juce::Array<Info> pads;
    pads.add(Info("UM-ONE MIDI 1", "20-0"));
    pads.add(Info("Launchpad Mini MK3 LPMiniMK3 DA", "24-0"));
    pads.add(Info("Launchpad Mini MK3 LPMiniMK3 MI", "24-1"));
    pads.add(Info("Launchpad Mini MK3 LPMiniMK3 DA", "28-0"));
    pads.add(Info("Launchpad Mini MK3 LPMiniMK3 MI", "28-1"));
    const auto labels = mp::midiPortLabels(pads, lasting);
    MP_CHECK(labels == juce::StringArray({"UM-ONE MIDI 1", "Launchpad Mini MK3 LPMiniMK3 DA (USB 1.2)",
                                          "Launchpad Mini MK3 LPMiniMK3 MI (USB 1.2)",
                                          "Launchpad Mini MK3 LPMiniMK3 DA (USB 1.3)",
                                          "Launchpad Mini MK3 LPMiniMK3 MI (USB 1.3)"}),
             "each pad's ports are labelled with its socket; a port alone keeps its name: " +
                 labels.joinIntoString(" | ").toStdString());

    // Both pads chosen, by label.
    MP_CHECK(mp::midiPortsForLabels({"Launchpad Mini MK3 LPMiniMK3 MI (USB 1.3)",
                                     "Launchpad Mini MK3 LPMiniMK3 MI (USB 1.2)"},
                                    pads, labels) == juce::Array<int>({4, 2}),
             "two pads of one name are two choices");
    // A choice saved by name before ports had labels takes a pad no label has.
    MP_CHECK(mp::midiPortsForLabels({"Launchpad Mini MK3 LPMiniMK3 MI",
                                     "Launchpad Mini MK3 LPMiniMK3 MI (USB 1.2)"},
                                    pads, labels) == juce::Array<int>({4, 2}),
             "a saved name finds the pad the label leaves");
    MP_CHECK(mp::midiPortsForLabels({"Launchpad Mini MK3 LPMiniMK3 MI"}, pads, labels) ==
                 juce::Array<int>({2}),
             "a saved name alone finds the first pad");
    MP_CHECK(mp::midiPortsForLabels({"A console that is not plugged in"}, pads, labels) ==
                 juce::Array<int>({-1}),
             "a port that is not there is not found");

    // Without sockets the twins are numbered in the system's order.
    const auto numbered = mp::midiPortLabels(pads, [](const Info&) { return juce::String(); });
    MP_CHECK(numbered[2] == "Launchpad Mini MK3 LPMiniMK3 MI #1" &&
                 numbered[4] == "Launchpad Mini MK3 LPMiniMK3 MI #2",
             "twins with no socket are numbered: " + numbered.joinIntoString(" | ").toStdString());

    // Windows numbers a second port of one name itself: the names stand.
    juce::Array<Info> windows;
    windows.add(Info("LPMiniMK3 MIDI", "\\\\?\\usb#a"));
    windows.add(Info("LPMiniMK3 MIDI-2", "\\\\?\\usb#b"));
    MP_CHECK(mp::midiPortLabels(windows, [](const Info& p) { return p.identifier; }) ==
                 juce::StringArray({"LPMiniMK3 MIDI", "LPMiniMK3 MIDI-2"}),
             "names that differ are their own labels");

    // A device named like another's label still has a row of its own.
    juce::Array<Info> odd;
    odd.add(Info("Pads", "1-0"));
    odd.add(Info("Pads", "2-0"));
    odd.add(Info("Pads #2", "3-0"));
    const auto oddLabels = mp::midiPortLabels(odd, [](const Info&) { return juce::String(); });
    juce::StringArray unique(oddLabels);
    unique.removeDuplicates(false);
    MP_CHECK(unique.size() == 3, "no two rows read alike: " + oddLabels.joinIntoString(" | ").toStdString());
  }
};
static MidiOutputTwinsTest g_midiOutputTwins;

// A stop moved in the program lights its lamp on the console, as one moved
// from the console does: a click on screen, the remote or a piston. The window
// queued the lamp between blocks and the next block cleared it unsent, so only
// a change made from the console itself ever went out.
class MidiLampFromProgramTest final : public mp::test::Test {
public:
  MidiLampFromProgramTest() : Test("functional.midi.lamp-from-program", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    const juce::File global = mp::dataFolder().getChildFile("settings.mpglobal");
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();
    {
      mp::MasterpieceProcessor proc;
      proc.loadOrgan(odf, 0, false);
      proc.prepareToPlay(48000.0, 256);
      std::vector<juce::MidiMessage> sent;
      proc.outgoingProbe = [&sent](const juce::MidiBuffer& b) {
        for (const auto meta : b) sent.push_back(meta.getMessage());
      };
      juce::AudioBuffer<float> buf(2, 256);
      auto block = [&](const juce::MidiBuffer& in) {
        juce::MidiBuffer m(in);
        buf.clear();
        proc.processBlock(buf, m);
      };
      auto lamp = [&sent](int velocity) {  // 0: note off
        for (const auto& m : sent)
          if (m.getNoteNumber() == 36 && m.getChannel() == 1 &&
              (velocity == 0 ? (m.isNoteOff() || (m.isNoteOn() && m.getVelocity() == 0))
                             : (m.isNoteOn() && m.getVelocity() == velocity)))
            return true;
        return false;
      };

      mp::MidiBinding pad;  // Principal 8 learned on a pad: note 36, channel 1
      pad.source.kind = mp::MidiSourceKind::Note;
      pad.source.channel = 1;
      pad.source.number = 36;
      pad.targetKind = mp::MidiTargetKind::Switch;
      pad.targetId = 1101;
      pad.trigger = mp::MidiTrigger::Toggle;
      pad.latching = true;
      proc.midiMap().bind(pad);
      proc.setMidiFeedbackEnabled(true);
      block({});
      sent.clear();

      proc.setSwitchEngaged(1101, true);  // the window, the remote, a piston
      block({});
      MP_CHECK(proc.switchEngaged(1101), "the stop is drawn from the program");
      MP_CHECK(lamp(127), "and its lamp lights: note 36 at 127");
      sent.clear();
      proc.setSwitchEngaged(1101, false);
      block({});
      MP_CHECK(lamp(0), "pushed in from the program, its lamp goes out");
      sent.clear();

      juce::MidiBuffer press;  // and from the pad itself, as before
      press.addEvent(juce::MidiMessage::noteOn(1, 36, 0.8f), 0);
      block(press);
      MP_CHECK(proc.switchEngaged(1101) && lamp(127), "drawn from the pad, its lamp lights");
      sent.clear();

      // A Send row of its own: a pad's colour for each state.
      mp::MidiSend colour;
      colour.targetKind = mp::MidiTargetKind::Switch;
      colour.targetId = 1101;
      colour.kind = mp::MidiSourceKind::Note;
      colour.channel = 1;
      colour.number = 36;
      colour.low = 5;
      colour.high = 21;
      proc.midiMap().setSendsFor(mp::MidiTargetKind::Switch, 1101, {colour});
      block({});
      sent.clear();
      proc.setSwitchEngaged(1101, false);
      block({});
      MP_CHECK(lamp(5), "with a Send row, pushed in sends its 'off' value, 5");
      sent.clear();
      proc.setSwitchEngaged(1101, true);
      block({});
      MP_CHECK(lamp(21), "and drawn sends its 'on' value, 21");
      proc.outgoingProbe = nullptr;
      proc.releaseResources();
    }
    if (had) global.replaceWithText(before);
    else global.deleteFile();
  }
};
static MidiLampFromProgramTest g_midiLampFromProgram;

// A stop's name, or a control's value, sent to a console display in the
// GrandOrgue messages (#928): F0 7D 01 for a 32-character display, F0 7D 19
// for a 16-character one.
class MidiDisplaySendTest final : public mp::test::Test {
public:
  MidiDisplaySendTest() : Test("functional.midi.display-send", Category::Functional) {}
  void run() override {
    mp::MidiSend lcd;
    lcd.targetKind = mp::MidiTargetKind::Switch;
    lcd.targetId = 1101;
    lcd.kind = mp::MidiSourceKind::SysEx;
    lcd.display = mp::MidiDisplay::Lcd;
    lcd.number = 130;  // two bytes, low first: 2, 1
    lcd.low = 3;       // the colour
    const auto bytes = mp::MidiMap::displayBytes(lcd, "Fl\xc3\xbbte 8");
    const std::vector<uint8_t> head{0xF0, 0x7D, 0x01, 0x02, 0x01, 0x03, 'F', 'l', 'u', 't', 'e', ' ', '8', ' '};
    MP_CHECK(bytes.size() == 39 && std::equal(head.begin(), head.end(), bytes.begin()) && bytes.back() == 0xF7 &&
                 bytes[37] == ' ',
             "a 32-character display: its id in two bytes, the colour, the name without its accent, padded");
    MP_CHECK(mp::MidiMap::sendBytes(lcd, 1).empty(), "a display has no on and off messages of its own");

    mp::MidiSend text = lcd;
    text.display = mp::MidiDisplay::Text;
    text.number = 5;
    const auto shortOne = mp::MidiMap::displayBytes(text, "Principal 8 and something long");
    MP_CHECK(shortOne.size() == 21 && shortOne[2] == 0x19 && shortOne[3] == 5 && shortOne[4] == 'P' &&
                 shortOne[18] == 'd' && shortOne[19] == ' ' && shortOne[20] == 0xF7,
             "a 16-character display: one id byte, the name cut at 16");

    mp::MidiSend value = lcd;
    value.targetKind = mp::MidiTargetKind::ContinuousControl;
    value.targetId = 7;
    value.high = 1;
    MP_CHECK(mp::MidiMap::displayText(value, "Swell", 127) == "100 %" &&
                 mp::MidiMap::displayText(value, "Swell", 64) == "50 %" &&
                 mp::MidiMap::displayText(lcd, "Principal 8", 127) == "Principal 8",
             "a value reads in per cent, a name as itself");

    mp::MidiMap map;
    map.setSendsFor(mp::MidiTargetKind::Switch, 1101, {lcd, text});
    map.setSendsFor(mp::MidiTargetKind::ContinuousControl, 7, {value});
    mp::MidiMap reread;
    MP_CHECK(reread.fromText(map.toText()) &&
                 (reread.sendsFor(mp::MidiTargetKind::Switch, 1101) == std::vector<mp::MidiSend>{lcd, text}) &&
                 (reread.sendsFor(mp::MidiTargetKind::ContinuousControl, 7) == std::vector<mp::MidiSend>{value}),
             "the displays are saved and read back");

    // The processor writes the stop's name once, as the console starts over.
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    const juce::File global = mp::dataFolder().getChildFile("settings.mpglobal");
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();
    {
      mp::MasterpieceProcessor proc;
      proc.loadOrgan(odf, 0, false);
      proc.prepareToPlay(48000.0, 256);
      std::vector<std::vector<uint8_t>> sent;
      proc.outgoingProbe = [&sent](const juce::MidiBuffer& b) {
        for (const auto meta : b) {
          const auto m = meta.getMessage();
          sent.emplace_back(m.getRawData(), m.getRawData() + m.getRawDataSize());
        }
      };
      juce::AudioBuffer<float> buf(2, 256);
      auto block = [&] {
        juce::MidiBuffer m;
        buf.clear();
        proc.processBlock(buf, m);
      };
      MP_CHECK(proc.displayNameOf(mp::MidiTargetKind::Switch, 1101) == "Principal 8", "a switch is named by its stop");
      proc.midiMap().setSendsFor(mp::MidiTargetKind::Switch, 1101, {lcd});
      block();
      MP_CHECK(sent.size() == 1 && sent[0] == mp::MidiMap::displayBytes(lcd, "Principal 8"),
               "the display shows the stop's name");
      sent.clear();
      proc.setSwitchEngaged(1101, true);
      block();
      MP_CHECK(sent.empty(), "drawing the stop leaves the display alone");
      proc.outgoingProbe = nullptr;
      proc.releaseResources();
    }
    if (had) global.replaceWithText(before);
    else global.deleteFile();
  }
};
static MidiDisplaySendTest g_midiDisplaySend;

// A console's lamps show the organ that has just loaded: every stop learned on
// the console sends its state once the load is done, so a lamp lit by the
// organ before goes out, and a stop that comes up drawn is lit (#565).
class MidiLampsAtLoadTest final : public mp::test::Test {
public:
  MidiLampsAtLoadTest() : Test("functional.midi.lamps-at-load", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    const juce::File global = mp::dataFolder().getChildFile("settings.mpglobal");
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();
    juce::File map;
    {
      mp::MasterpieceProcessor proc;
      proc.loadOrgan(odf, 0, false);
      proc.prepareToPlay(48000.0, 256);
      map = proc.midiMapFileFor(odf);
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
      // The last message for the pad: 1 lit, 0 out, -1 none.
      auto lamp = [&sent] {
        int state = -1;
        for (const auto& m : sent)
          if (m.getChannel() == 1 && m.getNoteNumber() == 36 && (m.isNoteOn() || m.isNoteOff()))
            state = m.isNoteOn() && m.getVelocity() > 0 ? 1 : 0;
        return state;
      };
      mp::MidiBinding pad;  // Principal 8 learned on a pad: note 36, channel 1
      pad.source.kind = mp::MidiSourceKind::Note;
      pad.source.channel = 1;
      pad.source.number = 36;
      pad.targetKind = mp::MidiTargetKind::Switch;
      pad.targetId = 1101;
      pad.trigger = mp::MidiTrigger::Toggle;
      pad.latching = true;
      proc.setObjectBindings(mp::MidiTargetKind::Switch, 1101, {pad});  // saved with the organ
      proc.setMidiFeedbackEnabled(true);
      proc.setSwitchEngaged(1101, true);
      blocks(2);
      MP_CHECK(lamp() == 1, "drawn, the stop's lamp is lit");

      // Loaded again: the pad's binding comes back with the organ, and its
      // lamp is sent as the stop now stands, drawn or not.
      sent.clear();
      proc.loadOrgan(odf, 0, false);
      MP_CHECK(proc.midiMap().bindingFor(mp::MidiTargetKind::Switch, 1101) != nullptr,
               "the pad's binding comes back with the organ");
      blocks(2);
      const int drawn = proc.switchEngaged(1101) ? 1 : 0;
      MP_CHECK(lamp() == drawn, "after the load the lamp shows the stop: drawn " + std::to_string(drawn) +
                                    ", lamp " + std::to_string(lamp()) + ", " + std::to_string(sent.size()) +
                                    " message(s)");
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
static MidiLampsAtLoadTest g_midiLampsAtLoad;


// A Send row can be a system exclusive message, one for each state of the
// switch. A pad grid that shows lamps only in its programmer layout gets that
// layout's message after every load, ahead of the lamps (#565). The Send tab
// offered "System exclusive" before, and a row set to it sent nothing.
class MidiSendSysExTest final : public mp::test::Test {
public:
  MidiSendSysExTest() : Test("functional.midi.send-sysex", Category::Functional) {}
  void run() override {
    std::vector<uint8_t> bytes;
    MP_CHECK(mp::parseMidiText("f0 00 20 29 02 0D 0E 01 F7", bytes) && bytes.size() == 9 &&
                 mp::midiText(bytes) == "F0 00 20 29 02 0D 0E 01 F7",
             "a programmer-mode message reads, and prints back");
    MP_CHECK(mp::parseMidiText("F07D01F7", bytes) && bytes.size() == 4, "unbroken hex reads too");
    MP_CHECK(mp::parseMidiText("", bytes) && bytes.empty(), "an empty text is no message");
    for (const char* bad : {"F0 01 02", "90 3C", "F0 81 F7", "F0 0 F7", "F0 GG F7", "F7", "F0 01 F7, C0"})
      MP_CHECK(!mp::parseMidiText(bad, bytes), std::string("refused: ") + bad);
    // Several messages in one text, of any kind: a mode, a controller, a
    // program change.
    MP_CHECK(mp::parseMidiText("F0 7D 01 F7, B0 07 7F, C0 05", bytes) && bytes.size() == 9 &&
                 mp::midiText(bytes) == "F0 7D 01 F7, B0 07 7F, C0 05",
             "several messages read, and print back one by one");
    MP_CHECK(mp::parseMidiText("90 3C 7F 80 3C 00", bytes) && mp::midiText(bytes) == "90 3C 7F, 80 3C 00",
             "a note on and off with no comma between them read as two");
    MP_CHECK(mp::midiMessageLength(bytes, 0) == 3 && mp::midiMessageLength(bytes, 3) == 3 &&
                 mp::midiMessageLength(bytes, 1) == 0,
             "each message has its length; a data byte starts none");

    mp::MidiSend mode;  // on the stop's pad: the mode when it comes on, nothing off
    mode.targetKind = mp::MidiTargetKind::Switch;
    mode.targetId = 1101;
    mode.kind = mp::MidiSourceKind::SysEx;
    mode.sysExOn = {0xF0, 0x00, 0x20, 0x29, 0x02, 0x0D, 0x0E, 0x01, 0xF7};
    {
      mp::MidiMap a;
      mp::MidiSend off = mode;
      off.targetId = 1102;
      off.sysExOff = {0xF0, 0x7D, 0x00, 0xF7};
      a.setSendsFor(mp::MidiTargetKind::Switch, 1101, {mode});
      a.setSendsFor(mp::MidiTargetKind::Switch, 1102, {off});
      mp::MidiMap b;
      MP_CHECK(b.fromText(a.toText()), "the map reads back");
      MP_CHECK(b.sends().size() == 2 && b.sendsFor(mp::MidiTargetKind::Switch, 1101).at(0) == mode &&
                   b.sendsFor(mp::MidiTargetKind::Switch, 1102).at(0) == off,
               "with both messages of each row");
    }

    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    const juce::File global = mp::dataFolder().getChildFile("settings.mpglobal");
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();
    {
      mp::MasterpieceProcessor proc;
      proc.loadOrgan(odf, 0, false);
      proc.prepareToPlay(48000.0, 256);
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
      auto modeAt = [&sent] {  // where the mode message went, or -1
        for (size_t i = 0; i < sent.size(); ++i)
          if (sent[i].isSysEx() && sent[i].getSysExDataSize() == 7 && sent[i].getSysExData()[5] == 0x0E)
            return static_cast<int>(i);
        return -1;
      };
      auto lampAt = [&sent] {
        for (size_t i = 0; i < sent.size(); ++i)
          if ((sent[i].isNoteOn() || sent[i].isNoteOff()) && sent[i].getNoteNumber() == 40)
            return static_cast<int>(i);
        return -1;
      };
      // The pad's lamp, listed first: the mode still goes out ahead of it.
      mp::MidiSend lamp;
      lamp.targetKind = mp::MidiTargetKind::Switch;
      lamp.targetId = 1101;
      lamp.kind = mp::MidiSourceKind::Note;
      lamp.channel = 1;
      lamp.number = 40;
      lamp.low = 5;
      lamp.high = 21;
      proc.setObjectSends(mp::MidiTargetKind::Switch, 1101, {lamp, mode});
      proc.setSwitchEngaged(1101, true);
      blocks(2);
      MP_CHECK(modeAt() >= 0, "drawn, the row sends its message");
      sent.clear();
      proc.setSwitchEngaged(1101, false);
      blocks(2);
      MP_CHECK(modeAt() < 0 && lampAt() >= 0, "pushed in, an empty 'when off' sends nothing; the lamp row goes");
      proc.setSwitchEngaged(1101, true);
      blocks(2);

      // The load message from Settings > MIDI goes first of all.
      MP_CHECK(!proc.setLoadMessage("F0 7D"), "a cut-off load message is refused");
      MP_CHECK(proc.setLoadMessage("f0 7d 01 f7, b0 07 64") && proc.loadMessage() == "F0 7D 01 F7, B0 07 64",
               "the load message is taken, two messages in one");
      // The ready lamp's own messages: two when it lights.
      MP_CHECK(!proc.setReadyLampMessages("B0 14", ""), "a cut-off lamp message is refused");
      MP_CHECK(proc.setReadyLampMessages("b0 14 7f, 90 3c 7f", "b0 14 00") &&
                   proc.readyLampLitMessages() == "B0 14 7F, 90 3C 7F" && proc.readyLampDarkMessages() == "B0 14 00",
               "the lamp's messages are taken");
      sent.clear();
      proc.loadOrgan(odf, 0, false);
      proc.setSwitchEngaged(1101, true);
      blocks(2);
      MP_CHECK(!sent.empty() && sent[0].isSysEx() && sent[0].getSysExDataSize() == 2 &&
                   sent[0].getSysExData()[0] == 0x7D,
               "the load message is the first thing sent after the load");
      MP_CHECK(sent.size() > 1 && sent[1].isController() && sent[1].getControllerNumber() == 7 &&
                   sent[1].getControllerValue() == 100,
               "and its second message right after it");
      int lampCc = -1, lampNote = -1;
      for (size_t i = 0; i < sent.size(); ++i) {
        if (sent[i].isController() && sent[i].getControllerNumber() == 20 && sent[i].getControllerValue() == 127)
          lampCc = static_cast<int>(i);
        if (sent[i].isNoteOn() && sent[i].getNoteNumber() == 60) lampNote = static_cast<int>(i);
      }
      MP_CHECK(lampCc > 1 && lampNote == lampCc + 1,
               "the organ ready, the lamp sends both its messages, after the load message: at " +
                   std::to_string(lampCc) + ", " + std::to_string(lampNote));
      MP_CHECK(proc.midiMap().sendsFor(mp::MidiTargetKind::Switch, 1101).size() == 2,
               "the row comes back with the organ");
      MP_CHECK(modeAt() == 2, "and the row's message right after them, before the stop moved in that "
                              "block lights anything: at " + std::to_string(modeAt()));
      MP_CHECK(lampAt() >= 0 && modeAt() < lampAt(),
               "ahead of the lamps: mode at " + std::to_string(modeAt()) + ", lamp at " +
                   std::to_string(lampAt()));

      // A load for the console only, as on an organ's first opening with
      // Organ settings over it: the samples are still to come, so the load
      // message waits for them and the ready lamp goes dark (#764).
      auto loadMessageAt = [&sent] {
        for (size_t i = 0; i < sent.size(); ++i)
          if (sent[i].isSysEx() && sent[i].getSysExDataSize() == 2 && sent[i].getSysExData()[0] == 0x7D)
            return static_cast<int>(i);
        return -1;
      };
      auto readyLampSent = [&sent](int value) {
        for (const auto& m : sent)
          if (m.isController() && m.getControllerNumber() == 20 && m.getControllerValue() == value) return true;
        return false;
      };
      sent.clear();
      proc.loadOrgan(odf, 0, /*graphicsOnly=*/true);
      blocks(2);
      MP_CHECK(loadMessageAt() < 0, "a load for the console only sends no load message");
      MP_CHECK(!readyLampSent(127) && readyLampSent(0), "and the ready lamp goes dark until the samples are in");
      sent.clear();
      proc.loadOrgan(odf, 0, false);
      proc.setSwitchEngaged(1101, true);
      blocks(2);
      MP_CHECK(loadMessageAt() == 0, "the samples loaded, the load message is the first thing sent");
      MP_CHECK(readyLampSent(127), "and the ready lamp lights");

      // The unload message: when the next organ loads, and as the program
      // quits. Nothing goes out while it is empty.
      MP_CHECK(!proc.setUnloadMessage("B0 15"), "a cut-off unload message is refused");
      sent.clear();
      proc.sendUnloadMessage();
      MP_CHECK(sent.empty(), "with no unload message, unloading sends nothing");
      MP_CHECK(proc.setUnloadMessage("b0 15 00") && proc.unloadMessage() == "B0 15 00",
               "the unload message is taken");
      auto unloadSent = [&sent] {
        for (const auto& m : sent)
          if (m.isController() && m.getControllerNumber() == 21) return true;
        return false;
      };
      sent.clear();
      proc.loadOrgan(odf, 0, /*graphicsOnly=*/true);
      MP_CHECK(unloadSent(), "a load for the console only unloads the organ that was playing");
      blocks(2);
      sent.clear();
      proc.loadOrgan(odf, 0, false);
      MP_CHECK(!unloadSent(), "and the load with samples after it sends no second unload message (#764)");
      blocks(2);
      sent.clear();
      proc.loadOrgan(odf, 0, false);
      MP_CHECK(!sent.empty() && sent[0].isController() && sent[0].getControllerNumber() == 21 &&
                   sent[0].getControllerValue() == 0,
               "loading the next organ sends the unload message first");
      blocks(2);
      sent.clear();
      proc.sendUnloadMessage();
      MP_CHECK(sent.size() == 1 && sent[0].isController() && sent[0].getControllerNumber() == 21,
               "and quitting sends it once");
      // The test buttons beside the two messages: what the field holds goes
      // out at once, nothing for text that is not whole messages.
      sent.clear();
      MP_CHECK(!proc.sendMidiNow("B0 15") && !proc.sendMidiNow("") && sent.empty(),
               "a cut-off or empty message is not sent");
      MP_CHECK(proc.sendMidiNow("f0 7d 01 f7, b0 15 7f") && sent.size() == 2 && sent[0].isSysEx() &&
                   sent[1].isController() && sent[1].getControllerNumber() == 21 &&
                   sent[1].getControllerValue() == 127,
               "Send now sends both messages, in order");
      MP_CHECK(proc.loadMessage() == "F0 7D 01 F7, B0 07 64" && proc.unloadMessage() == "B0 15 00",
               "and leaves the stored messages as they were");
      proc.outgoingProbe = nullptr;
      proc.releaseResources();
      proc.settingsFileFor(odf).deleteFile();
      if (hadMap) map.replaceWithText(mapBefore);
      else map.deleteFile();
    }
    {
      mp::MasterpieceProcessor proc;  // the next start
      proc.loadGlobalDefaults();
      MP_CHECK(proc.loadMessage() == "F0 7D 01 F7, B0 07 64", "the load message is kept in the general settings");
      MP_CHECK(proc.unloadMessage() == "B0 15 00", "and the unload message");
      MP_CHECK(proc.readyLampLitMessages() == "B0 14 7F, 90 3C 7F" && proc.readyLampDarkMessages() == "B0 14 00",
               "so are the lamp's messages");
    }
    if (had) global.replaceWithText(before);
    else global.deleteFile();
  }
};
static MidiSendSysExTest g_midiSendSysEx;

// A Tutti wired straight into every stop's node, beside the stop's own switch,
// as Coral Pipes' sets are (#211). The stop's switch is not clickable; its knob
// is one level further up. Drawing a stop from the stop list or a combination
// has to move that knob: taking the Tutti for it drew every stop at once.
class TuttiBesideStopTest final : public mp::test::Test {
public:
  TuttiBesideStopTest() : Test("functional.control.tutti-beside-stop", Category::Functional) {}
  void run() override {
    auto sw = [](int id, const char* name, bool latching, bool clickable, int image) {
      return "<Switch><SwitchID>" + std::to_string(id) + "</SwitchID><Name>" + name +
             "</Name><Latching>" + (latching ? "Y" : "N") + "</Latching><Clickable>" +
             (clickable ? "Y" : "N") + "</Clickable>" +
             (image ? "<Disp_ImageSetInstanceID>" + std::to_string(image) +
                          "</Disp_ImageSetInstanceID>"
                    : std::string()) +
             "</Switch>";
    };
    auto link = [](int from, int to) {
      return "<SwitchLinkage><SourceSwitchID>" + std::to_string(from) +
             "</SourceSwitchID><DestSwitchID>" + std::to_string(to) +
             "</DestSwitchID><SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged>"
             "<EngageLinkActionCode>1</EngageLinkActionCode>"
             "<DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>";
    };
    std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General>"
        "<Identification_UniqueOrganID>211</Identification_UniqueOrganID>"
        "<Identification_Name>Tutti beside stops</Identification_Name>"
        "</_General></ObjectList>"
        "<ObjectList ObjectType=\"Division\"><Division><DivisionID>1</DivisionID>"
        "<Name>Pedal</Name></Division></ObjectList>"
        "<ObjectList ObjectType=\"Switch\">" +
        sw(130, "Tutti", true, true, 1) +
        sw(2201, "Stop 1", true, false, 0) + sw(10068, "StopNode 1", false, false, 0) +
        sw(10069, "Knob 1", true, true, 2) +
        sw(2202, "Stop 2", true, false, 0) + sw(10071, "StopNode 2", false, false, 0) +
        sw(10072, "Knob 2", true, true, 3) +
        "</ObjectList><ObjectList ObjectType=\"SwitchLinkage\">" +
        link(2201, 10068) + link(130, 10068) + link(10069, 2201) + link(2201, 10069) +
        link(2202, 10071) + link(130, 10071) + link(10072, 2202) + link(2202, 10072) +
        "</ObjectList><ObjectList ObjectType=\"Stop\">"
        "<Stop><StopID>1</StopID><Name>Principal 16</Name><DivisionID>1</DivisionID>"
        "<ControllingSwitchID>10068</ControllingSwitchID></Stop>"
        "<Stop><StopID>2</StopID><Name>Bourdon 16</Name><DivisionID>1</DivisionID>"
        "<ControllingSwitchID>10071</ControllingSwitchID></Stop>"
        "</ObjectList></Hauptwerk>";

    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                               .getChildFile("mp-tutti-beside-stop");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File file = dir.getChildFile("tutti.Organ_Hauptwerk_xml");
    file.replaceWithText(juce::String::fromUTF8(odf.c_str()));

    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(file);
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      juce::AudioBuffer<float> buf(2, 256);
      juce::MidiBuffer none;
      proc.processBlock(buf, none);

      proc.setStopEngaged(1, true);
      // The window reads a copy of what is drawn, made as the change is: it
      // has it before the next block, and with no audio running at all.
      MP_CHECK(proc.shownStopEngaged(1) && proc.shownSwitchEngaged(10069) &&
                   !proc.shownStopEngaged(2),
               "the window's copy has the stop and its knob as soon as it is drawn");
      proc.processBlock(buf, none);
      MP_CHECK(proc.stopEngaged(1), "the stop drawn is on");
      MP_CHECK(!proc.stopEngaged(2), "drawing one stop leaves the other in");
      MP_CHECK(!proc.switchEngaged(130), "the Tutti stays off");
      MP_CHECK(proc.switchEngaged(10069), "the stop's own knob moves");

      proc.setStopEngaged(1, false);
      proc.processBlock(buf, none);
      MP_CHECK(!proc.stopEngaged(1) && !proc.switchEngaged(10069),
               "pushing the stop in takes its knob with it");

      proc.setSwitchEngaged(130, true);
      proc.processBlock(buf, none);
      MP_CHECK(proc.stopEngaged(1) && proc.stopEngaged(2), "the Tutti still draws both");
      settings.deleteFile();
    }
    dir.deleteRecursively();
  }
};
static TuttiBesideStopTest g_tuttiBesideStop;

// A knob wired into its stop's node twice, as Portsea wires every stop around
// its stop delay (#366): once to draw it while the delay is off, once to push
// it in. Counted per linkage, each knob seemed to feed two stops and was taken
// for a registration aid: no stop had a knob, the player's pistons held no
// stops, and the General cancel pushed none in. The delay switch, wired into
// every node, is still the aid.
class KnobWiredTwiceTest final : public mp::test::Test {
public:
  KnobWiredTwiceTest() : Test("functional.control.knob-wired-twice", Category::Functional) {}
  void run() override {
    auto sw = [](int id, const char* name, bool clickable, int image) {
      return "<Switch><SwitchID>" + std::to_string(id) + "</SwitchID><Name>" + name +
             "</Name><Latching>Y</Latching><Clickable>" + (clickable ? "Y" : "N") + "</Clickable>" +
             (image ? "<Disp_ImageSetInstanceID>" + std::to_string(image) + "</Disp_ImageSetInstanceID>"
                    : std::string()) +
             "</Switch>";
    };
    auto link = [](int from, int to, int condition, bool fromEngaged, bool conditionEngaged, int engage,
                   int disengage) {
      return "<SwitchLinkage><SourceSwitchID>" + std::to_string(from) + "</SourceSwitchID><DestSwitchID>" +
             std::to_string(to) + "</DestSwitchID><ConditionSwitchID>" + std::to_string(condition) +
             "</ConditionSwitchID><SourceSwitchLinkIfEngaged>" + (fromEngaged ? "Y" : "N") +
             "</SourceSwitchLinkIfEngaged><ConditionSwitchLinkIfEngaged>" + (conditionEngaged ? "Y" : "N") +
             "</ConditionSwitchLinkIfEngaged><EngageLinkActionCode>" + std::to_string(engage) +
             "</EngageLinkActionCode><DisengageLinkActionCode>" + std::to_string(disengage) +
             "</DisengageLinkActionCode></SwitchLinkage>";
    };
    // Per stop: knob, delay node, action node; Portsea's four linkages.
    auto stop = [&](int knob, int delay, int node) {
      return link(delay, node, 5016, true, true, 1, 2) + link(knob, node, 5016, true, false, 1, 2) +
             link(5016, node, knob, true, true, 1, 7) + link(knob, node, delay, false, false, 2, 7);
    };
    std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General>"
        "<Identification_UniqueOrganID>366</Identification_UniqueOrganID>"
        "<Identification_Name>Knob wired twice</Identification_Name>"
        "</_General></ObjectList>"
        "<ObjectList ObjectType=\"Division\"><Division><DivisionID>1</DivisionID>"
        "<Name>Choir</Name></Division></ObjectList>"
        "<ObjectList ObjectType=\"Switch\">" +
        sw(5016, "Stop Delay", true, 1) + sw(1037, "CH Harmonic Piccolo 2", true, 2) +
        sw(980036, "Stop 37 delay node", false, 0) + sw(990036, "Stop 37 action node", false, 0) +
        sw(1038, "CH Clarionet 8", true, 3) + sw(980037, "Stop 38 delay node", false, 0) +
        sw(990037, "Stop 38 action node", false, 0) +
        "</ObjectList><ObjectList ObjectType=\"SwitchLinkage\">" + stop(1037, 980036, 990036) +
        stop(1038, 980037, 990037) +
        "</ObjectList><ObjectList ObjectType=\"Stop\">"
        "<Stop><StopID>1037</StopID><Name>1037_Harmonic Piccolo 2</Name><DivisionID>1</DivisionID>"
        "<ControllingSwitchID>990036</ControllingSwitchID></Stop>"
        "<Stop><StopID>1038</StopID><Name>1038_Clarionet 8</Name><DivisionID>1</DivisionID>"
        "<ControllingSwitchID>990037</ControllingSwitchID></Stop>"
        "</ObjectList></Hauptwerk>";

    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                               .getChildFile("mp-knob-wired-twice");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File file = dir.getChildFile("portsea.Organ_Hauptwerk_xml");
    file.replaceWithText(juce::String::fromUTF8(odf.c_str()));

    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(file);
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      juce::AudioBuffer<float> buf(2, 256);
      juce::MidiBuffer none;
      proc.processBlock(buf, none);

      MP_CHECK(proc.playerSwitchFor(990037) == 1038 && proc.playerSwitchFor(990036) == 1037,
               "each stop's node leads to its own knob");
      int stops = 0;
      for (const auto& e : proc.playerCombinations().elements())
        if (e.kind == mp::PlayerCombinations::ElementKind::Stop) ++stops;
      MP_CHECK(stops == 2, "both stops are registration");

      proc.setStopEngaged(1038, true);
      proc.processBlock(buf, none);
      MP_CHECK(proc.stopEngaged(1038) && proc.switchEngaged(1038), "drawing the stop moves its knob");
      MP_CHECK(!proc.switchEngaged(5016) && !proc.stopEngaged(1037), "and nothing else");

      proc.pressGeneralCancel();
      proc.processBlock(buf, none);
      MP_CHECK(!proc.stopEngaged(1038) && !proc.switchEngaged(1038),
               "the General cancel pushes the stop and its knob in");
      settings.deleteFile();
    }
    dir.deleteRecursively();
  }
};
static KnobWiredTwiceTest g_knobWiredTwice;

// A stop that names no rank and reaches its pipes through the pallet wiring,
// as all of Nowa Ruda's do (#304), plays: it was counted as shipping no pipes,
// and every copy of it on the jambs was veiled. A stop that reaches nothing
// is not available: no veil, and the console refuses to draw it.
class PalletStopAvailableTest final : public mp::test::Test {
public:
  PalletStopAvailableTest() : Test("functional.control.pallet-stop-available", Category::Functional) {}
  void run() override {
    auto sw = [](int id, const char* name, bool latching) {
      return "<Switch><SwitchID>" + std::to_string(id) + "</SwitchID><Name>" + name + "</Name><Latching>" +
             (latching ? "Y" : "N") + "</Latching></Switch>";
    };
    auto link = [](int from, int to) {
      return "<SwitchLinkage><SourceSwitchID>" + std::to_string(from) + "</SourceSwitchID><DestSwitchID>" +
             std::to_string(to) +
             "</DestSwitchID><SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged>"
             "<EngageLinkActionCode>1</EngageLinkActionCode>"
             "<DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>";
    };
    std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General>"
        "<Identification_UniqueOrganID>304</Identification_UniqueOrganID>"
        "<Identification_Name>Pallet stops</Identification_Name>"
        "</_General></ObjectList>"
        "<ObjectList ObjectType=\"Division\"><Division><DivisionID>1</DivisionID>"
        "<Name>Great</Name></Division></ObjectList>"
        "<ObjectList ObjectType=\"Switch\">" +
        sw(101, "Principal 8", true) + sw(102, "Piccolo 2", true) + sw(120, "Piccolo 2 (jamb)", true) +
        sw(555, "Pallet C4", false) +
        "</ObjectList><ObjectList ObjectType=\"SwitchLinkage\">" + link(101, 555) + link(102, 120) +
        link(120, 102) +
        "</ObjectList><ObjectList ObjectType=\"Stop\">"
        "<Stop><StopID>1</StopID><Name>Principal 8</Name><DivisionID>1</DivisionID>"
        "<ControllingSwitchID>101</ControllingSwitchID></Stop>"
        "<Stop><StopID>2</StopID><Name>Piccolo 2</Name><DivisionID>1</DivisionID>"
        "<ControllingSwitchID>102</ControllingSwitchID></Stop>"
        "</ObjectList><ObjectList ObjectType=\"Rank\"><Rank><RankID>7</RankID><Name>Principal</Name></Rank>"
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01\">"
        "<Pipe_SoundEngine01><PipeID>71</PipeID><RankID>7</RankID>"
        "<NormalMIDINoteNumber>60</NormalMIDINoteNumber>"
        "<ControllingPalletSwitchID>555</ControllingPalletSwitchID></Pipe_SoundEngine01>"
        "</ObjectList></Hauptwerk>";

    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                               .getChildFile("mp-pallet-stop-available");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File file = dir.getChildFile("pallet.Organ_Hauptwerk_xml");
    file.replaceWithText(juce::String::fromUTF8(odf.c_str()));
    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(file);
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      bool principal = false, piccolo = true;
      for (const auto& e : proc.stopList()) {
        if (e.stopId == 1) principal = e.playable;
        if (e.stopId == 2) piccolo = e.playable;
      }
      MP_CHECK(principal, "a stop wired to its pipe's pallet plays, with no rank named");
      MP_CHECK(!piccolo, "a stop wired to no pipe does not");
      MP_CHECK(proc.unavailableFor(101) == nullptr, "the playing stop is available");
      const auto* own = proc.unavailableFor(102);
      const auto* copy = proc.unavailableFor(120);
      MP_CHECK(own != nullptr && own->noPipes && own->stopId == 2 && copy != nullptr && copy->noPipes &&
                   copy->stopId == 2,
               "the silent stop and its copy on the jamb are named as not available");
      MP_CHECK(proc.unloadedSwitches().count(102) == 0 && proc.unloadedSwitches().count(120) == 0,
               "and neither is veiled");
      settings.deleteFile();
    }
    dir.deleteRecursively();
  }
};
static PalletStopAvailableTest g_palletStopAvailable;

// A demo keeps every stop's action noise: a pipe on a pallet the stop's own
// switch opens, with no key. Nowa Ruda's 35 locked stops counted as playing
// through those, and only the two without a noise were marked (#390). Only a
// pallet a key opens holds pipework. And a locked stop stays in, whatever
// draws it, except a switch the organ starts engaged (Alessandria's noises).
class DemoStopNoiseTest final : public mp::test::Test {
public:
  DemoStopNoiseTest() : Test("functional.control.demo-stop-noise", Category::Functional) {}
  void run() override {
    auto sw = [](int id, const char* name, bool latching, bool on = false) {
      return "<Switch><SwitchID>" + std::to_string(id) + "</SwitchID><Name>" + name + "</Name><Latching>" +
             (latching ? "Y" : "N") + "</Latching><DefaultToEngaged>" + (on ? "Y" : "N") +
             "</DefaultToEngaged></Switch>";
    };
    auto link = [](int from, int to, int condition = 0) {
      return "<SwitchLinkage><SourceSwitchID>" + std::to_string(from) + "</SourceSwitchID><DestSwitchID>" +
             std::to_string(to) + "</DestSwitchID>" +
             (condition != 0 ? "<ConditionSwitchID>" + std::to_string(condition) +
                                   "</ConditionSwitchID><ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged>"
                             : std::string()) +
             "<SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged>"
             "<EngageLinkActionCode>1</EngageLinkActionCode>"
             "<DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>";
    };
    auto pipe = [](int id, int rank, int pallet) {
      return "<Pipe_SoundEngine01><PipeID>" + std::to_string(id) + "</PipeID><RankID>" + std::to_string(rank) +
             "</RankID><NormalMIDINoteNumber>60</NormalMIDINoteNumber><ControllingPalletSwitchID>" +
             std::to_string(pallet) + "</ControllingPalletSwitchID></Pipe_SoundEngine01>";
    };
    auto stop = [](int id, const char* name, int sw) {
      return "<Stop><StopID>" + std::to_string(id) + "</StopID><Name>" + name +
             "</Name><DivisionID>1</DivisionID><ControllingSwitchID>" + std::to_string(sw) +
             "</ControllingSwitchID></Stop>";
    };
    // 900 is the key; it opens the Principal's pallet (555) while 101 is
    // drawn. Each stop's switch also opens its own noise pipe. The Tutti
    // (130) draws both. 140, engaged from the start, runs the noises and
    // controls a locked stop.
    std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General>"
        "<Identification_UniqueOrganID>390</Identification_UniqueOrganID>"
        "<Identification_Name>Demo noises</Identification_Name>"
        "</_General></ObjectList>"
        "<ObjectList ObjectType=\"Division\"><Division><DivisionID>1</DivisionID>"
        "<Name>Great</Name></Division></ObjectList>"
        "<ObjectList ObjectType=\"DivisionInput\"><DivisionInput><DivisionID>1</DivisionID>"
        "<SwitchID>900</SwitchID><NormalMIDINoteNumber>60</NormalMIDINoteNumber></DivisionInput></ObjectList>"
        "<ObjectList ObjectType=\"Switch\">" +
        sw(900, "Key C4", false) + sw(101, "Principal 8", true) + sw(102, "Piccolo 2", true) +
        sw(130, "Tutti", true) + sw(140, "Noises", true, true) + sw(555, "Pallet C4", false) +
        "</ObjectList><ObjectList ObjectType=\"SwitchLinkage\">" + link(900, 555, 101) + link(130, 101) +
        link(130, 102) +
        "</ObjectList><ObjectList ObjectType=\"Stop\">" + stop(1, "Principal 8", 101) +
        stop(2, "Piccolo 2", 102) + stop(3, "Tuba 8", 140) +
        "</ObjectList><ObjectList ObjectType=\"Rank\"><Rank><RankID>7</RankID><Name>Principal</Name></Rank>"
        "<Rank><RankID>8</RankID><Name>Stop action noises</Name></Rank>"
        "<Rank><RankID>9</RankID><Name>Blower</Name></Rank>"
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01\">" +
        pipe(71, 7, 555) + pipe(81, 8, 101) + pipe(82, 8, 102) + pipe(91, 9, 140) +
        "</ObjectList></Hauptwerk>";

    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                               .getChildFile("mp-demo-stop-noise");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File file = dir.getChildFile("noise.Organ_Hauptwerk_xml");
    file.replaceWithText(juce::String::fromUTF8(odf.c_str()));
    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(file);
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      std::map<mp::Id, bool> playable;
      for (const auto& e : proc.stopList()) playable[e.stopId] = e.playable;
      MP_CHECK(playable[1], "the stop a key reaches plays");
      MP_CHECK(!playable[2], "a stop with only its action noise is locked");
      MP_CHECK(!playable[3], "and so is one on the noises' switch");

      // The ranks each stop reaches through its pallets (#1054, #1055): the
      // Principal its rank, the Piccolo none, its noise being no pipework.
      const auto& model = proc.organModel();
      MP_CHECK(model.stops.at(1).palletRanks == std::vector<mp::Id>{7}, "the Principal reaches its rank");
      MP_CHECK(model.stops.at(2).palletRanks.empty() && model.stops.at(3).palletRanks.empty(),
               "a noise is no stop's rank");
      MP_CHECK(mp::ranksOfStop(model, 1) == std::vector<mp::Id>{7}, "the voicing lists the Principal's rank");
      MP_CHECK(proc.liveDivisionOfRank(proc.liveRankIndexOf(7)) == proc.liveDivisionIndexOf(1),
               "and its division's fader reaches it");
      MP_CHECK(proc.liveDivisionOfRank(proc.liveRankIndexOf(8)) == -1, "the noises answer to no division fader");

      proc.setSwitchEngaged(130, true);
      MP_CHECK(proc.stopEngaged(1) && proc.switchEngaged(101), "the Tutti draws the Principal");
      MP_CHECK(!proc.switchEngaged(102) && !proc.stopEngaged(2), "and leaves the locked Piccolo in");
      proc.setStopEngaged(2, true);
      MP_CHECK(!proc.switchEngaged(102) && !proc.stopEngaged(2), "drawing it directly does too");
      MP_CHECK(proc.switchEngaged(140), "the noises' switch is left running");
      settings.deleteFile();
    }
    dir.deleteRecursively();
  }
};
static DemoStopNoiseTest g_demoStopNoise;

// A GrandOrgue set lists its couplers and tremulants with the stops, each a
// stop with no ranks on the switch that works it. They counted as stops with
// no pipes, and the switches were held off: on the Walcker Wildervank set no
// coupler and no tremulant could be drawn (#490). A stop whose switch works a
// coupler or a tremulant is a control; a stop with no pipes stays locked.
class ControlStopTest final : public mp::test::Test {
public:
  ControlStopTest() : Test("functional.control.coupler-tremulant-stops", Category::Functional) {}
  void run() override {
    auto sw = [](int id, const char* name, bool latching) {
      return "<Switch><SwitchID>" + std::to_string(id) + "</SwitchID><Name>" + name + "</Name><Latching>" +
             (latching ? "Y" : "N") + "</Latching><DefaultToEngaged>N</DefaultToEngaged></Switch>";
    };
    auto stop = [](int id, const char* name, int sw) {
      return "<Stop><StopID>" + std::to_string(id) + "</StopID><Name>" + name +
             "</Name><DivisionID>1</DivisionID><ControllingSwitchID>" + std::to_string(sw) +
             "</ControllingSwitchID></Stop>";
    };
    auto pipe = [](int id, int rank, int pallet) {
      return "<Pipe_SoundEngine01><PipeID>" + std::to_string(id) + "</PipeID><RankID>" + std::to_string(rank) +
             "</RankID><NormalMIDINoteNumber>60</NormalMIDINoteNumber><ControllingPalletSwitchID>" +
             std::to_string(pallet) + "</ControllingPalletSwitchID></Pipe_SoundEngine01>";
    };
    // 900 is the key; it opens the Principal's pallet (555) while 101 is
    // drawn. The Piccolo (102) has only its action noise. 150 is the octave
    // coupler's switch, 160 the tremulant's; each is also a stop with no ranks.
    std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General>"
        "<Identification_UniqueOrganID>490</Identification_UniqueOrganID>"
        "<Identification_Name>Control stops</Identification_Name>"
        "</_General></ObjectList>"
        "<ObjectList ObjectType=\"Division\"><Division><DivisionID>1</DivisionID>"
        "<Name>Great</Name></Division></ObjectList>"
        "<ObjectList ObjectType=\"Keyboard\"><Keyboard><KeyboardID>1</KeyboardID>"
        "<Name>Great</Name></Keyboard></ObjectList>"
        "<ObjectList ObjectType=\"DivisionInput\"><DivisionInput><DivisionID>1</DivisionID>"
        "<SwitchID>900</SwitchID><NormalMIDINoteNumber>60</NormalMIDINoteNumber></DivisionInput></ObjectList>"
        "<ObjectList ObjectType=\"Switch\">" +
        sw(900, "Key C4", false) + sw(101, "Principal 8", true) + sw(102, "Piccolo 2", true) +
        sw(150, "Great Octave", true) + sw(160, "Tremulant", true) + sw(555, "Pallet C4", false) +
        sw(170, "Ped. to Gt. Pistons", true) + sw(301, "Pedal piston 1", false) + sw(201, "Great piston 1", false) +
        "</ObjectList><ObjectList ObjectType=\"SwitchLinkage\">"
        // Upper Norwood's piston coupler: the pedal piston fires the Great's
        // while 170 is drawn, and 170 is a stop with no ranks.
        "<SwitchLinkage><SourceSwitchID>301</SourceSwitchID><DestSwitchID>201</DestSwitchID>"
        "<ConditionSwitchID>170</ConditionSwitchID><ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged>"
        "<SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged><EngageLinkActionCode>4</EngageLinkActionCode>"
        "<DisengageLinkActionCode>7</DisengageLinkActionCode></SwitchLinkage>"
        "<SwitchLinkage><SourceSwitchID>900</SourceSwitchID><DestSwitchID>555</DestSwitchID>"
        "<ConditionSwitchID>101</ConditionSwitchID><ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged>"
        "<SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged><EngageLinkActionCode>1</EngageLinkActionCode>"
        "<DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>"
        "</ObjectList><ObjectList ObjectType=\"KeyAction\"><KeyAction><SourceKeyboardID>1</SourceKeyboardID>"
        "<DestDivisionID>1</DestDivisionID><ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode>"
        "<MIDINoteNumberIncrement>12</MIDINoteNumberIncrement><ConditionSwitchID>150</ConditionSwitchID>"
        "<ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged></KeyAction>"
        "</ObjectList><ObjectList ObjectType=\"Tremulant\"><Tremulant><TremulantID>1</TremulantID>"
        "<Name>Tremulant</Name><ControllingSwitchID>160</ControllingSwitchID></Tremulant>"
        "</ObjectList><ObjectList ObjectType=\"Stop\">" +
        stop(1, "Principal 8", 101) + stop(2, "Piccolo 2", 102) + stop(4, "Great Octave", 150) +
        stop(5, "Tremulant", 160) + stop(6, "Ped. to Gt. Pistons", 170) +
        "</ObjectList><ObjectList ObjectType=\"Rank\"><Rank><RankID>7</RankID><Name>Principal</Name></Rank>"
        "<Rank><RankID>8</RankID><Name>Stop action noises</Name></Rank>"
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01\">" +
        pipe(71, 7, 555) + pipe(81, 8, 101) + pipe(82, 8, 102) + "</ObjectList></Hauptwerk>";

    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                               .getChildFile("mp-control-stops");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File file = dir.getChildFile("controls.Organ_Hauptwerk_xml");
    file.replaceWithText(juce::String::fromUTF8(odf.c_str()));
    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(file);
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      std::map<mp::Id, bool> playable, control;
      for (const auto& e : proc.stopList()) {
        playable[e.stopId] = e.playable;
        control[e.stopId] = e.control;
      }
      MP_CHECK(playable[1], "the stop a key reaches plays");
      MP_CHECK(!playable[2], "a stop with only its action noise is locked");
      MP_CHECK(playable[4], "the coupler listed as a stop is available");
      MP_CHECK(playable[5], "and so is the tremulant");
      MP_CHECK(playable[6], "and the piston coupler, whose switch gates the pistons' wire");
      MP_CHECK(control[4] && control[5] && control[6] && !control[1] && !control[2],
               "only those three are controls; the Principal, played through its pallet, is not");
      MP_CHECK(proc.unavailableFor(150) == nullptr && proc.unavailableFor(160) == nullptr &&
                   proc.unavailableFor(170) == nullptr,
               "none refuses a click");

      proc.setSwitchEngaged(170, true);
      MP_CHECK(proc.switchEngaged(170), "the piston coupler draws");
      proc.setSwitchEngaged(301, true);
      MP_CHECK(proc.switchEngaged(201), "and the pedal piston fires the Great's");
      proc.setSwitchEngaged(301, false);
      proc.setSwitchEngaged(170, false);
      proc.setSwitchEngaged(301, true);
      MP_CHECK(!proc.switchEngaged(201), "with the coupler in, it does not");
      proc.setSwitchEngaged(301, false);

      proc.setSwitchEngaged(150, true);
      MP_CHECK(proc.switchEngaged(150), "the coupler draws");
      proc.setStopEngaged(5, true);
      MP_CHECK(proc.switchEngaged(160), "the tremulant draws");
      proc.setSwitchEngaged(150, false);
      MP_CHECK(!proc.switchEngaged(150), "and the coupler goes back in");
      proc.setStopEngaged(2, true);
      MP_CHECK(!proc.switchEngaged(102), "the locked Piccolo stays in");
      settings.deleteFile();
    }
    dir.deleteRecursively();
  }
};
static ControlStopTest g_controlStop;

// A demo can list pipes for every stop and ship the samples of a few: Brasov
// far lists 35 stops and ships 8 (#390). A rank none of whose samples is on
// disk or in the archive counts as having no pipes, and its stop is not
// available. A rank whose pipes name no sample file is left as it was.
class DemoUnshippedRankTest final : public mp::test::Test {
public:
  DemoUnshippedRankTest() : Test("functional.control.demo-unshipped-rank", Category::Functional) {}
  void run() override {
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                .getChildFile("mp-demo-unshipped-rank");
    root.deleteRecursively();
    const juce::File defs = root.getChildFile("OrganDefinitions");
    const juce::File pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000002");
    defs.createDirectory();
    pkg.createDirectory();
    {
      // A real file: this load reads its samples.
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::OutputStream> os(pkg.getChildFile("shipped.wav").createOutputStream());
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, {}, 0));
      juce::AudioBuffer<float> tone(1, 4800);
      tone.clear();
      w->writeFromAudioSampleBuffer(tone, 0, 4800);
    }
    auto stop = [](int id, const char* name, int rank) {
      return "<Stop><StopID>" + std::to_string(id) + "</StopID><Name>" + name +
             "</Name><DivisionID>1</DivisionID><ControllingSwitchID>" + std::to_string(100 + id) +
             "</ControllingSwitchID></Stop>";
    };
    auto pipe = [](int id, int rank) {
      return "<Pipe_SoundEngine01><PipeID>" + std::to_string(id) + "</PipeID><RankID>" + std::to_string(rank) +
             "</RankID><NormalMIDINoteNumber>60</NormalMIDINoteNumber></Pipe_SoundEngine01>";
    };
    std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Unshipped</Identification_Name>"
        "<Identification_UniqueOrganID>391</Identification_UniqueOrganID></_General></ObjectList>"
        "<ObjectList ObjectType=\"Division\"><Division><DivisionID>1</DivisionID><Name>Great</Name></Division>"
        "</ObjectList><ObjectList ObjectType=\"Switch\">"
        "<Switch><SwitchID>101</SwitchID><Name>Principal 8</Name></Switch>"
        "<Switch><SwitchID>102</SwitchID><Name>Trumpet 8</Name></Switch>"
        "<Switch><SwitchID>103</SwitchID><Name>Bourdon 8</Name></Switch>"
        "<Switch><SwitchID>104</SwitchID><Name>Ped + I</Name></Switch>"
        "<Switch><SwitchID>105</SwitchID><Name>Coupler node</Name></Switch>"
        "</ObjectList><ObjectList ObjectType=\"SwitchLinkage\">"
        "<SwitchLinkage><SourceSwitchID>104</SourceSwitchID><DestSwitchID>105</DestSwitchID>"
        "<EngageLinkActionCode>1</EngageLinkActionCode>"
        "<DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>"
        "</ObjectList><ObjectList ObjectType=\"KeyAction\">"
        "<KeyAction><SourceKeyboardID>1</SourceKeyboardID>"
        "<DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>1</DestDivisionID>"
        "<ActionTypeCode>1</ActionTypeCode><ConditionSwitchID>105</ConditionSwitchID>"
        "<ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged></KeyAction>"
        "</ObjectList><ObjectList ObjectType=\"Stop\">" +
        stop(1, "Principal 8", 7) + stop(2, "Trumpet 8", 8) + stop(3, "Bourdon 8", 9) +
        stop(4, "Ped + I", 10) +
        "</ObjectList><ObjectList ObjectType=\"StopRank\">"
        "<StopRank><StopID>1</StopID><RankID>7</RankID></StopRank>"
        "<StopRank><StopID>2</StopID><RankID>8</RankID></StopRank>"
        "<StopRank><StopID>3</StopID><RankID>9</RankID></StopRank>"
        "<StopRank><StopID>4</StopID><RankID>10</RankID></StopRank>"
        "</ObjectList><ObjectList ObjectType=\"Sample\">"
        "<Sample><SampleID>71</SampleID><InstallationPackageID>2</InstallationPackageID>"
        "<SampleFilename>shipped.wav</SampleFilename></Sample>"
        "<Sample><SampleID>81</SampleID><InstallationPackageID>2</InstallationPackageID>"
        "<SampleFilename>Trumpet\\060.wav</SampleFilename></Sample>"
        "<Sample><SampleID>91</SampleID><InstallationPackageID>2</InstallationPackageID>"
        "<SampleFilename>Noise\\coupler.wav</SampleFilename></Sample>"
        "</ObjectList><ObjectList ObjectType=\"Rank\"><Rank><RankID>7</RankID><Name>Principal</Name></Rank>"
        "<Rank><RankID>8</RankID><Name>Trumpet</Name></Rank><Rank><RankID>9</RankID><Name>Bourdon</Name></Rank>"
        "<Rank><RankID>10</RankID><Name>Coupler noise</Name></Rank>"
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01\">" +
        pipe(701, 7) + pipe(801, 8) + pipe(901, 9) + pipe(1001, 10) +
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">"
        "<Pipe_SoundEngine01_Layer><LayerID>7011</LayerID><PipeID>701</PipeID></Pipe_SoundEngine01_Layer>"
        "<Pipe_SoundEngine01_Layer><LayerID>8011</LayerID><PipeID>801</PipeID></Pipe_SoundEngine01_Layer>"
        "<Pipe_SoundEngine01_Layer><LayerID>10011</LayerID><PipeID>1001</PipeID></Pipe_SoundEngine01_Layer>"
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">"
        "<Pipe_SoundEngine01_AttackSample><UniqueID>1</UniqueID><LayerID>7011</LayerID><SampleID>71</SampleID>"
        "</Pipe_SoundEngine01_AttackSample>"
        "<Pipe_SoundEngine01_AttackSample><UniqueID>2</UniqueID><LayerID>8011</LayerID><SampleID>81</SampleID>"
        "</Pipe_SoundEngine01_AttackSample>"
        "<Pipe_SoundEngine01_AttackSample><UniqueID>3</UniqueID><LayerID>10011</LayerID><SampleID>91</SampleID>"
        "</Pipe_SoundEngine01_AttackSample>"
        "</ObjectList></Hauptwerk>";
    const juce::File file = defs.getChildFile("unshipped.Organ_Hauptwerk_xml");
    file.replaceWithText(juce::String::fromUTF8(odf.c_str()));
    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(file);
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(file, 0, false).ok, "the organ loads");
      std::map<mp::Id, bool> playable;
      for (const auto& e : proc.stopList()) playable[e.stopId] = e.playable;
      MP_CHECK(playable[1], "a rank whose sample is on disk plays");
      MP_CHECK(!playable[2], "a rank whose samples are nowhere is not available");
      MP_CHECK(playable[3], "a rank whose pipes name no sample is left as it was");
      const auto* why = proc.unavailableFor(102);
      MP_CHECK(why != nullptr && why->noPipes && why->stopId == 2, "the console names the unshipped stop");
      // A coupler whose noise rank ships nothing still couples (#835).
      MP_CHECK(playable[4], "a coupler stop with an unshipped noise rank stays available");
      MP_CHECK(proc.unavailableFor(104) == nullptr, "its knob takes a click");
      proc.setSwitchEngaged(104, true);
      MP_CHECK(proc.switchEngaged(104) && proc.switchEngaged(105), "drawing it engages the coupler");
      settings.deleteFile();
    }
    root.deleteRecursively();
  }
};
static DemoUnshippedRankTest g_demoUnshippedRank;

// St David's gives each tremulant stop a rank of its own, the motor's noise,
// and the tremulant itself is the switch that swaps each stop's tremmed rank
// in. With the noise's samples missing the tremulant counted as a stop with
// no pipes and was not available, while its tremmed ranks were loaded (#552).
// A tremulant whose tremmed ranks ship is available; one whose tremmed ranks
// ship nothing either is still locked.
class TremulantWithNoiseRankTest final : public mp::test::Test {
public:
  TremulantWithNoiseRankTest() : Test("functional.control.tremulant-noise-rank", Category::Functional) {}
  void run() override {
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                .getChildFile("mp-tremulant-noise-rank");
    root.deleteRecursively();
    const juce::File defs = root.getChildFile("OrganDefinitions");
    const juce::File pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000002");
    defs.createDirectory();
    pkg.createDirectory();
    for (const char* name : {"flute.wav", "flute-trem.wav"}) {
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::OutputStream> os(pkg.getChildFile(name).createOutputStream());
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, {}, 0));
      juce::AudioBuffer<float> tone(1, 4800);
      tone.clear();
      w->writeFromAudioSampleBuffer(tone, 0, 4800);
    }
    auto stop = [](int id, const char* name) {
      return "<Stop><StopID>" + std::to_string(id) + "</StopID><Name>" + name +
             "</Name><DivisionID>1</DivisionID><ControllingSwitchID>" + std::to_string(100 + id) +
             "</ControllingSwitchID></Stop>";
    };
    auto stopRank = [](int stopId, int rank, int alternate, int altSwitch) {
      std::string s = "<StopRank><StopID>" + std::to_string(stopId) + "</StopID><RankID>" + std::to_string(rank) +
                      "</RankID>";
      if (alternate != 0)
        s += "<AlternateRankID>" + std::to_string(alternate) + "</AlternateRankID><SwitchIDToSwitchToAlternateRank>" +
             std::to_string(altSwitch) + "</SwitchIDToSwitchToAlternateRank>";
      return s + "</StopRank>";
    };
    auto sample = [](int id, const char* file) {
      return "<Sample><SampleID>" + std::to_string(id) + "</SampleID><InstallationPackageID>2</InstallationPackageID>"
             "<SampleFilename>" + file + "</SampleFilename></Sample>";
    };
    // One pipe per rank, rank r's pipe r*10+1, its layer r*100+11, playing
    // sample r.
    std::string pipes, layers, attacks;
    for (int r : {7, 8, 10, 11, 12, 13}) {
      const std::string p = std::to_string(r * 10 + 1), l = std::to_string(r * 100 + 11), s = std::to_string(r);
      pipes += "<Pipe_SoundEngine01><PipeID>" + p + "</PipeID><RankID>" + s +
               "</RankID><NormalMIDINoteNumber>60</NormalMIDINoteNumber></Pipe_SoundEngine01>";
      layers += "<Pipe_SoundEngine01_Layer><LayerID>" + l + "</LayerID><PipeID>" + p + "</PipeID></Pipe_SoundEngine01_Layer>";
      attacks += "<Pipe_SoundEngine01_AttackSample><UniqueID>" + s + "</UniqueID><LayerID>" + l + "</LayerID><SampleID>" +
                 s + "</SampleID></Pipe_SoundEngine01_AttackSample>";
    }
    // The Flute (1) ships, and so does its tremmed rank, swapped in by the
    // Tremulant (4), whose own rank is a motor noise that ships nothing. The
    // Trumpet (2) ships nothing, nor does its tremmed rank, swapped in by the
    // Trumpet Tremulant (5), whose noise ships nothing either.
    std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Tremulant noise</Identification_Name>"
        "<Identification_UniqueOrganID>552</Identification_UniqueOrganID></_General></ObjectList>"
        "<ObjectList ObjectType=\"Division\"><Division><DivisionID>1</DivisionID><Name>Swell</Name></Division>"
        "</ObjectList><ObjectList ObjectType=\"Switch\">"
        "<Switch><SwitchID>101</SwitchID><Name>Flute 8</Name></Switch>"
        "<Switch><SwitchID>102</SwitchID><Name>Trumpet 8</Name></Switch>"
        "<Switch><SwitchID>104</SwitchID><Name>Tremulant</Name></Switch>"
        "<Switch><SwitchID>105</SwitchID><Name>Trumpet Tremulant</Name></Switch>"
        "</ObjectList><ObjectList ObjectType=\"Stop\">" +
        stop(1, "Flute 8") + stop(2, "Trumpet 8") + stop(4, "Tremulant") + stop(5, "Trumpet Tremulant") +
        "</ObjectList><ObjectList ObjectType=\"StopRank\">" + stopRank(1, 7, 10, 104) + stopRank(2, 8, 13, 105) +
        stopRank(4, 11, 0, 0) + stopRank(5, 12, 0, 0) +
        "</ObjectList><ObjectList ObjectType=\"Sample\">" + sample(7, "flute.wav") + sample(10, "flute-trem.wav") +
        sample(8, "Trumpet\\060.wav") + sample(13, "Trumpet trem\\060.wav") + sample(11, "Noises; Trem\\036-c.wav") +
        sample(12, "Noises; Trumpet trem\\036-c.wav") +
        "</ObjectList><ObjectList ObjectType=\"Rank\"><Rank><RankID>7</RankID><Name>Flute</Name></Rank>"
        "<Rank><RankID>8</RankID><Name>Trumpet</Name></Rank><Rank><RankID>10</RankID><Name>Flute tremmed</Name></Rank>"
        "<Rank><RankID>11</RankID><Name>Noises: Trem</Name></Rank><Rank><RankID>12</RankID><Name>Noises: Trumpet trem</Name></Rank>"
        "<Rank><RankID>13</RankID><Name>Trumpet tremmed</Name></Rank>"
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01\">" + pipes +
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">" + layers +
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">" + attacks +
        "</ObjectList></Hauptwerk>";
    const juce::File file = defs.getChildFile("tremnoise.Organ_Hauptwerk_xml");
    file.replaceWithText(juce::String::fromUTF8(odf.c_str()));
    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(file);
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(file, 0, false).ok, "the organ loads");
      std::map<mp::Id, bool> playable, control;
      for (const auto& e : proc.stopList()) {
        playable[e.stopId] = e.playable;
        control[e.stopId] = e.control;
      }
      MP_CHECK(playable[1], "the Flute plays");
      MP_CHECK(playable[4], "the Tremulant is available with its motor noise missing");
      MP_CHECK(proc.unavailableFor(104) == nullptr, "and its knob takes a click");
      MP_CHECK(!control[4], "its noise rank can still be left out in Organ settings");
      MP_CHECK(!playable[2], "the Trumpet, shipping nothing, is not available");
      MP_CHECK(!playable[5], "nor its tremulant, whose tremmed rank ships nothing");
      proc.setStopEngaged(4, true);
      MP_CHECK(proc.switchEngaged(104), "the Tremulant draws");
      proc.setStopEngaged(5, true);
      MP_CHECK(!proc.switchEngaged(105), "the Trumpet Tremulant stays in");
      settings.deleteFile();
    }
    root.deleteRecursively();
  }
};
static TremulantWithNoiseRankTest g_tremulantNoiseRank;

// A division played from its keys through division inputs, as Hill,
// Burton-Berlin plays every manual (#345): the key's switch drives the input
// for its note while the Unison Off is in. Drawn, the Unison Off silences the
// manual's own division; an octave coupler off the same manual still sounds.
class DivisionInputTest final : public mp::test::Test {
public:
  DivisionInputTest() : Test("functional.control.division-input-unison-off", Category::Functional) {}
  void run() override {
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                .getChildFile("mp-division-input");
    root.deleteRecursively();
    const auto defs = root.getChildFile("OrganDefinitions");
    const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    defs.createDirectory();
    pkg.createDirectory();
    {
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile("tone.wav").createOutputStream());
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
    auto pipe = [](int id, int note) {
      return "<Pipe_SoundEngine01><PipeID>" + std::to_string(id) + "</PipeID><RankID>201</RankID><NormalMIDINoteNumber>" +
             std::to_string(note) + "</NormalMIDINoteNumber></Pipe_SoundEngine01>";
    };
    auto layer = [](int id) {
      return "<Pipe_SoundEngine01_Layer><LayerID>" + std::to_string(id + 100) + "</LayerID><PipeID>" + std::to_string(id) +
             "</PipeID></Pipe_SoundEngine01_Layer>";
    };
    auto attack = [](int id) {
      return "<Pipe_SoundEngine01_AttackSample><UniqueID>" + std::to_string(id + 200) + "</UniqueID><LayerID>" +
             std::to_string(id + 100) + "</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>";
    };
    auto sw = [](int id, const char* name, bool latching) {
      return "<Switch><SwitchID>" + std::to_string(id) + "</SwitchID><Name>" + name + "</Name><Latching>" +
             (latching ? "Y" : "N") + "</Latching></Switch>";
    };
    const auto odf = defs.getChildFile("hill.Organ_Hauptwerk_xml");
    odf.replaceWithText(juce::String(
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Division inputs</Identification_Name>"
        "<Identification_UniqueOrganID>345</Identification_UniqueOrganID></_General></ObjectList>"
        "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
        "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
        "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
        "<SampleFilename>tone.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
        "<Pitch_ExactSamplePitch>130.81</Pitch_ExactSamplePitch></Sample></ObjectList>"
        "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>Open Diapason</Name></Rank></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\">" +
        pipe(301, 36) + pipe(302, 48) +
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">" + layer(301) + layer(302) +
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">" + attack(301) + attack(302) +
        "</ObjectList><ObjectList ObjectType=\"Keyboard\">"
        "<Keyboard><KeyboardID>4</KeyboardID><Name>Swell manual</Name><DefaultInputOutputKeyboardAsgnCode>2</DefaultInputOutputKeyboardAsgnCode>"
        "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey>"
        "<Hint_PrimaryAssociatedDivisionID>4</Hint_PrimaryAssociatedDivisionID></Keyboard>"
        "</ObjectList><ObjectList ObjectType=\"Division\"><Division><DivisionID>4</DivisionID><Name>Swell</Name></Division></ObjectList>"
        "<ObjectList ObjectType=\"KeyboardKey\"><KeyboardKey><KeyboardID>4</KeyboardID><SwitchID>5036</SwitchID>"
        "<NormalMIDINoteNumber>36</NormalMIDINoteNumber></KeyboardKey></ObjectList>"
        "<ObjectList ObjectType=\"DivisionInput\"><DivisionInput><DivisionID>4</DivisionID><SwitchID>34036</SwitchID>"
        "<NormalMIDINoteNumber>36</NormalMIDINoteNumber></DivisionInput></ObjectList>"
        // The octave coupler, a key action off the manual onto its own division.
        "<ObjectList ObjectType=\"KeyAction\"><KeyAction><SourceKeyboardID>4</SourceKeyboardID>"
        "<DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>4</DestDivisionID>"
        "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey>"
        "<NumberOfKeys>61</NumberOfKeys><MIDINoteNumberIncrement>12</MIDINoteNumberIncrement>"
        "<ConditionSwitchID>1104</ConditionSwitchID></KeyAction></ObjectList>"
        "<ObjectList ObjectType=\"Stop\"><Stop><StopID>901</StopID><Name>Open Diapason 8</Name><DivisionID>4</DivisionID>"
        "<ControllingSwitchID>1101</ControllingSwitchID></Stop></ObjectList>"
        "<ObjectList ObjectType=\"StopRank\"><StopRank><StopID>901</StopID><RankID>201</RankID>"
        "<MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
        "<NumberOfMappedDivisionInputNodes>13</NumberOfMappedDivisionInputNodes></StopRank></ObjectList>"
        "<ObjectList ObjectType=\"Switch\">" +
        sw(1101, "Open Diapason 8", true) + sw(1104, "SW. Octave", true) + sw(13074, "SW. Unison Off", true) +
        sw(5036, "Manual key 36", false) + sw(34036, "Man4 DivInp36", false) +
        "</ObjectList><ObjectList ObjectType=\"SwitchLinkage\"><SwitchLinkage><SourceSwitchID>5036</SourceSwitchID>"
        "<DestSwitchID>34036</DestSwitchID><ConditionSwitchID>13074</ConditionSwitchID>"
        "<SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged><ConditionSwitchLinkIfEngaged>N</ConditionSwitchLinkIfEngaged>"
        "<EngageLinkActionCode>1</EngageLinkActionCode><DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>"
        "</ObjectList></Hauptwerk>"));

    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
    proc.clearChannelAssignments();
    proc.setKeyboardForChannel(1, 4);
    juce::AudioBuffer<float> buf(2, 256);
    auto block = [&](juce::MidiBuffer m) {
      buf.clear();
      proc.processBlock(buf, m);
    };
    auto key = [&](bool down) {
      juce::MidiBuffer m;
      m.addEvent(down ? juce::MidiMessage::noteOn(1, 36, 0.8f) : juce::MidiMessage::noteOff(1, 36), 0);
      block(m);
      for (int i = 0; i < 4; ++i) block({});
    };
    auto quiet = [&] {
      for (int i = 0; i < 400; ++i) block({});
    };
    auto voices = [&] { return proc.voiceStats().activeVoices; };

    proc.setStopEngaged(901, true);
    block({});
    key(true);
    MP_CHECK(voices() == 1, "the key sounds its division through the input, once: " + std::to_string(voices()));
    key(false);
    quiet();
    MP_CHECK(voices() == 0, "and lets it go");

    proc.setSwitchEngaged(13074, true);
    block({});
    key(true);
    MP_CHECK(voices() == 0, "with the Unison Off drawn the manual's own division is silent: " + std::to_string(voices()));
    key(false);
    quiet();

    proc.setSwitchEngaged(1104, true);
    block({});
    key(true);
    MP_CHECK(voices() == 1, "the octave coupler still sounds with the Unison Off: " + std::to_string(voices()));
    key(false);
    quiet();

    proc.setSwitchEngaged(13074, false);
    block({});
    key(true);
    MP_CHECK(voices() == 2, "unison and octave together: " + std::to_string(voices()));
    key(false);
    quiet();

    proc.setSwitchEngaged(1104, false);
    proc.setStopEngaged(901, false);
    block({});
    key(true);
    MP_CHECK(voices() == 0, "no stop drawn, nothing sounds");
    proc.setStopEngaged(901, true);
    for (int i = 0; i < 4; ++i) block({});
    MP_CHECK(voices() == 1, "a stop drawn while the key is down speaks at once: " + std::to_string(voices()));
    key(false);
    quiet();
    MP_CHECK(voices() == 0, "and the key let go releases it");

    settings.deleteFile();
    root.deleteRecursively();
  }
};
static DivisionInputTest g_divisionInput;


#endif  // MP_TEST_HAS_AUDIO
