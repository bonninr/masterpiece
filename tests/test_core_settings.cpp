#include "test_core.h"

#ifdef MP_TEST_HAS_AUDIO

// A demo's definition names the whole organ's samples and ships a few stops'
// worth. Whether its package was there was decided by one sample, whichever
// the model listed first, so the Nancy demo was asked for its own package.
// Any of its samples now says the package is here; a package folder with
// none of them still counts as missing.
class DemoPackageHereTest final : public mp::test::Test {
public:
  DemoPackageHereTest() : Test("functional.archive.demo-package-here", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    const fs::path base = fs::temp_directory_path() / "mp-demo-package";
    std::error_code ec;
    fs::remove_all(base, ec);
    fs::create_directories(base / "OrganDefinitions");
    fs::create_directories(base / "OrganInstallationPackages" / "900291" / "Principal");
    fs::create_directories(base / "OrganInstallationPackages" / "900292" / "Other");
    std::ofstream(base / "OrganInstallationPackages" / "900292" / "Other" / "readme.txt") << "not a sample";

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
        tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 261.63 * i / 48000.0)));
      w->writeFromAudioSampleBuffer(tone, 0, 48000);
    }
    // Sixty samples named, one shipped: middle C.
    std::ofstream(base / "OrganInstallationPackages" / "900291" / "Principal" / "060.wav", std::ios::binary)
        << std::string(static_cast<const char*>(wav.getData()), wav.getSize());

    std::string samples, pipes, layers, attacks;
    for (int note = 36; note < 96; ++note) {
      const std::string n = std::to_string(note), s = std::to_string(100 + note), p = std::to_string(300 + note),
                        l = std::to_string(400 + note), a = std::to_string(500 + note);
      samples += "<Sample><SampleID>" + s + "</SampleID><InstallationPackageID>900291</InstallationPackageID>"
                 "<SampleFilename>Principal\\0" + n + ".wav</SampleFilename></Sample>";
      pipes += "<Pipe_SoundEngine01><PipeID>" + p + "</PipeID><RankID>201</RankID><NormalMIDINoteNumber>" + n +
               "</NormalMIDINoteNumber></Pipe_SoundEngine01>";
      layers += "<Pipe_SoundEngine01_Layer><LayerID>" + l + "</LayerID><PipeID>" + p + "</PipeID></Pipe_SoundEngine01_Layer>";
      attacks += "<Pipe_SoundEngine01_AttackSample><UniqueID>" + a + "</UniqueID><LayerID>" + l + "</LayerID><SampleID>" + s +
                 "</SampleID></Pipe_SoundEngine01_AttackSample>";
    }
    samples += "<Sample><SampleID>99</SampleID><InstallationPackageID>900292</InstallationPackageID>"
               "<SampleFilename>Other\\036.wav</SampleFilename></Sample>";
    const fs::path odf = base / "OrganDefinitions" / "Demo.Organ_Hauptwerk_xml";
    std::ofstream(odf) <<
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Demo</Identification_Name>"
        "<Identification_UniqueOrganID>291</Identification_UniqueOrganID></_General></ObjectList>"
        "<ObjectList ObjectType=\"Sample\">" + samples + "</ObjectList>"
        "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>Principal</Name></Rank></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\">" + pipes + "</ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">" + layers + "</ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">" + attacks + "</ObjectList>"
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

    const juce::File odfFile(juce::String(odf.string()));
    std::vector<std::string> asked;
    mp::MasterpieceProcessor proc;
    proc.packageAsker = [&](const std::string& package, const std::string&, const std::string&) {
      asked.push_back(package);
      return std::string();
    };
    proc.prepareToPlay(48000.0, 256);
    const auto r = proc.loadOrgan(odfFile, 0, false);
    proc.settingsFileFor(odfFile).deleteFile();
    MP_CHECK(r.ok, "the demo loads");
    std::string list;
    for (const auto& p : asked) list += p + " ";
    MP_CHECK(asked.size() == 1 && asked[0] == "900292",
             "asked only for the package whose folder holds none of its samples: " + list);
    proc.clearChannelAssignments();
    proc.setKeyboardForChannel(1, 701);
    proc.setStopEngaged(901, true);
    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer on;
    on.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
    proc.processBlock(buf, on);
    for (int i = 0; i < 4; ++i) {
      juce::MidiBuffer none;
      proc.processBlock(buf, none);
    }
    MP_CHECK(proc.voiceStats().activeVoices == 1, "and the shipped pipe sounds");

    // "Play without it" is kept for the organ: the next load asks nothing.
    asked.clear();
    const auto again = proc.loadOrgan(odfFile, 0, false);
    proc.settingsFileFor(odfFile).deleteFile();
    MP_CHECK(again.ok && asked.empty(), "played without once, the package is not asked for again");
    fs::remove_all(base, ec);
  }
};
static DemoPackageHereTest g_demoPackageHere;

// A set sold as several packages, each downloaded and unpacked into a folder
// of its own, side by side (#522): the definition in one, a package in each of
// the others. Both packages are found beside the organ with nothing asked,
// and kept. A package further away is asked for; the player may pick the
// package's own folder, and the chooser opens in the folder that holds the
// organ's.
class PackagesBesideOrganTest final : public mp::test::Test {
public:
  PackagesBesideOrganTest() : Test("functional.archive.packages-beside-organ", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    const fs::path base = fs::temp_directory_path() / "mp-packages-beside";
    std::error_code ec;
    fs::remove_all(base, ec);
    fs::create_directories(base / "Demo_ODF" / "OrganDefinitions");
    fs::create_directories(base / "Demo_ODF" / "OrganInstallationPackages");
    fs::create_directories(base / "Surround1" / "OrganInstallationPackages" / "900521" / "Principal");
    fs::create_directories(base / "Surround2" / "OrganInstallationPackages" / "900522" / "Flute");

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
        tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 65.41 * i / 48000.0)));
      w->writeFromAudioSampleBuffer(tone, 0, 48000);
    }
    const std::string tone(static_cast<const char*>(wav.getData()), wav.getSize());
    std::ofstream(base / "Surround1" / "OrganInstallationPackages" / "900521" / "Principal" / "036.wav",
                  std::ios::binary)
        << tone;
    std::ofstream(base / "Surround2" / "OrganInstallationPackages" / "900522" / "Flute" / "036.wav", std::ios::binary)
        << tone;

    const fs::path odf = base / "Demo_ODF" / "OrganDefinitions" / "Demo.Organ_Hauptwerk_xml";
    std::ofstream(odf) <<
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Beside</Identification_Name>"
        "<Identification_UniqueOrganID>522</Identification_UniqueOrganID></_General></ObjectList>"
        "<ObjectList ObjectType=\"RequiredInstallationPackage\">"
        "<RequiredInstallationPackage><InstallationPackageID>900521</InstallationPackageID><Name>Core</Name>"
        "</RequiredInstallationPackage>"
        "<RequiredInstallationPackage><InstallationPackageID>900522</InstallationPackageID><Name>Surround</Name>"
        "</RequiredInstallationPackage></ObjectList>"
        "<ObjectList ObjectType=\"Sample\">"
        "<Sample><SampleID>101</SampleID><InstallationPackageID>900521</InstallationPackageID>"
        "<SampleFilename>Principal\\036.wav</SampleFilename></Sample>"
        "<Sample><SampleID>102</SampleID><InstallationPackageID>900522</InstallationPackageID>"
        "<SampleFilename>Flute\\036.wav</SampleFilename></Sample></ObjectList>"
        "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>Principal</Name></Rank>"
        "<Rank><RankID>202</RankID><Name>Flute</Name></Rank></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\"><Pipe_SoundEngine01><PipeID>301</PipeID><RankID>201</RankID>"
        "<NormalMIDINoteNumber>36</NormalMIDINoteNumber></Pipe_SoundEngine01>"
        "<Pipe_SoundEngine01><PipeID>302</PipeID><RankID>202</RankID>"
        "<NormalMIDINoteNumber>36</NormalMIDINoteNumber></Pipe_SoundEngine01></ObjectList>"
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

    const juce::File odfFile(juce::String(odf.string()));
    int asked = 0;
    std::string askedFor, startedIn;
    struct Load {
      int missing = 0, voices = 0;
      bool warned = false;
    };
    auto load = [&](std::function<std::string()> answer) {
      mp::MasterpieceProcessor proc;
      proc.packageAsker = [&, answer](const std::string& package, const std::string&, const std::string& start) {
        ++asked;
        askedFor = package;
        startedIn = start;
        return answer ? answer() : std::string();
      };
      proc.prepareToPlay(48000.0, 256);
      const auto r = proc.loadOrgan(odfFile, 0, false);
      proc.settingsFileFor(odfFile).deleteFile();
      Load out;
      MP_CHECK(r.ok, "the organ loads");
      out.missing = r.samples.missing;
      for (const auto& w : r.diagnostics.warnings)
        out.warned = out.warned || w.find("900521") != std::string::npos || w.find("900522") != std::string::npos;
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
      out.voices = proc.voiceStats().activeVoices;
      return out;
    };

    auto first = load(nullptr);
    MP_CHECK(asked == 0, "both packages found beside the organ, nothing asked: asked for " + askedFor);
    MP_CHECK(first.missing == 0 && !first.warned, "no sample missing and no package reported: " +
                                                      std::to_string(first.missing) + " missing");
    MP_CHECK(first.voices == 2, "and both pipes sound: " + std::to_string(first.voices) + " voices");
    std::stringstream kept;
    kept << std::ifstream(base / "Demo_ODF" / "package-folders.txt").rdbuf();
    MP_CHECK(kept.str().find("Surround1") != std::string::npos && kept.str().find("Surround2") != std::string::npos,
             "where they were found is kept: " + kept.str());

    // Further than the search goes: asked, and the package's own folder picked.
    const fs::path far = base / "Store" / "a" / "b" / "Surround2";
    fs::create_directories(far.parent_path());
    fs::rename(base / "Surround2", far);
    fs::remove(base / "Demo_ODF" / "package-folders.txt");
    const fs::path ownFolder = far / "OrganInstallationPackages" / "900522";
    auto picked = load([&] { return ownFolder.string(); });
    MP_CHECK(asked == 1 && askedFor == "900522", "asked once, for the package that is far: " + askedFor);
    MP_CHECK(fs::equivalent(mp::pathOf(startedIn), base, ec), "the chooser opens where the organ is kept: " + startedIn);
    MP_CHECK(picked.missing == 0 && picked.voices == 2, "the package's own folder picked plays: " +
                                                            std::to_string(picked.missing) + " missing");
    auto again = load(nullptr);
    MP_CHECK(asked == 1 && again.missing == 0, "and kept: not asked again");
    fs::remove_all(base, ec);
  }
};
static PackagesBesideOrganTest g_packagesBesideOrgan;

// A package on disk whose folders are spelled in another case than the
// definition's (#591, Burton Berlin on Linux: "pipes/GO/04-Rea" on disk,
// "pipes/go/04-rea" in the definition). Its samples play, so it is there: it
// is found with nothing asked, and where it was found is kept.
class PackageFolderAnyCaseTest final : public mp::test::Test {
public:
  PackageFolderAnyCaseTest() : Test("functional.archive.package-folder-any-case", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    const fs::path base = fs::temp_directory_path() / "mp-package-any-case";
    std::error_code ec;
    fs::remove_all(base, ec);

    juce::MemoryBlock wav;
    {
      juce::WavAudioFormat fmt;
      auto* os = new juce::MemoryOutputStream(wav, false);
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os, 48000.0, 1, 16, {}, 0));
      juce::AudioBuffer<float> tone(1, 4800);
      for (int i = 0; i < 4800; ++i)
        tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 65.41 * i / 48000.0)));
      w->writeFromAudioSampleBuffer(tone, 0, 4800);
    }
    const std::string tone(static_cast<const char*>(wav.getData()), wav.getSize());
    // The package's sample, spelled on disk in another case than the
    // definition's "pipes\go\036-c.wav".
    auto putPackage = [&](const fs::path& top) {
      const fs::path pipes = top / "OrganInstallationPackages" / "900532" / "Pipes" / "GO";
      fs::create_directories(pipes);
      std::ofstream(pipes / "036-C.wav", std::ios::binary) << tone;
    };

    const std::string definition =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>AnyCase</Identification_Name>"
        "<Identification_UniqueOrganID>532</Identification_UniqueOrganID></_General></ObjectList>"
        "<ObjectList ObjectType=\"RequiredInstallationPackage\">"
        "<RequiredInstallationPackage><InstallationPackageID>900532</InstallationPackageID><Name>Volume 2</Name>"
        "</RequiredInstallationPackage></ObjectList>"
        "<ObjectList ObjectType=\"Sample\">"
        "<Sample><SampleID>101</SampleID><InstallationPackageID>900532</InstallationPackageID>"
        "<SampleFilename>pipes\\go\\036-c.wav</SampleFilename></Sample></ObjectList>"
        "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>Principal</Name></Rank></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\"><Pipe_SoundEngine01><PipeID>301</PipeID><RankID>201</RankID>"
        "<NormalMIDINoteNumber>36</NormalMIDINoteNumber></Pipe_SoundEngine01></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\"><Pipe_SoundEngine01_Layer><LayerID>401</LayerID>"
        "<PipeID>301</PipeID></Pipe_SoundEngine01_Layer></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\"><Pipe_SoundEngine01_AttackSample>"
        "<UniqueID>501</UniqueID><LayerID>401</LayerID><SampleID>101</SampleID>"
        "</Pipe_SoundEngine01_AttackSample></ObjectList></Hauptwerk>";

    struct Load {
      int asked = 0, missing = -1;
    };
    auto load = [&](const fs::path& odf) {
      Load out;
      mp::MasterpieceProcessor proc;
      proc.packageAsker = [&out](const std::string&, const std::string&, const std::string&) {
        ++out.asked;
        return std::string();
      };
      proc.prepareToPlay(48000.0, 256);
      const juce::File odfFile(juce::String(odf.string()));
      const auto r = proc.loadOrgan(odfFile, 0, false);
      proc.settingsFileFor(odfFile).deleteFile();
      MP_CHECK(r.ok, "the organ loads");
      out.missing = r.samples.missing;
      return out;
    };

    // Every package unpacked into the organ's own OrganInstallationPackages,
    // as the reporter keeps them.
    {
      const fs::path top = base / "Together";
      fs::create_directories(top / "OrganDefinitions");
      putPackage(top);
      const fs::path odf = top / "OrganDefinitions" / "Demo.Organ_Hauptwerk_xml";
      std::ofstream(odf) << definition;
      const auto l = load(odf);
      MP_CHECK(l.missing == 0, "its sample is read: " + std::to_string(l.missing) + " missing");
      MP_CHECK(l.asked == 0, "the package beside the others is not asked for: asked " + std::to_string(l.asked));
    }

    // The package in a folder of its own beside the organ's. The organ
    // above is remembered as a library, and goes, so its package is not the
    // one found here.
    fs::remove_all(base / "Together", ec);
    {
      const fs::path top = base / "Demo_ODF";
      fs::create_directories(top / "OrganDefinitions");
      fs::create_directories(top / "OrganInstallationPackages");
      putPackage(base / "Volume2");
      const fs::path odf = top / "OrganDefinitions" / "Demo.Organ_Hauptwerk_xml";
      std::ofstream(odf) << definition;
      const auto l = load(odf);
      MP_CHECK(l.missing == 0 && l.asked == 0,
               "a package beside the organ is found with nothing asked: asked " + std::to_string(l.asked) + ", " +
                   std::to_string(l.missing) + " missing");
      std::stringstream kept;
      kept << std::ifstream(top / "package-folders.txt").rdbuf();
      MP_CHECK(kept.str().find("Volume2") != std::string::npos, "and where it was found is kept: " + kept.str());
    }
    fs::remove_all(base, ec);
  }
};
static PackageFolderAnyCaseTest g_packageFolderAnyCase;


// A chord played through a melody coupler couples its top note only (#355).
// Its keys arrive a few milliseconds apart and each in turn was the top: the
// coupler played them one after the other, an arpeggio, and again on release.
// The top is taken once the keys have been still for kExtremeSettleMs.
class MelodyCouplerChordTest final : public mp::test::Test {
public:
  MelodyCouplerChordTest() : Test("functional.control.melody-coupler-chord", Category::Functional) {}
  void run() override {
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                .getChildFile("mp-melody-chord");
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
    std::string pipes, layers, attacks;
    int id = 300;
    for (int rank : {201, 202})
      for (int note : {60, 64, 67}) {
        ++id;
        pipes += "<Pipe_SoundEngine01><PipeID>" + std::to_string(id) + "</PipeID><RankID>" + std::to_string(rank) +
                 "</RankID><NormalMIDINoteNumber>" + std::to_string(note) + "</NormalMIDINoteNumber></Pipe_SoundEngine01>";
        layers += "<Pipe_SoundEngine01_Layer><LayerID>" + std::to_string(id + 100) + "</LayerID><PipeID>" +
                  std::to_string(id) + "</PipeID></Pipe_SoundEngine01_Layer>";
        attacks += "<Pipe_SoundEngine01_AttackSample><UniqueID>" + std::to_string(id + 200) + "</UniqueID><LayerID>" +
                   std::to_string(id + 100) + "</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>";
      }
    auto action = [](int dest, int type, int condition) {
      return "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision>"
             "<DestDivisionID>" + std::to_string(dest) + "</DestDivisionID><ActionTypeCode>" + std::to_string(type) +
             "</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey>"
             "<NumberOfKeys>61</NumberOfKeys>" +
             (condition ? "<ConditionSwitchID>" + std::to_string(condition) + "</ConditionSwitchID>" : std::string()) +
             "</KeyAction>";
    };
    auto stopRank = [](int stop, int rank) {
      return "<StopRank><StopID>" + std::to_string(stop) + "</StopID><RankID>" + std::to_string(rank) +
             "</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
             "<NumberOfMappedDivisionInputNodes>61</NumberOfMappedDivisionInputNodes></StopRank>";
    };
    const auto odf = defs.getChildFile("melody.Organ_Hauptwerk_xml");
    odf.replaceWithText(juce::String(
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Melody coupler</Identification_Name>"
        "<Identification_UniqueOrganID>355</Identification_UniqueOrganID></_General></ObjectList>"
        "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
        "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
        "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
        "<SampleFilename>tone.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
        "<Pitch_ExactSamplePitch>130.81</Pitch_ExactSamplePitch></Sample></ObjectList>"
        "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>Great</Name></Rank>"
        "<Rank><RankID>202</RankID><Name>Swell</Name></Rank></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\">" + pipes +
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">" + layers +
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">" + attacks +
        "</ObjectList><ObjectList ObjectType=\"Keyboard\">"
        "<Keyboard><KeyboardID>701</KeyboardID><Name>Great</Name><DefaultInputOutputKeyboardAsgnCode>2</DefaultInputOutputKeyboardAsgnCode>"
        "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>"
        "</ObjectList><ObjectList ObjectType=\"Division\"><Division><DivisionID>801</DivisionID><Name>Great</Name></Division>"
        "<Division><DivisionID>802</DivisionID><Name>Swell</Name></Division></ObjectList>"
        "<ObjectList ObjectType=\"KeyAction\">" + action(801, 1, 0) + action(802, 3, 1103) +
        "</ObjectList><ObjectList ObjectType=\"Stop\">"
        "<Stop><StopID>901</StopID><Name>Great</Name><DivisionID>801</DivisionID><ControllingSwitchID>1101</ControllingSwitchID></Stop>"
        "<Stop><StopID>902</StopID><Name>Swell</Name><DivisionID>802</DivisionID><ControllingSwitchID>1102</ControllingSwitchID></Stop>"
        "</ObjectList><ObjectList ObjectType=\"StopRank\">" + stopRank(901, 201) + stopRank(902, 202) +
        "</ObjectList><ObjectList ObjectType=\"Switch\">"
        "<Switch><SwitchID>1101</SwitchID><Name>Great</Name><Latching>Y</Latching></Switch>"
        "<Switch><SwitchID>1102</SwitchID><Name>Swell</Name><Latching>Y</Latching></Switch>"
        "<Switch><SwitchID>1103</SwitchID><Name>Melody SW. to GT.</Name><Latching>Y</Latching></Switch>"
        "</ObjectList></Hauptwerk>"));

    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    proc.setRateAndBufferSizeDetails(48000.0, 256);
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
    proc.clearChannelAssignments();
    proc.setKeyboardForChannel(1, 701);
    proc.setStopEngaged(901, true);
    proc.setStopEngaged(902, true);
    proc.setSwitchEngaged(1103, true);
    juce::AudioBuffer<float> buf(2, 256);
    auto block = [&](juce::MidiBuffer m) {
      buf.clear();
      proc.processBlock(buf, m);
    };
    auto voices = [&] { return proc.voiceStats().activeVoices; };
    block({});

    // C, E and G, two milliseconds apart.
    juce::MidiBuffer chord;
    chord.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
    chord.addEvent(juce::MidiMessage::noteOn(1, 64, 0.8f), 96);
    chord.addEvent(juce::MidiMessage::noteOn(1, 67, 0.8f), 192);
    block(chord);
    MP_CHECK(voices() == 3, "the chord sounds its three keys, and the coupler nothing yet: " + std::to_string(voices()));
    for (int i = 0; i < 10; ++i) block({});  // past the settling
    MP_CHECK(voices() == 4, "settled, the coupler takes the top note only: " + std::to_string(voices()));

    // Let go together: nothing new speaks on the way up.
    juce::MidiBuffer up;
    up.addEvent(juce::MidiMessage::noteOff(1, 67), 0);
    up.addEvent(juce::MidiMessage::noteOff(1, 64), 96);
    up.addEvent(juce::MidiMessage::noteOff(1, 60), 192);
    block(up);
    MP_CHECK(voices() <= 4, "letting go starts no coupled note on the way up: " + std::to_string(voices()));
    int most = voices();
    for (int i = 0; i < 10; ++i) {
      block({});
      most = std::max(most, voices());
    }
    MP_CHECK(most <= 4, "nor once it has settled: " + std::to_string(most));
    for (int i = 0; i < 400; ++i) block({});
    MP_CHECK(voices() == 0, "released, everything ends: " + std::to_string(voices()));

    // A melody played over a held note moves the coupler with it.
    juce::MidiBuffer low;
    low.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
    block(low);
    for (int i = 0; i < 10; ++i) block({});
    MP_CHECK(voices() == 2, "one key held: it is the top, and couples: " + std::to_string(voices()));
    juce::MidiBuffer high;
    high.addEvent(juce::MidiMessage::noteOn(1, 67, 0.8f), 0);
    block(high);
    for (int i = 0; i < 10; ++i) block({});
    for (int i = 0; i < 400; ++i) block({});  // the low key's coupled pipe has faded
    MP_CHECK(voices() == 3, "a higher key takes the coupler over: " + std::to_string(voices()));

    settings.deleteFile();
    root.deleteRecursively();
  }
};
static MelodyCouplerChordTest g_melodyCouplerChord;

// Which releases read from a file's marker hold nothing to play (#218). Only
// a file whose loop runs to its last frame and that has no marker: 0.7.6 also
// counted a file with no loop at all, which is what a separate release
// recording is, and left out 3847 of Friesach's releases.
class ReleaseHoldsNothingTest final : public mp::test::Test {
public:
  ReleaseHoldsNothingTest() : Test("functional.voice.release-holds-nothing", Category::Functional) {}
  void run() override {
    mp::SampleBuffer recorded;
    recorded.numFrames = 48000;
    MP_CHECK(!recorded.releaseHoldsNothing(), "a release recording with no loop holds all of itself");

    mp::SampleBuffer attack;
    attack.numFrames = 48000;
    attack.loopStart = 24000;
    attack.loopEnd = 48000;
    MP_CHECK(attack.releaseHoldsNothing(),
             "an attack file whose loop runs to its end, without a marker, holds no release");

    mp::SampleBuffer tail = attack;
    tail.numFrames = 72000;
    MP_CHECK(!tail.releaseHoldsNothing(), "a file with audio after its loop holds that as its release");

    mp::SampleBuffer marked = attack;
    marked.releaseCue = 30000;
    MP_CHECK(!marked.releaseHoldsNothing(), "a file with a release marker holds its release");
  }
};
static ReleaseHoldsNothingTest g_releaseHoldsNothing;

// A swell written into a sequencer's part as note velocities (#199): every
// note on the channel sets it, its note-off leaves it, and a mapping for one
// note still beats the one for every note.
class AnyNoteVelocityTest final : public mp::test::Test {
public:
  AnyNoteVelocityTest() : Test("functional.midi.any-note-velocity", Category::Functional) {}
  void run() override {
    mp::MidiMap map;
    mp::MidiBinding swell;
    swell.source.kind = mp::MidiSourceKind::Note;
    swell.source.channel = 16;
    swell.source.number = mp::kAnyNote;
    swell.targetKind = mp::MidiTargetKind::ContinuousControl;
    swell.targetId = 998;
    map.bind(swell);
    auto note = [](int n) {
      mp::MidiSource s;
      s.kind = mp::MidiSourceKind::Note;
      s.channel = 16;
      s.number = n;
      return s;
    };
    auto a = map.actionFor(note(60), 40);
    MP_CHECK(a.kind == mp::MidiTargetKind::ContinuousControl && a.targetId == 998 && a.value == 40,
             "any note sets the control from its velocity");
    MP_CHECK(map.actionFor(note(72), 100).value == 100, "and so does another note");
    MP_CHECK(!map.actionFor(note(72), 0).valid(), "a note-off leaves the control where it is");
    mp::MidiSource other = note(60);
    other.channel = 1;
    MP_CHECK(!map.actionFor(other, 80).valid(), "a note on another channel plays");

    mp::MidiBinding one = swell;
    one.source.number = 36;
    one.targetId = 997;
    map.bind(one);
    MP_CHECK(map.actionFor(note(36), 90).targetId == 997, "a mapping for one note beats any note");
    MP_CHECK(map.actionFor(note(37), 90).targetId == 998, "the rest still go to any note");

    mp::MidiMap reread;
    MP_CHECK(reread.fromText(map.toText()) && reread.actionFor(note(50), 70).targetId == 998,
             "any note is saved and read back");
  }
};
static AnyNoteVelocityTest g_anyNoteVelocity;

// A range of programs moves a shoe or a crescendo (#925), one program a step:
// the first program closes it, the last opens it fully, a program outside the
// range leaves it alone, and a piston on one program beats the range.
class ProgramChangeRangeTest final : public mp::test::Test {
public:
  ProgramChangeRangeTest() : Test("functional.midi.program-change-range", Category::Functional) {}
  void run() override {
    mp::MidiMap map;
    mp::MidiBinding crescendo;
    crescendo.source.kind = mp::MidiSourceKind::ProgramChange;
    crescendo.source.channel = 5;
    crescendo.source.number = mp::kProgramRange;
    crescendo.targetKind = mp::MidiTargetKind::ContinuousControl;
    crescendo.targetId = 998;
    crescendo.lowValue = 20;   // program 21
    crescendo.highValue = 52;  // program 53
    map.bind(crescendo);
    auto program = [](int n) {
      mp::MidiSource s;
      s.kind = mp::MidiSourceKind::ProgramChange;
      s.channel = 5;
      s.number = n;
      return s;
    };
    auto a = map.actionFor(program(20), 127);
    MP_CHECK(a.kind == mp::MidiTargetKind::ContinuousControl && a.targetId == 998 && a.value == 0,
             "the first program of the range closes it");
    MP_CHECK(map.actionFor(program(52), 127).value == 127, "the last opens it fully");
    MP_CHECK(map.actionFor(program(36), 127).value == 63, "one half way along is half open");
    MP_CHECK(!map.actionFor(program(19), 127).valid() && !map.actionFor(program(53), 127).valid(),
             "a program outside the range leaves it where it is");
    mp::MidiSource other = program(30);
    other.channel = 6;
    MP_CHECK(!map.actionFor(other, 127).valid(), "a program on another channel does nothing to it");

    mp::MidiBinding piston;
    piston.source = program(30);
    piston.targetKind = mp::MidiTargetKind::Switch;
    piston.targetId = 77;
    map.bind(piston);
    MP_CHECK(map.actionFor(program(30), 127).targetId == 77, "a piston on one program beats the range");
    MP_CHECK(map.actionFor(program(31), 127).targetId == 998, "the rest of the range still moves it");

    // A swell on the programs above, on the same channel.
    mp::MidiBinding swell = crescendo;
    swell.targetId = 997;
    swell.lowValue = 60;
    swell.highValue = 67;
    map.bind(swell);
    const mp::MidiSource high = program(67);
    const auto b = map.actionFor(high, 127);
    MP_CHECK(b.valid() && b.value < 0 && b.alsoDrives != nullptr && b.alsoDrives->size() == 1 &&
                 mp::MidiMap::controlValue(b.alsoDrives->front(), high, 127) == 127,
             "a program in the swell's range opens the swell and leaves the crescendo");
    MP_CHECK(mp::MidiMap::controlValue(b.alsoDrives->front(), program(36), 127) < 0,
             "a program in the crescendo's range leaves the swell");

    // What a program does to one control: the first binding on the message,
    // or one it also drives. -1 when it leaves the control where it is.
    auto valueOf = [&](const mp::MidiMap& m, int n, mp::Id target) {
      const auto act = m.actionFor(program(n), 127);
      if (act.valid() && act.targetId == target) return act.value;
      if (act.alsoDrives != nullptr)
        for (const auto& more : *act.alsoDrives)
          if (more.targetId == target) return mp::MidiMap::controlValue(more, program(n), 127);
      return -1;
    };
    mp::MidiMap reread;
    MP_CHECK(reread.fromText(map.toText()) && valueOf(reread, 52, 998) == 127 && valueOf(reread, 53, 998) < 0 &&
                 valueOf(reread, 60, 997) == 0 && valueOf(reread, 60, 998) < 0,
             "the ranges are saved and read back");
  }
};
static ProgramChangeRangeTest g_programChangeRange;

// Keys held while a manual button switches their keyboard sound on the new
// manual, and let go of there they stop (#206): the struck-again notes were
// filed under the button's channel, so their release and the next switch
// both missed them.
class ManualSwitchReleaseTest final : public mp::test::Test {
public:
  ManualSwitchReleaseTest() : Test("functional.midi.manual-switch-release", Category::Functional) {}
  void run() override {
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("mp-switch-release");
    dir.deleteRecursively();
    dir.getChildFile("pipes").createDirectory();
    // One looped sine per key, held as long as the key is.
    juce::WavAudioFormat wav;
    for (int key = 36; key <= 38; ++key) {
      juce::StringPairArray meta;
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", "4800");
      meta.set("Loop0End", "9599");
      const auto file = dir.getChildFile("pipes").getChildFile(juce::String(key) + ".wav");
      std::unique_ptr<juce::FileOutputStream> os(file.createOutputStream());
      std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
      juce::AudioBuffer<float> tone(1, 9600);
      for (int i = 0; i < 9600; ++i) tone.setSample(0, i, 0.3f * std::sin(2.0 * 3.141592653589793 * 480.0 * i / 48000.0));
      w->writeFromAudioSampleBuffer(tone, 0, 9600);
    }
    juce::String organ = "[Organ]\nChurchName=Switch\nHasPedals=N\nNumberOfManuals=2\nNumberOfWindchestGroups=1\n"
                         "[WindchestGroup001]\nName=Main\n";
    for (int m = 1; m <= 2; ++m) {
      organ << "[Manual00" << m << "]\nName=Manual " << m
            << "\nNumberOfLogicalKeys=3\nNumberOfAccessibleKeys=3\nFirstAccessibleKeyMIDINoteNumber=36\n"
               "NumberOfStops=1\nStop001=" << m << "\n";
      organ << "[Stop00" << m << "]\nName=Sine " << m
            << "\nNumberOfLogicalPipes=3\nNumberOfAccessiblePipes=3\nFirstAccessiblePipeLogicalKeyNumber=1\n"
               "WindchestGroup=1\nPipe001=pipes/36.wav\nPipe002=pipes/37.wav\nPipe003=pipes/38.wav\n";
    }
    const auto odf = dir.getChildFile("switch.organ");
    odf.replaceWithText(organ);

    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the two-manual organ loads");
    proc.engageAllStops();
    const auto& kbs = proc.organModel().keyboards;
    std::vector<mp::Id> ids;
    for (const auto& [id, kb] : kbs) ids.push_back(id);
    std::sort(ids.begin(), ids.end());
    MP_CHECK(ids.size() == 2, "two keyboards");
    if (ids.size() != 2) return;
    proc.clearChannelAssignments();
    proc.setKeyboardForChannel(1, ids[0]);
    proc.setKeyboardForChannel(2, ids[1]);
    for (int target = 0; target < 2; ++target) {
      mp::MidiBinding b;
      b.source.kind = mp::MidiSourceKind::Note;
      b.source.channel = 16;
      b.source.number = 60 + target;
      b.targetKind = mp::MidiTargetKind::RouteKeyboard;
      b.targetId = mp::routeKeyboardTarget(ids[static_cast<size_t>(1 - target)], 1);
      proc.midiMap().bind(b);
    }

    juce::AudioBuffer<float> buf(2, 256);
    auto block = [&](std::initializer_list<juce::MidiMessage> msgs) {
      juce::MidiBuffer midi;
      for (const auto& m : msgs) midi.addEvent(m, 0);
      proc.processBlock(buf, midi);
      return buf.getRMSLevel(0, 0, 256);
    };
    auto quietAfter = [&](double seconds) {
      float last = 0.0f;
      for (int i = 0; i < static_cast<int>(seconds * 48000 / 256); ++i) last = block({});
      return last;
    };

    // Held on manual 1, switched to manual 2, let go there.
    block({juce::MidiMessage::noteOn(1, 36, 0.8f), juce::MidiMessage::noteOn(1, 38, 0.8f)});
    for (int i = 0; i < 20; ++i) block({});
    block({juce::MidiMessage::noteOn(16, 60, 0.8f)});
    block({juce::MidiMessage::noteOff(16, 60)});
    MP_CHECK(proc.keyboardForChannel(1) == ids[1], "the button moved channel 1 to manual 2");
    MP_CHECK(block({}) > 0.01f, "the held keys sound on manual 2");
    block({juce::MidiMessage::noteOff(1, 36), juce::MidiMessage::noteOff(1, 38)});
    MP_CHECK(quietAfter(1.0) < 1e-4f, "let go on manual 2, they stop");

    // Held, switched to manual 2 and back to manual 1, then let go.
    block({juce::MidiMessage::noteOn(16, 61, 0.8f)});
    block({juce::MidiMessage::noteOff(16, 61)});
    MP_CHECK(proc.keyboardForChannel(1) == ids[0], "the other button moved it back");
    block({juce::MidiMessage::noteOn(1, 37, 0.8f)});
    block({juce::MidiMessage::noteOn(16, 60, 0.8f)});
    block({juce::MidiMessage::noteOff(16, 60)});
    block({juce::MidiMessage::noteOn(16, 61, 0.8f)});
    block({juce::MidiMessage::noteOff(16, 61)});
    MP_CHECK(block({}) > 0.01f, "the held key sounds after switching away and back");
    block({juce::MidiMessage::noteOff(1, 37)});
    MP_CHECK(quietAfter(1.0) < 1e-4f, "and stops when let go");

    // A swell set from the velocity of any note on the channel the manual
    // plays from, as a sequencer writes it (#220): the notes still sound.
    mp::MidiBinding swell;
    swell.source.kind = mp::MidiSourceKind::Note;
    swell.source.channel = 1;
    swell.source.number = mp::kAnyNote;
    swell.targetKind = mp::MidiTargetKind::ContinuousControl;
    swell.targetId = 998;
    proc.midiMap().bind(swell);
    block({juce::MidiMessage::noteOn(1, 36, 0.8f)});
    MP_CHECK(block({}) > 0.01f, "a note that also sets the swell sounds");
    block({juce::MidiMessage::noteOff(1, 36)});
    MP_CHECK(quietAfter(1.0) < 1e-4f, "and stops when let go");

    settings.deleteFile();
    dir.deleteRecursively();
  }
};
static ManualSwitchReleaseTest g_manualSwitchRelease;

// The device stopping, as it does to change its buffer size (#267): the engine
// comes to rest, silent, with nothing left half way through, and plays again
// once prepared at the new size.
class ReleaseResourcesTest final : public mp::test::Test {
public:
  ReleaseResourcesTest() : Test("functional.audio.release-resources", Category::Functional) {}
  void run() override {
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-release-resources");
    dir.deleteRecursively();
    dir.getChildFile("pipes").createDirectory();
    juce::WavAudioFormat wav;
    for (int key = 36; key <= 38; ++key) {
      juce::StringPairArray meta;
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", "4800");
      meta.set("Loop0End", "9599");
      const auto file = dir.getChildFile("pipes").getChildFile(juce::String(key) + ".wav");
      std::unique_ptr<juce::FileOutputStream> os(file.createOutputStream());
      std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
      juce::AudioBuffer<float> tone(1, 9600);
      for (int i = 0; i < 9600; ++i) tone.setSample(0, i, 0.3f * std::sin(2.0 * 3.141592653589793 * 480.0 * i / 48000.0));
      w->writeFromAudioSampleBuffer(tone, 0, 9600);
    }
    juce::String organ = "[Organ]\nChurchName=Release\nHasPedals=N\nNumberOfManuals=2\nNumberOfWindchestGroups=1\n"
                         "[WindchestGroup001]\nName=Main\n";
    for (int m = 1; m <= 2; ++m) {
      organ << "[Manual00" << m << "]\nName=Manual " << m
            << "\nNumberOfLogicalKeys=3\nNumberOfAccessibleKeys=3\nFirstAccessibleKeyMIDINoteNumber=36\n"
               "NumberOfStops=1\nStop001=" << m << "\n";
      organ << "[Stop00" << m << "]\nName=Sine " << m
            << "\nNumberOfLogicalPipes=3\nNumberOfAccessiblePipes=3\nFirstAccessiblePipeLogicalKeyNumber=1\n"
               "WindchestGroup=1\nPipe001=pipes/36.wav\nPipe002=pipes/37.wav\nPipe003=pipes/38.wav\n";
    }
    const auto odf = dir.getChildFile("release.organ");
    odf.replaceWithText(organ);

    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 480);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
    proc.engageAllStops();
    std::vector<mp::Id> ids;
    for (const auto& [id, kb] : proc.organModel().keyboards) ids.push_back(id);
    std::sort(ids.begin(), ids.end());
    MP_CHECK(!ids.empty(), "it has keyboards");
    if (ids.empty()) return;
    proc.clearChannelAssignments();
    proc.setKeyboardForChannel(1, ids[0]);
    auto play = [&](int size, bool strike) {
      juce::AudioBuffer<float> buf(2, size);
      juce::MidiBuffer midi;
      if (strike) midi.addEvent(juce::MidiMessage::noteOn(1, 36, 0.8f), 0);
      float peak = 0.0f;
      for (int i = 0; i < 20; ++i) {
        proc.processBlock(buf, midi);
        midi.clear();
        peak = std::max(peak, buf.getRMSLevel(0, 0, size));
      }
      return peak;
    };
    MP_CHECK(play(480, true) > 0.01f, "a held key sounds");
    proc.releaseResources();
    proc.prepareToPlay(48000.0, 1024);
    MP_CHECK(play(1024, false) < 1e-6f, "after the device stopped nothing is left sounding");
    MP_CHECK(play(1024, true) > 0.01f, "and prepared at the new size the organ plays again");
    proc.releaseResources();
    proc.releaseResources();
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(play(256, true) > 0.01f, "stopping twice in a row is harmless");
    proc.releaseResources();
    proc.settingsFileFor(odf).deleteFile();
    dir.deleteRecursively();
  }
};
static ReleaseResourcesTest g_releaseResources;

// Universal Master Volume (F0 7F dev 04 01 lsb msb F7), as a SubZero
// ControlPad's volume knob sends it (#138): it sets the master fader.
class MasterVolumeSysExTest final : public mp::test::Test {
public:
  MasterVolumeSysExTest() : Test("functional.midi.master-volume", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    const bool had = settings.existsAsFile();
    const juce::String kept = had ? settings.loadFileAsString() : juce::String();
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
    auto gain = [&] { return proc.apvts().getRawParameterValue("masterGain")->load(); };
    auto send = [&](uint8_t lsb, uint8_t msb) {
      const uint8_t m[] = {0xF0, 0x7F, 0x7F, 0x04, 0x01, lsb, msb, 0xF7};
      juce::MidiBuffer midi;
      midi.addEvent(juce::MidiMessage(m, static_cast<int>(sizeof m)), 0);
      juce::AudioBuffer<float> buf(2, 256);
      proc.processBlock(buf, midi);
    };
    send(0x7F, 0x7F);
    MP_CHECK(std::abs(gain() - 1.0f) < 0.01f, "full scale is 0 dB");
    send(0x00, 0x60);
    MP_CHECK(std::abs(juce::Decibels::gainToDecibels(gain()) - (-9.8f)) < 0.2f,
             "0x60 of 0x7F is about -9.8 dB");
    send(0x00, 0x00);
    MP_CHECK(gain() == 0.0f, "zero is silence");
    if (had) settings.replaceWithText(kept);
    else settings.deleteFile();
  }
};
static MasterVolumeSysExTest g_masterVolumeSysEx;

// An organ loaded for the first time starts at the volume in force, never
// above 0 dB (#1342): a player at -40 dB for safety stays there. An organ
// with a volume of its own keeps it.
class NewOrganVolumeTest final : public mp::test::Test {
public:
  NewOrganVolumeTest() : Test("functional.settings.new-organ-volume", Category::Functional) {}
  void run() override {
    const juce::File before = mp::dataFolder();
    const auto data = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-new-organ-volume");
    data.deleteRecursively();
    data.createDirectory();
    mp::setDataFolder(data);
    {
      const juce::String dir(MP_TEST_FIXTURES_DIR);
      const juce::File a(dir + "/minimal.Organ_Hauptwerk_xml"), b(dir + "/m22.tuning.Organ_Hauptwerk_xml"),
          c(dir + "/m24.expression.Organ_Hauptwerk_xml");
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      auto* param = proc.apvts().getParameter("masterGain");
      auto gain = [&] { return proc.apvts().getRawParameterValue("masterGain")->load(); };
      auto set = [&](float g) { param->setValueNotifyingHost(param->convertTo0to1(g)); };
      const float quiet = juce::Decibels::decibelsToGain(-40.0f);
      MP_CHECK(proc.loadOrgan(a, 0, true).ok, "the first organ loads");
      set(quiet);
      MP_CHECK(proc.loadOrgan(b, 0, true).ok, "a second organ, never loaded before");
      MP_CHECK(std::abs(gain() - quiet) < 1e-4f, "starts at -40 dB, the volume in force");
      set(param->convertFrom0to1(1.0f));
      MP_CHECK(gain() > 1.0f, "the fader goes above 0 dB");
      MP_CHECK(proc.loadOrgan(c, 0, true).ok, "a third new organ");
      MP_CHECK(std::abs(gain() - 1.0f) < 1e-4f, "starts at 0 dB, never above");
      set(0.5f);
      MP_CHECK(proc.saveMasterGain(), "the third organ keeps a volume of its own");
      set(quiet);
      MP_CHECK(proc.loadOrgan(c, 0, true).ok, "the third organ again");
      MP_CHECK(std::abs(gain() - 0.5f) < 1e-3f, "at its own volume");
      // Settings saved for every organ carry no volume (#1526), and a gain
      // line an older version left in that file is not applied.
      set(1.0f);
      MP_CHECK(proc.saveGlobalDefaults(), "the settings saved as everyone's default");
      const auto global = data.getChildFile("settings.mpglobal");
      MP_CHECK(global.existsAsFile() && !global.loadFileAsString().contains("\ngain "),
               "the default settings hold no master volume");
      global.replaceWithText(global.loadFileAsString() + "gain 1.0000\n");
      set(quiet);
      MP_CHECK(proc.loadOrgan(juce::File(dir + "/recorder-keyboards.Organ_Hauptwerk_xml"), 0, true).ok,
               "a fourth new organ, after the defaults were saved");
      MP_CHECK(std::abs(gain() - quiet) < 1e-4f, "still at -40 dB, the volume in force");
    }
    mp::setDataFolder(before);
    data.deleteRecursively();
  }
};
static NewOrganVolumeTest g_newOrganVolume;
// The diagnostic report names each keyboard's stops and what plays it, and
// marks a played keyboard with no stops of its own (#1535: a demo set's
// Positif, played from a console's manual, left that manual silent).
class KeyboardRoutingTest final : public mp::test::Test {
public:
  KeyboardRoutingTest() : Test("report.keyboard-routing", Category::Functional) {}
  void run() override {
    const juce::String dir(MP_TEST_FIXTURES_DIR);
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(juce::File(dir + "/minimal.Organ_Hauptwerk_xml"), 0, true).ok, "the minimal organ loads");
      const auto lines = proc.keyboardRouting();
      MP_CHECK(lines.size() == 1, "one keyboard");
      MP_CHECK(!lines.empty() && lines[0].find("Keyboard 701 \"Manual I\": 1 stop; played by ") == 0,
               "its stop counted: " + (lines.empty() ? std::string() : lines[0]));
      MP_CHECK(!lines.empty() && lines[0].find("couplers") == std::string::npos, "and not marked");
    }
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(juce::File(dir + "/recorder-keyboards.Organ_Hauptwerk_xml"), 0, true).ok,
               "the two-keyboard organ loads");
      auto lines = proc.keyboardRouting();
      MP_CHECK(lines.size() == 2, "two keyboards");
      MP_CHECK(lines.size() == 2 &&
                   lines[0] == "Keyboard 701 \"Manual I\": no stops of its own; played by channel 2 with no device; "
                               "it sounds only through couplers",
               "a keyboard with no stops, on its own channel, is marked: " + (lines.empty() ? std::string() : lines[0]));
      proc.setKeyboardForChannel(5, 702);
      lines = proc.keyboardRouting();
      MP_CHECK(lines.size() == 2 && lines[1].find("played by channel 5 of any device") != std::string::npos,
               "a channel set by the player is the one named: " + (lines.size() < 2 ? std::string() : lines[1]));
    }
  }
};
static KeyboardRoutingTest g_keyboardRouting;
// TEMPORARY PROBE (#137): move each Hill swell shoe and read the shutters.
class HillShoeProbe final : public mp::test::Test {
public:
  HillShoeProbe() : Test("probe.hill-shoes", Category::Functional) {}
  void run() override {
    const char* path = std::getenv("HILL_ODF");
    if (path == nullptr) return;
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    if (!proc.loadOrgan(juce::File(path), 0, true).ok) { std::printf("hill: load failed\n"); return; }
    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer none;
    auto show = [&](const char* what) {
      proc.processBlock(buf, none);
      std::printf("hill: %-28s 978=%3d 980=%3d 981=%3d 982=%3d 998=%3d | 984=%3d 988=%3d 997=%3d\n", what,
                  proc.continuousControlValue(978), proc.continuousControlValue(980), proc.continuousControlValue(981),
                  proc.continuousControlValue(982), proc.continuousControlValue(998), proc.continuousControlValue(984),
                  proc.continuousControlValue(988), proc.continuousControlValue(997));
    };
    show("at load");
    for (const auto& [id, sw] : proc.organModel().switches)
      if (id >= 19070 && id <= 19090)
        std::printf("hill: sw %lld '%s' default=%d engaged=%d\n", (long long)id, sw.name.c_str(),
                    sw.defaultEngaged, proc.switchEngaged(id));
    for (const mp::Id c : {1, 2, 3})
      std::printf("hill: user pedal %lld = %d\n", (long long)c, proc.continuousControlValue(c));
    std::printf("hill: strip moves %lld for 998, %lld for 997\n", (long long)proc.playerControlFor(998),
                (long long)proc.playerControlFor(997));
    for (const mp::Id shoe : {978, 980, 981, 982}) {
      proc.setControlValue(shoe, 10);
      show(("swell shoe " + std::to_string(shoe) + " to 10").c_str());
      proc.setControlValue(shoe, 120);
      show(("swell shoe " + std::to_string(shoe) + " to 120").c_str());
    }
  }
};
static HillShoeProbe g_hillShoeProbe;

// TEMPORARY PROBE (#192): every control's value after toggling each linkage
// condition switch and sweeping each drawn control, for a before/after diff.
class LinkageStateProbe final : public mp::test::Test {
public:
  LinkageStateProbe() : Test("probe.linkage-state", Category::Functional) {}
  void run() override {
    const char* path = std::getenv("PROBE_ODF");
    const char* out = std::getenv("PROBE_OUT");
    if (path == nullptr || out == nullptr) return;
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    if (!proc.loadOrgan(juce::File(path), 0, true).ok) { std::printf("probe: load failed\n"); return; }
    std::FILE* f = std::fopen(out, "w");
    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer none;
    const auto& m = proc.organModel();
    std::vector<mp::Id> ids;
    for (const auto& [id, c] : m.continuousControls) ids.push_back(id);
    std::sort(ids.begin(), ids.end());
    auto dump = [&](const std::string& step) {
      proc.processBlock(buf, none);
      proc.processBlock(buf, none);
      std::fprintf(f, "%s:", step.c_str());
      for (mp::Id id : ids) std::fprintf(f, " %lld=%d", (long long)id, proc.continuousControlValue(id));
      std::fprintf(f, "\n");
    };
    dump("load");
    std::set<mp::Id> conditions;
    for (const auto& l : m.controlLinkages) if (l.conditionSwitchId) conditions.insert(l.conditionSwitchId);
    for (mp::Id sw : conditions) {
      const bool was = proc.switchEngaged(sw);
      proc.setSwitchEngaged(sw, !was);
      dump("switch " + std::to_string(sw) + " " + (was ? "off" : "on"));
      proc.setSwitchEngaged(sw, was);
      dump("switch " + std::to_string(sw) + " back");
    }
    for (mp::Id id : ids) {
      const auto& c = m.continuousControls.at(id);
      if (c.imageSetInstanceId == 0) continue;
      const int start = proc.continuousControlValue(id);
      for (int v : {c.minValue, (c.minValue + c.maxValue) / 2, c.maxValue, start}) {
        proc.setControlValue(id, v);
        dump("control " + std::to_string(id) + " " + std::to_string(v));
      }
    }
    std::fclose(f);
    std::printf("probe: %zu controls, %zu condition switches\n", ids.size(), conditions.size());
  }
};
static LinkageStateProbe g_linkageStateProbe;

// The player's pistons -- stepper, generals, setter -- are the same on every
// organ, and a console can have several + and - buttons. An organ's own stop
// mappings stay with it.
class ConsolePistonsTest final : public mp::test::Test {
public:
  ConsolePistonsTest() : Test("functional.midi.console-everywhere", Category::Functional) {}
  void run() override {
    auto note = [](int n) {
      mp::MidiSource s;
      s.kind = mp::MidiSourceKind::Note;
      s.channel = 16;
      s.number = n;
      return s;
    };
    mp::MidiMap map;
    map.beginLearn(mp::MidiTargetKind::StepperNext, 0, false);
    map.learnFrom(note(36));
    map.beginLearn(mp::MidiTargetKind::StepperNext, 0, false);
    map.learnFrom(note(37));
    MP_CHECK(map.bindingsFor(mp::MidiTargetKind::StepperNext, 0).size() == 2,
             "two + buttons can both be learned");

    const juce::File a(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    const juce::File b(juce::String(MP_TEST_FIXTURES_DIR) + "/m22.tuning.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    std::vector<std::pair<juce::File, juce::String>> kept;
    for (const auto& f : {proc.midiMapFileFor(a), proc.midiMapFileFor(b), mp::MasterpieceProcessor::consoleMidiFile()})
      kept.push_back({f, f.existsAsFile() ? f.loadFileAsString() : juce::String("\\u0001absent")});
    for (auto& [f, text] : kept) f.deleteFile();

    MP_CHECK(proc.loadOrgan(a, 0, false).ok, "the first organ loads");
    mp::MidiBinding next;
    next.source = note(40);
    next.targetKind = mp::MidiTargetKind::StepperNext;
    proc.midiMap().bind(next);
    mp::MidiBinding stop;
    stop.source = note(41);
    stop.targetKind = mp::MidiTargetKind::Switch;
    stop.targetId = 12345;
    proc.midiMap().bind(stop);
    // The record button's lamp and a computer key for Play: the console's as
    // well, on every organ.
    mp::MidiSend lamp;
    lamp.kind = mp::MidiSourceKind::Note;
    lamp.channel = 16;
    lamp.number = 103;
    proc.midiMap().setSendsFor(mp::MidiTargetKind::RecorderRecord, 0, {lamp});
    mp::KeyShortcut key;
    key.key = "ctrl + P";
    proc.midiMap().setShortcutsFor(mp::MidiTargetKind::RecorderPlay, 0, {key});
    mp::MidiSend stopLamp = lamp;
    stopLamp.number = 41;
    proc.midiMap().setSendsFor(mp::MidiTargetKind::Switch, 12345, {stopLamp});
    auto consoleExtras = [&] {
      const auto sends = proc.midiMap().sendsFor(mp::MidiTargetKind::RecorderRecord, 0);
      const auto keys = proc.midiMap().shortcutsFor(mp::MidiTargetKind::RecorderPlay, 0);
      return sends.size() == 1 && sends[0].number == 103 && keys.size() == 1 && keys[0].key == "ctrl + P";
    };
    MP_CHECK(proc.saveMidiMap(), "saved");
    MP_CHECK(proc.loadOrgan(b, 0, false).ok, "another organ loads");
    MP_CHECK(proc.midiMap().actionFor(note(40), 127).kind == mp::MidiTargetKind::StepperNext,
             "the stepper button still works on the other organ");
    MP_CHECK(consoleExtras(), "and so do the record lamp and the Play key, with no file for this organ");
    MP_CHECK(!proc.midiMap().actionFor(note(41), 127).valid(),
             "and the first organ's stop mapping does not come with it");
    MP_CHECK(!proc.midiMap().hasSends(mp::MidiTargetKind::Switch, 12345),
             "nor its stop's lamp");
    MP_CHECK(proc.loadOrgan(a, 0, false).ok &&
                 proc.midiMap().actionFor(note(41), 127).kind == mp::MidiTargetKind::Switch,
             "it is still there on its own organ");

    // The other organ's file from before the console had one of its own: a
    // general on a note of its own, and one on the console's + button
    // (#366). The first comes with the organ, the console keeps the second.
    {
      mp::MidiMap legacy;
      mp::MidiBinding general;
      general.source = note(42);
      general.targetKind = mp::MidiTargetKind::PlayerGeneral;
      general.targetId = 1;
      general.trigger = mp::MidiTrigger::Momentary;
      legacy.bind(general);
      general.source = note(40);
      general.targetId = 2;
      legacy.bind(general);
      proc.midiMapFileFor(b).replaceWithText(juce::String(legacy.toText()));
    }
    MP_CHECK(proc.loadOrgan(b, 0, false).ok, "the other organ loads again");
    MP_CHECK(proc.midiMap().actionFor(note(42), 127).kind == mp::MidiTargetKind::PlayerGeneral,
             "the general it was saved with comes with it");
    MP_CHECK(proc.midiMap().actionFor(note(40), 127).kind == mp::MidiTargetKind::StepperNext,
             "and the console's button keeps what the console gave it");
    MP_CHECK(consoleExtras(), "the lamp and the key come with the console onto an organ saved without them");

    for (auto& [f, text] : kept) {
      if (text == "\\u0001absent") f.deleteFile();
      else f.replaceWithText(text);
    }
  }
};
static ConsolePistonsTest g_consolePistons;
#endif // MP_TEST_HAS_AUDIO

#ifdef MP_TEST_HAS_AUDIO
// One organ shipped as several definitions -- a perspective each, or full and
// light -- in a package or in an installed folder. The versions are the
// definitions beside the one loaded; a package remembers which it last
// opened, in Masterpiece's own folder and never in an installed set.
class OrganVersionsTest final : public mp::test::Test {
public:
  OrganVersionsTest() : Test("functional.load.organ-versions", Category::Functional) {}
  void run() override {
    const juce::File base = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                .getChildFile("mp-organ-versions");
    base.deleteRecursively();

    // Unpacked from packages: the marker says so.
    const juce::File package = base.getChildFile("Packaged");
    package.getChildFile("OrganDefinitions").createDirectory();
    MP_CHECK(mp::writeArchiveMarker(package.getFullPathName().toStdString(), "C:/organs/x.rar"),
             "a package folder is marked");
    const juce::File near = package.getChildFile("OrganDefinitions/Lemmer near.Organ_Hauptwerk_xml");
    const juce::File far = package.getChildFile("OrganDefinitions/Lemmer far.Organ_Hauptwerk_xml");
    near.replaceWithText("<Hauptwerk/>");
    far.replaceWithText("<Hauptwerk/>");

    const auto versions = mp::MasterpieceProcessor::organVersions(near);
    MP_CHECK(versions.size() == 2 && versions.contains(far), "both definitions are versions of one another");
    MP_CHECK(mp::MasterpieceProcessor::rememberedDefinition(versions) == juce::File(),
             "a package opened for the first time remembers nothing");
    mp::MasterpieceProcessor::rememberDefinition(far);
    MP_CHECK(mp::MasterpieceProcessor::rememberedDefinition(versions) == far,
             "and afterwards remembers the one opened last");

    // An installed set: versions still, but nothing written into it.
    const juce::File installed = base.getChildFile("Lemmer/OrganDefinitions");
    installed.createDirectory();
    const juce::File a = installed.getChildFile("Lemmer near.Organ_Hauptwerk_xml");
    const juce::File b = installed.getChildFile("Lemmer surround.Organ_Hauptwerk_xml");
    a.replaceWithText("<Hauptwerk/>");
    b.replaceWithText("<Hauptwerk/>");
    MP_CHECK(mp::MasterpieceProcessor::organVersions(a).size() == 2,
             "an installed folder's definitions are versions too");
    mp::MasterpieceProcessor::rememberDefinition(a);
    juce::Array<juce::File> written;
    base.getChildFile("Lemmer").findChildFiles(written, juce::File::findFiles, true, "*.txt");
    MP_CHECK(written.isEmpty(), "and nothing is written into a sample set that is not ours");

    const juce::File alone = base.getChildFile("Alone/One.Organ_Hauptwerk_xml");
    alone.getParentDirectory().createDirectory();
    alone.replaceWithText("<Hauptwerk/>");
    MP_CHECK(mp::MasterpieceProcessor::organVersions(alone).size() == 1,
             "an organ with one definition has no other versions");
    base.deleteRecursively();
  }
};
static OrganVersionsTest g_organVersions;

// The suite's sample cache is its own: the cache is one file per folder, and
// a test organ loaded through the player's folder replaced the player's cache.
class TestCacheApartTest final : public mp::test::Test {
public:
  TestCacheApartTest() : Test("functional.cache.tests-apart", Category::Functional) {}
  void run() override {
    const auto player = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                            .getChildFile("Masterpiece")
                            .getChildFile("cache");
    mp::MasterpieceProcessor p;
    MP_CHECK(p.cacheDirectory() != player && !p.cacheDirectory().isAChildOf(player),
             "the suite writes its cache in " + p.cacheDirectory().getFullPathName().toStdString());
  }
};
static TestCacheApartTest g_testCacheApart;

// The suite's settings are its own too. A test that changed a global setting
// left it in the player's settings.mpglobal: a limiter at -1 dB, a test
// organ's folder in the library.
class TestDataApartTest final : public mp::test::Test {
public:
  TestDataApartTest() : Test("functional.settings.tests-apart", Category::Functional) {}
  void run() override {
    const auto player = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                            .getChildFile("Masterpiece");
    const auto playerFile = player.getChildFile("settings.mpglobal");
    const bool had = playerFile.existsAsFile();
    const juce::String before = had ? playerFile.loadFileAsString() : juce::String();

    MP_CHECK(mp::dataFolder() != player && !mp::dataFolder().isAChildOf(player),
             "the suite keeps its settings in " + mp::dataFolder().getFullPathName().toStdString());
    const auto suiteFile = mp::dataFolder().getChildFile("settings.mpglobal");
    const bool suiteHad = suiteFile.existsAsFile();
    const juce::String suiteBefore = suiteHad ? suiteFile.loadFileAsString() : juce::String();
    {
      mp::MasterpieceProcessor p;
      MP_CHECK(p.globalSettingsFile() == suiteFile,
               "the processor saves to " + p.globalSettingsFile().getFullPathName().toStdString());
      p.setLimiterEnabled(true);
      p.setLimiterCeilingDb(-7.0f);
      p.saveEverythingPending();
      MP_CHECK(suiteFile.loadFileAsString().contains("limiter 1 -7.0"),
               "the setting is saved in the suite's own file");
    }
    // The limiter stays out of the tests after this one.
    if (suiteHad)
      suiteFile.replaceWithText(suiteBefore);
    else
      suiteFile.deleteFile();
    MP_CHECK(playerFile.existsAsFile() == had && (!had || playerFile.loadFileAsString() == before),
             "the player's settings.mpglobal is as it was");
  }
};
static TestDataApartTest g_testDataApart;
#endif // MP_TEST_HAS_AUDIO

int main(int argc, char** argv) {
  std::optional<mp::test::Category> filter;
  std::string only;
  int part = 0, parts = 1;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--perf-only")
      filter = mp::test::Category::Perf;
    else if (arg == "--no-perf")
      filter = mp::test::Category::Functional;
    else if (arg == "--only" && i + 1 < argc)
      only = argv[++i];
    else if (arg == "--part" && i + 1 < argc) {
      // "--part 2/3": the second of three processes that share the suite.
      if (std::sscanf(argv[++i], "%d/%d", &part, &parts) != 2 || part < 1 || part > parts) {
        std::fprintf(stderr, "--part takes a number and a count, such as 2/3\n");
        return 2;
      }
      --part;
    }
  }
#ifdef MP_TEST_HAS_AUDIO
  // The suite's settings, emptied for each run, and its sample cache, both
  // apart from the player's: what a test saves never reaches the player.
  const auto data = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-tests-data");
  data.deleteRecursively();
  data.createDirectory();
  mp::setDataFolder(data);
  const auto cache = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-tests-cache");
  cache.createDirectory();
  mp::MasterpieceProcessor::setCacheDirectoryForTests(cache);
  // The tests of the loading turn it on.
  mp::MasterpieceProcessor::setPlayWhileLoadingForTests(false);
#endif
  return mp::test::runAll(filter, only, part, parts) == 0 ? 0 : 1;
}

// The MIDI window's model: several receive events per object, each with its
// own behaviour (a rocker that draws on one message and cancels on another),
// send events for lamps and motorised faders, and computer-keyboard shortcuts.
// GrandOrgue's Receive / Send / Shortcut tabs.
class ObjectMidiTest final : public mp::test::Test {
public:
  ObjectMidiTest() : Test("functional.midi.object-window", Category::Functional) {}

  static mp::MidiSource note(int n, int ch = 0) {
    mp::MidiSource s;
    s.kind = mp::MidiSourceKind::Note;
    s.number = n;
    s.channel = ch;
    return s;
  }

  void run() override {
    using K = mp::MidiTargetKind;
    mp::MidiMap m;

    // A rocker: one note draws, another cancels.
    std::vector<mp::MidiBinding> rows(2);
    rows[0].source = note(36);
    rows[0].trigger = mp::MidiTrigger::EngageOnly;
    rows[1].source = note(37);
    rows[1].trigger = mp::MidiTrigger::DisengageOnly;
    m.setBindingsFor(K::Switch, 5, rows);
    MP_CHECK(m.bindingsFor(K::Switch, 5).size() == 2, "both rows are kept");
    auto a = m.actionFor(note(36), 100);
    MP_CHECK(a.kind == K::Switch && a.targetId == 5 && a.engage, "the top of the rocker draws");
    a = m.actionFor(note(36), 100);
    MP_CHECK(a.engage, "and pressing it again leaves the stop drawn");
    a = m.actionFor(note(37), 100);
    MP_CHECK(a.kind == K::Switch && !a.engage, "the bottom cancels");
    MP_CHECK(!m.actionFor(note(37), 0).valid(), "and the release does nothing");

    // Editing the rows replaces them, and a row with no event yet is skipped.
    rows.resize(3);
    rows[2] = mp::MidiBinding{};
    rows[0].source = note(40);
    m.setBindingsFor(K::Switch, 5, rows);
    MP_CHECK(m.bindingsFor(K::Switch, 5).size() == 2 && !m.actionFor(note(36), 100).valid(),
             "the edited row moves to its new note and the empty one is left out");

    // Sends: a lamp on note 36 that lights at 127 and goes out at 0, and a
    // second on a controller.
    std::vector<mp::MidiSend> sends(2);
    sends[0].kind = mp::MidiSourceKind::Note;
    sends[0].channel = 3;
    sends[0].number = 36;
    sends[1].kind = mp::MidiSourceKind::ControlChange;
    sends[1].number = 20;
    sends[1].low = -1;  // nothing when it goes off
    m.setSendsFor(K::Switch, 5, sends);
    MP_CHECK(m.hasSends(K::Switch, 5) && !m.hasSends(K::Switch, 6), "the sends belong to the stop");
    mp::RawMidi out;
    MP_CHECK(mp::MidiMap::switchMessage(m.sendsFor(K::Switch, 5)[0], true, out) &&
                 out.size == 3 && out.bytes[0] == 0x92 && out.bytes[1] == 36 && out.bytes[2] == 127,
             "drawing it lights the lamp: note on, channel 3, 127");
    MP_CHECK(mp::MidiMap::switchMessage(m.sendsFor(K::Switch, 5)[0], false, out) &&
                 out.bytes[2] == 0,
             "and cancelling puts it out");
    MP_CHECK(!mp::MidiMap::switchMessage(m.sendsFor(K::Switch, 5)[1], false, out),
             "a negative off value sends nothing");

    // A program change: program 5 when drawn, and program 9 when cancelled
    // once one is set for off (#485).
    mp::MidiSend program;
    program.kind = mp::MidiSourceKind::ProgramChange;
    program.channel = 2;
    program.number = 4;
    MP_CHECK(mp::MidiMap::switchMessage(program, true, out) && out.size == 2 && out.bytes[0] == 0xC1 &&
                 out.bytes[1] == 4,
             "drawing it sends its program");
    MP_CHECK(!mp::MidiMap::switchMessage(program, false, out), "with no off program, cancelling sends nothing");
    program.offProgram = 8;
    MP_CHECK(mp::MidiMap::switchMessage(program, false, out) && out.size == 2 && out.bytes[0] == 0xC1 &&
                 out.bytes[1] == 8,
             "with one, cancelling sends it");
    {
      mp::MidiMap saved;
      saved.setSendsFor(K::Switch, 7, {program});
      mp::MidiMap again;
      MP_CHECK(again.fromText(saved.toText()) && again.sendsFor(K::Switch, 7).size() == 1 &&
                   again.sendsFor(K::Switch, 7)[0].offProgram == 8,
               "the off program is saved and read back");
      program.offProgram = -1;
      saved.setSendsFor(K::Switch, 7, {program});
      MP_CHECK(again.fromText(saved.toText()) && again.sendsFor(K::Switch, 7)[0].offProgram == -1,
               "and a send with none stays without one");
    }

    // A motorised fader that wants 0..100.
    mp::MidiSend fader;
    fader.kind = mp::MidiSourceKind::ControlChange;
    fader.number = 7;
    fader.high = 100;
    m.setSendsFor(K::ContinuousControl, 9, {fader});
    MP_CHECK(mp::MidiMap::controlMessage(m.sendsFor(K::ContinuousControl, 9)[0], 127, out) &&
                 out.bytes[0] == 0xB0 && out.bytes[1] == 7 && out.bytes[2] == 100,
             "a control is sent across its own range");

    // A manual's keys sent on, an octave up.
    mp::MidiSend keys;
    keys.channel = 2;
    keys.number = 12;
    MP_CHECK(mp::MidiMap::keyMessage(keys, 60, 90, true, out) && out.bytes[0] == 0x91 &&
                 out.bytes[1] == 72 && out.bytes[2] == 90,
             "a key goes on as a note");
    MP_CHECK(mp::MidiMap::keyMessage(keys, 60, 0, false, out) && out.bytes[0] == 0x81,
             "and comes off as a note off");
    MP_CHECK(!mp::MidiMap::keyMessage(keys, 120, 90, true, out), "a key moved past 127 is dropped");

    // Shortcuts.
    mp::KeyShortcut toggle;
    toggle.key = "ctrl + Q";
    m.setShortcutsFor(K::Switch, 5, {toggle});
    mp::KeyShortcut open, close;
    open.key = "W";
    open.step = 8;
    close.key = "S";
    close.step = -8;
    m.setShortcutsFor(K::ContinuousControl, 9, {open, close});
    MP_CHECK(m.shortcutsForKey("ctrl + Q").size() == 1 &&
                 m.shortcutsForKey("ctrl + Q")[0].targetId == 5,
             "a key finds its stop");

    // Everything survives a save.
    mp::MidiMap again;
    MP_CHECK(again.fromText(m.toText()), "the saved map reads back cleanly");
    MP_CHECK(again.sends() == m.sends(), "with its sends");
    MP_CHECK(again.shortcuts() == m.shortcuts(), "and its shortcuts, spaces and all");
    MP_CHECK(again.bindingsFor(K::Switch, 5).size() == 2, "and both receive rows");

    // The console-wide file keeps none of an organ's sends or keys.
    again.keepOnlyConsoleSendsAndShortcuts();
    MP_CHECK(again.sends().empty() && again.shortcuts().empty(),
             "an organ's sends and keys stay with the organ");
  }
};
static ObjectMidiTest g_objectMidi;

// The wind's working pressures solved for directly (0.7.2) rather than
// integrated up to: the same answer, in milliseconds instead of seconds.
class WindSteadyTest final : public mp::test::Test {
public:
  WindSteadyTest() : Test("functional.control.wind-steady", Category::Functional) {}

  static mp::WindCompartment box(mp::Id id, bool infinite, double inches, double volume = 0.3) {
    mp::WindCompartment c;
    c.compartmentId = id;
    c.infiniteVolume = infinite;
    c.defaultPressureInches = inches;
    c.volumeM3 = volume;
    return c;
  }
  static mp::WindCompartmentLink pipe(mp::Id a, mp::Id b, double kgPerSec, mp::Id valve = 0) {
    mp::WindCompartmentLink l;
    l.firstCompartmentId = a;
    l.secondCompartmentId = b;
    l.massFlowKgPerSec = kgPerSec;
    l.refPressureInches = 3.0;
    l.valveSwitchId = valve;
    l.valveOpenWhenEngaged = true;
    return l;
  }

  void run() override {
    // One chest between a blower and a leak has a closed form: the supply's
    // flow equals the leak's, 0.05 sqrt((5 - p)/3) = 0.002 sqrt(p/3).
    {
      mp::OrganModel m;
      m.wind[1] = box(1, true, 0.0);
      m.wind[2] = box(2, true, 5.0);
      m.wind[3] = box(3, false, 0.0);
      m.windLinks = {pipe(2, 3, 0.05), pipe(3, 1, 0.002)};
      mp::WindSolver wind;
      wind.reset(m);
      const double exact = 5.0 * 625.0 / 626.0;
      MP_CHECK(std::abs(wind.nominalFor(3) - exact) < 1e-6,
               "a single chest settles where its leak balances its supply: " +
                   std::to_string(wind.nominalFor(3)) + " for " + std::to_string(exact));
      MP_CHECK(wind.lastSettleSweeps() > 0 && wind.lastSettleSteps() == 0, "solved, not integrated");
    }

    // A network like a real organ's: a reservoir, three chests, a valve, a
    // chest fed through another, and every chest leaking to the air. Solved
    // directly and integrated, the pressures agree to within the
    // integration's own stopping point.
    mp::OrganModel m;
    m.wind[1] = box(1, true, 0.0);
    m.wind[2] = box(2, true, 6.0);
    m.wind[10] = box(10, false, 0.0, 1.5);   // reservoir
    m.wind[11] = box(11, false, 0.0, 0.2);   // chest
    m.wind[12] = box(12, false, 0.0, 0.03);  // small chest, behind a valve
    m.wind[13] = box(13, false, 0.0, 0.1);   // fed from chest 11
    m.windLinks = {pipe(2, 10, 0.2),  pipe(10, 11, 0.08), pipe(10, 12, 0.03, 900),
                   pipe(11, 13, 0.02), pipe(12, 13, 0.01), pipe(10, 1, 0.003),
                   pipe(11, 1, 0.004), pipe(12, 1, 0.002), pipe(13, 1, 0.003)};
    // What flows into each compartment at the solved pressures, by the flow
    // law itself: at the working pressure it has to come to nothing.
    const auto imbalance = [&m](const mp::WindSolver& w, bool valveOpen) {
      const auto at = [&](mp::Id id) {
        return m.wind.at(id).infiniteVolume ? m.wind.at(id).defaultPressureInches : w.nominalFor(id);
      };
      double worst = 0.0;
      for (mp::Id id : {10, 11, 12, 13}) {
        double net = 0.0;
        for (const auto& l : m.windLinks) {
          if (l.valveSwitchId != 0 && !valveOpen) continue;
          const double d = at(l.firstCompartmentId) - at(l.secondCompartmentId);
          const double f = l.massFlowKgPerSec * std::sqrt(std::abs(d) / l.refPressureInches) * (d < 0 ? -1 : 1);
          if (l.secondCompartmentId == id) net += f;
          if (l.firstCompartmentId == id) net -= f;
        }
        worst = std::max(worst, std::abs(net));
      }
      return worst;
    };
    mp::WindSolver direct, stepped;
    stepped.setDirectSettle(false);
    direct.reset(m);
    stepped.reset(m);
    MP_CHECK(stepped.lastSettleSteps() > 0, "the comparison is integrated");
    MP_CHECK(imbalance(direct, true) < 1e-7,
             "solved, every compartment balances: worst " + std::to_string(imbalance(direct, true)) + " kg/s");
    // The integration stops when the pressures stop moving much over a short
    // window, which a slow drift passes: close, but short of the balance.
    MP_CHECK(imbalance(direct, true) <= imbalance(stepped, true),
             "and closer to the balance than integrating gets");
    for (mp::Id id : {10, 11, 12, 13})
      MP_CHECK(std::abs(direct.nominalFor(id) - stepped.nominalFor(id)) < 0.06,
               "compartment " + std::to_string(id) + ": " + std::to_string(direct.nominalFor(id)) +
                   " solved, " + std::to_string(stepped.nominalFor(id)) + " integrated");
    // With the valve shut, the small chest is fed only backwards, from 13.
    const std::unordered_set<mp::Id> shut;  // switch 900 not engaged
    direct.settleWith(shut);
    stepped.settleWith(shut);
    MP_CHECK(imbalance(direct, false) < 1e-7,
             "valve shut, solved, every compartment balances: worst " +
                 std::to_string(imbalance(direct, false)) + " kg/s");
    for (mp::Id id : {10, 11, 12, 13})
      MP_CHECK(std::abs(direct.nominalFor(id) - stepped.nominalFor(id)) < 0.06,
               "valve shut, compartment " + std::to_string(id) + ": " +
                   std::to_string(direct.nominalFor(id)) + " solved, " +
                   std::to_string(stepped.nominalFor(id)) + " integrated");
  }
};
static WindSteadyTest g_windSteady;

// A block of chambers joined by wide trunks and fed and vented through narrow
// openings moves as one body, a hair per sweep, while still far from its
// balance: the sweeps alone either stop early at the wrong pressure or run
// out and hand over to integrating 120 seconds of wind. A set built this way,
// with its bellows' valves shut at load, took 35 to 50 seconds to wire its
// console (#584). The whole network is now solved at once.
class WindSteadySlowTest final : public mp::test::Test {
public:
  WindSteadySlowTest() : Test("functional.control.wind-steady-slow", Category::Functional) {}

  void run() override {
    const auto box = [](mp::Id id, bool infinite, double inches) {
      mp::WindCompartment c;
      c.compartmentId = id;
      c.infiniteVolume = infinite;
      c.defaultPressureInches = inches;
      c.volumeM3 = 0.15;
      return c;
    };
    const auto pipe = [](mp::Id a, mp::Id b, double kgPerSec, mp::Id valve = 0) {
      mp::WindCompartmentLink l;
      l.firstCompartmentId = a;
      l.secondCompartmentId = b;
      l.massFlowKgPerSec = kgPerSec;
      l.refPressureInches = 3.7;
      l.valveSwitchId = valve;
      l.valveOpenWhenEngaged = true;
      return l;
    };
    mp::OrganModel m;
    m.wind[1] = box(1, true, 0.0);  // the open air
    m.wind[2] = box(2, true, 4.3);  // the blower
    for (mp::Id id : {10, 11, 12, 13}) m.wind[id] = box(id, false, 0.0);
    // The bellows' wide outlet behind a valve, and a narrow bypass beside it.
    m.windLinks = {pipe(2, 10, 3.0, 900), pipe(2, 10, 3e-4), pipe(10, 11, 24.0),
                   pipe(11, 12, 24.0),    pipe(12, 13, 24.0), pipe(13, 1, 8.5e-4)};
    mp::WindSolver wind;
    wind.reset(m);  // every valve open: the chambers sit near the blower
    MP_CHECK(wind.nominalFor(13) > 4.0, "open, the chambers sit near the blower: " +
                                             std::to_string(wind.nominalFor(13)));
    // The load: the valve shut, the block fed through the bypass only.
    const std::unordered_set<mp::Id> shut;
    const auto t0 = std::chrono::steady_clock::now();
    wind.settleWith(shut);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    MP_CHECK(wind.lastSettleSweeps() > 0 && wind.lastSettleSteps() == 0,
             "solved, not integrated: " + std::to_string(wind.lastSettleSteps()) + " steps, " +
                 std::to_string(ms) + " ms");
    MP_CHECK(wind.lastSettleSweeps() <= 100, "in a few sweeps: " + std::to_string(wind.lastSettleSweeps()));
    // The four chambers sit together where the supply balances the leak:
    // 3e-4 sqrt((4.3 - p)/3.7) = 8.5e-4 sqrt(p/3.7).
    const double ratio = (8.5 / 3.0) * (8.5 / 3.0);
    const double exact = 4.3 / (1.0 + ratio);
    for (mp::Id id : {10, 11, 12, 13})
      MP_CHECK(std::abs(wind.nominalFor(id) - exact) < 1e-4,
               "chamber " + std::to_string(id) + " at " + std::to_string(wind.nominalFor(id)) + " for " +
                   std::to_string(exact));
  }
};
static WindSteadySlowTest g_windSteadySlow;
#ifdef MP_TEST_HAS_AUDIO

// The faster engine is the player's to turn off: on by default (0.7.11), off
// at once when asked, and the choice saved either way with the program's
// settings.
class FasterEngineSwitchTest final : public mp::test::Test {
public:
  FasterEngineSwitchTest() : Test("functional.engine.faster-switch", Category::Functional) {}
  void run() override {
    mp::MasterpieceProcessor proc;
    const juce::File global = proc.globalSettingsFile();
    const bool had = global.existsAsFile();
    const juce::String kept = had ? global.loadFileAsString() : juce::String();
    proc.prepareToPlay(48000.0, 256);
    // Whatever this machine's own settings say, a program that has never been
    // told starts with it on.
    MP_CHECK(mp::MasterpieceProcessor::fasterEngineByDefault(), "on by default");
    proc.setFasterEngine(false);
    MP_CHECK(global.loadFileAsString().contains("fasterengine 0"), "turned off, that is saved too");
    proc.setFasterEngine(true);
    const auto found = mp::simd::detect();
    MP_CHECK(proc.fasterEngineUnit() ==
                 (found == mp::simd::Isa::None ? juce::String() : juce::String(mp::simd::isaName(found))),
             "on, it uses what this processor has: " + proc.fasterEngineUnit().toStdString());
    MP_CHECK(global.loadFileAsString().contains("fasterengine 1"), "and the choice is saved");
    proc.setFasterEngine(false);
    MP_CHECK(proc.fasterEngineUnit().isEmpty(), "off again at once");
    if (had) global.replaceWithText(kept);
    else global.deleteFile();
  }
};
static FasterEngineSwitchTest g_fasterEngineSwitch;

// Real-time render threads are on by default wherever the system has them
// (0.9.0). A player who turns them off finds them off at the next start; a
// settings file from before, which names them only when on, starts with them on.
class RealtimeThreadsDefaultTest final : public mp::test::Test {
public:
  RealtimeThreadsDefaultTest() : Test("functional.engine.realtime-default", Category::Functional) {}
  void run() override {
    const bool supported = mp::MasterpieceProcessor::realtimeThreadsSupported();
    mp::MasterpieceProcessor proc;
    const juce::File global = proc.globalSettingsFile();
    const bool had = global.existsAsFile();
    const juce::String kept = had ? global.loadFileAsString() : juce::String();
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.realtimeThreads() == supported, "a program never told has them wherever the system has them");

    proc.setRealtimeThreads(false);
    MP_CHECK(global.loadFileAsString().contains("realtimethreads 0"), "turned off, that is saved");
    {
      mp::MasterpieceProcessor next;
      next.loadGlobalDefaults();
      MP_CHECK(!next.realtimeThreads(), "and the next start finds them off");
    }
    proc.setRealtimeThreads(true);
    MP_CHECK(global.loadFileAsString().contains("realtimethreads 1"), "turned on, that is saved too");

    // A file written before 0.9.0 has no line for them while they are off.
    juce::String older;
    for (const auto& line : juce::StringArray::fromLines(global.loadFileAsString()))
      if (!line.startsWith("realtimethreads")) older << line << "\n";
    global.replaceWithText(older);
    {
      mp::MasterpieceProcessor next;
      next.loadGlobalDefaults();
      MP_CHECK(next.realtimeThreads() == supported, "a file without the line starts with them on");
    }
    proc.setRealtimeThreads(false);
    if (had) global.replaceWithText(kept);
    else global.deleteFile();
  }
};
static RealtimeThreadsDefaultTest g_realtimeThreadsDefault;
#endif  // MP_TEST_HAS_AUDIO

// How long a key was held decides which release a set's pipe plays: Nancy
// records a release after short, medium and held notes (#120). Nothing
// measured the hold time, so every release was chosen as if the key had been
// held for no time at all.
class ReleaseHoldTimeTest final : public mp::test::Test {
public:
  ReleaseHoldTimeTest() : Test("functional.voice.release-hold-time", Category::Functional) {}

  static int chosenAfter(double seconds) {
    voicetest::Fixture fx;
    // Nancy's order and ceilings: medium, short, held; one sample serves all.
    auto& layer = fx.pipe.layers.front();
    layer.releases.clear();
    for (int64_t ceiling : {int64_t(602), int64_t(284), int64_t(99999)}) {
      mp::ReleaseSample r;
      r.sample.sampleId = 2;
      r.holdTimeMsHigh = ceiling;
      layer.releases.push_back(r);
    }
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 8, 2);
    eng.setSampleProvider(fx.provider());
    eng.setReleaseLogging(true);
    mp::VoiceStart st;
    st.pipe = &fx.pipe;
    st.layer = &layer;
    st.velocity = 80;
    st.ratio = 1.0;
    st.gain = 0.1f;
    eng.startVoice(st, 1);
    std::vector<float> l(256), r(256);
    float* out[2] = {l.data(), r.data()};
    const int blocks = static_cast<int>(seconds * 48000.0 / 256.0);
    for (int b = 0; b < blocks; ++b) eng.render(out, 2, 256);
    eng.noteOff(1, mp::NoteRelease{});  // no hold time given: the engine measures it
    eng.render(out, 2, 256);
    std::vector<mp::VoiceEngine::ReleaseEvent> events;
    eng.takeReleaseEvents(events);
    if (events.empty()) return -2;
    std::printf("        held %.2f s: %lld ms measured, release %d\n", seconds,
                static_cast<long long>(events.front().heldMs), events.front().chosen);
    return events.front().chosen;
  }

  void run() override {
    MP_CHECK(chosenAfter(0.15) == 1, "a 150 ms note takes the short release");
    MP_CHECK(chosenAfter(0.45) == 0, "a 450 ms note takes the medium one");
    MP_CHECK(chosenAfter(2.0) == 2, "a held note takes the release recorded after a held note");
  }
};
static ReleaseHoldTimeTest g_releaseHoldTime;


// The organ's voicing EQ: off and flat change nothing; a band lifts its own
// octave and leaves the others; the settings line reads back.
class VoicingEqTest final : public mp::test::Test {
public:
  VoicingEqTest() : Test("functional.audio.voicing-eq", Category::Functional) {}
  void run() override {
    constexpr double kRate = 48000.0;
    // The level of a steady sine through the EQ, in dB, after it settles.
    auto levelDb = [&](const mp::VoicingEqSettings& s, double hz) {
      mp::VoicingEq eq;
      eq.configure(s, kRate);
      std::vector<float> x(48000);
      for (size_t i = 0; i < x.size(); ++i)
        x[i] = static_cast<float>(0.25 * std::sin(2.0 * 3.14159265358979323846 * hz * static_cast<double>(i) / kRate));
      float* ch[1] = {x.data()};
      eq.process(ch, 1, static_cast<int>(x.size()));
      double peak = 0.0;
      for (size_t i = x.size() / 2; i < x.size(); ++i) peak = std::max(peak, std::fabs(static_cast<double>(x[i])));
      return 20.0 * std::log10(peak / 0.25);
    };
    mp::VoicingEqSettings flat;
    flat.on = true;
    MP_CHECK(std::fabs(levelDb(flat, 1000.0)) < 0.01, "on and flat leaves a tone as it was");

    mp::VoicingEqSettings lift;
    lift.on = true;
    lift.bandsDb[5] = 12.0;  // 1 kHz
    const double at1k = levelDb(lift, 1000.0), at125 = levelDb(lift, 125.0);
    MP_CHECK(std::fabs(at1k - 12.0) < 0.5, "+12 dB at 1 kHz lifts a 1 kHz tone by 12 dB, got " + std::to_string(at1k));
    MP_CHECK(std::fabs(at125) < 0.5, "and leaves 125 Hz alone, got " + std::to_string(at125));
    MP_CHECK(std::fabs(mp::VoicingEq::responseDb(lift, 1000.0) - 12.0) < 0.5, "the drawn curve agrees");

    mp::VoicingEqSettings off = lift;
    off.on = false;
    MP_CHECK(std::fabs(levelDb(off, 1000.0)) < 0.01, "off, the bands do nothing");

    mp::VoicingEqSettings gain;
    gain.on = true;
    gain.gainDb = -6.0;
    MP_CHECK(std::fabs(levelDb(gain, 440.0) + 6.0) < 0.1, "the output gain applies");

    mp::VoicingEqSettings saved = lift;
    saved.gainDb = -3.5;
    saved.bandsDb[0] = -4.0;
    mp::VoicingEqSettings back;
    MP_CHECK(back.fromLine(saved.toLine()) && back.on && back.gainDb == -3.5 &&
                 back.bandsDb[0] == -4.0 && back.bandsDb[5] == 12.0,
             "the settings line reads back");
  }
};
static VoicingEqTest g_voicingEq;


// The bands' frequencies and widths. As they come they make the filters the
// fixed bands made (Q 1.4 peaks, S = 1 shelves), coefficient for coefficient;
// a band moved lifts its new frequency; a narrower band leaves its neighbour
// more alone; the settings and preset lines carry them, and lines without them
// read as they come.
class VoicingEqParametricTest final : public mp::test::Test {
public:
  VoicingEqParametricTest() : Test("functional.audio.voicing-eq-parametric", Category::Functional) {}
  void run() override {
    constexpr double kRate = 48000.0, kPi = 3.14159265358979323846;
    // The fixed bands' filters, as they were worked out before the bands moved.
    auto fixed = [&](int band, double db) {
      const double f = std::min(mp::VoicingEqSettings::kFrequencies[static_cast<size_t>(band)], kRate * 0.45);
      const double A = std::pow(10.0, db / 40.0), w0 = 2.0 * kPi * f / kRate;
      const double cw = std::cos(w0), sw = std::sin(w0);
      double b0, b1, b2, a0, a1, a2;
      if (band == 0 || band == mp::VoicingEqSettings::kBands - 1) {
        const double alpha = sw / 2.0 * std::sqrt(2.0), sq = 2.0 * std::sqrt(A) * alpha;
        if (band == 0) {
          b0 = A * ((A + 1) - (A - 1) * cw + sq); b1 = 2 * A * ((A - 1) - (A + 1) * cw);
          b2 = A * ((A + 1) - (A - 1) * cw - sq); a0 = (A + 1) + (A - 1) * cw + sq;
          a1 = -2 * ((A - 1) + (A + 1) * cw); a2 = (A + 1) + (A - 1) * cw - sq;
        } else {
          b0 = A * ((A + 1) + (A - 1) * cw + sq); b1 = -2 * A * ((A - 1) + (A + 1) * cw);
          b2 = A * ((A + 1) + (A - 1) * cw - sq); a0 = (A + 1) - (A - 1) * cw + sq;
          a1 = 2 * ((A - 1) - (A + 1) * cw); a2 = (A + 1) - (A - 1) * cw - sq;
        }
      } else {
        const double alpha = sw / (2.0 * 1.4);
        b0 = 1 + alpha * A; b1 = -2 * cw; b2 = 1 - alpha * A;
        a0 = 1 + alpha / A; a1 = -2 * cw; a2 = 1 - alpha / A;
      }
      return mp::VoicingEq::Biquad{b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
    };
    mp::VoicingEqSettings asCome;
    bool same = true;
    for (int b = 0; b < mp::VoicingEqSettings::kBands; ++b)
      for (double db : {-12.0, -3.5, 4.0, 12.0}) {
        const auto want = fixed(b, db);
        const auto got = mp::VoicingEq::design(mp::VoicingEqSettings::defaultType(b), db, kRate, asCome.hz[static_cast<size_t>(b)],
                                               asCome.q[static_cast<size_t>(b)]);
        same = same && got.b0 == want.b0 && got.b1 == want.b1 && got.b2 == want.b2 && got.a1 == want.a1 &&
               got.a2 == want.a2;
      }
    MP_CHECK(same, "the bands as they come make the fixed bands' filters exactly");
    MP_CHECK(asCome.shapeAsDefault() && asCome.toLine() == "0 0 0 0 0 0 0 0 0 0 0 0",
             "the line of an EQ as it comes has no frequencies or widths");

    // A band moved: 1 kHz to 1.5 kHz, +12 dB there.
    mp::VoicingEqSettings moved;
    moved.on = true;
    moved.bandsDb[5] = 12.0;
    moved.hz[5] = 1500.0;
    MP_CHECK(std::fabs(mp::VoicingEq::responseDb(moved, 1500.0) - 12.0) < 0.1,
             "the moved band lifts 1.5 kHz by 12 dB, got " + std::to_string(mp::VoicingEq::responseDb(moved, 1500.0)));
    MP_CHECK(mp::VoicingEq::responseDb(moved, 1000.0) < 10.0, "and 1 kHz less");

    // Narrower: an octave away it lifts less.
    mp::VoicingEqSettings wide, narrow;
    wide.bandsDb[5] = narrow.bandsDb[5] = 12.0;
    narrow.q[5] = 6.0;
    const double wideAt2k = mp::VoicingEq::responseDb(wide, 2000.0);
    const double narrowAt2k = mp::VoicingEq::responseDb(narrow, 2000.0);
    MP_CHECK(narrowAt2k < wideAt2k - 1.0 && std::fabs(mp::VoicingEq::responseDb(narrow, 1000.0) - 12.0) < 0.1,
             "Q 6 lifts 2 kHz less than Q 1.4 and 1 kHz the same: " + std::to_string(narrowAt2k) + " against " +
                 std::to_string(wideAt2k));

    // A gentler shelf: half the slope lifts less an octave above 31.5 Hz.
    mp::VoicingEqSettings steep, gentle;
    steep.bandsDb[0] = gentle.bandsDb[0] = 12.0;
    gentle.q[0] = 0.7;
    MP_CHECK(std::fabs(mp::VoicingEq::responseDb(gentle, 20.0) - mp::VoicingEq::responseDb(steep, 20.0)) < 3.0 &&
                 mp::VoicingEq::responseDb(gentle, 125.0) > mp::VoicingEq::responseDb(steep, 125.0),
             "a gentler shelf reaches further from its corner");

    // The settings line carries them; an old line reads as they come.
    mp::VoicingEqSettings saved = moved;
    saved.q[2] = 3.25;
    mp::VoicingEqSettings back;
    MP_CHECK(back.fromLine(saved.toLine()) && back.hz[5] == 1500.0 && back.q[2] == 3.25 && back.sameShape(saved) &&
                 back.bandsDb[5] == 12.0,
             "the settings line reads back its frequencies and widths");
    mp::VoicingEqSettings old;
    old.hz[3] = 300.0;
    MP_CHECK(old.fromLine("1 -2 0 0 0 0 0 4 0 0 0 0") && old.shapeAsDefault() && old.bandsDb[5] == 4.0,
             "a line without them reads as the bands come");
    mp::VoicingEqSettings far;
    MP_CHECK(far.fromLine("1 0 0 0 0 0 0 0 0 0 0 0 5 63 125 250 500 1000 2000 4000 8000 99999 "
                          "1.4 1.4 1.4 1.4 1.4 1.4 1.4 1.4 1.4 0") &&
                 far.hz[0] == mp::VoicingEqSettings::kMinHz && far.hz[9] == mp::VoicingEqSettings::kMaxHz &&
                 far.q[9] == mp::VoicingEqSettings::kMinQ,
             "values out of range are brought in");

    // A preset of the player's keeps them; the program's match only as they come.
    mp::VoicingEqPresets presets;
    const int id = presets.add("Moved", saved);
    std::string text;
    for (const auto& line : presets.toLines()) text += line + "\n";
    mp::VoicingEqPresets read;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
      const auto space = line.find(' ');
      const std::string key = line.substr(0, space), value = line.substr(space + 1);
      if (key == "eqpreset") read.readLine(value);
      else if (key == "eqpresetshape") read.readShapeLine(value);
      else if (key == "eqpresetnext") read.readNext(std::stoi(value));
    }
    const auto* p = read.find(id);
    MP_CHECK(p != nullptr && p->eq.sameShape(saved) && read.matching(saved) == id,
             "a preset of the player's keeps its frequencies and widths");
    mp::VoicingEqSettings flatMoved;
    flatMoved.hz[4] = 600.0;
    MP_CHECK(read.matching(flatMoved) == 0 && read.matching(mp::VoicingEqSettings{}) == 1,
             "Flat matches only with the bands where they came");
  }
};
static VoicingEqParametricTest g_voicingEqParametric;
#ifdef MP_TEST_HAS_AUDIO
// #346: a switch behind a drawn knob is often named only by a number; the
// right-click menu names the stop it works, followed through the linkages.
class SwitchNameTest final : public mp::test::Test {
public:
  SwitchNameTest() : Test("functional.ui.switch-name", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    auto addSwitch = [&m](mp::Id id, const std::string& name) {
      mp::Switch sw;
      sw.switchId = id;
      sw.name = name;
      m.switches[id] = sw;
    };
    addSwitch(10, "CustPg1_Stop 2224");
    addSwitch(11, "Internal 11");
    addSwitch(12, "Internal 12");
    addSwitch(20, "__Img_14. GO  Principale 8'");
    mp::SwitchLinkage link;
    link.sourceSwitchId = 10;
    link.destSwitchId = 11;
    m.switchLinkages.push_back(link);
    link.sourceSwitchId = 11;
    link.destSwitchId = 12;
    m.switchLinkages.push_back(link);
    mp::Stop stop;
    stop.stopId = 1;
    stop.name = "Open Diapason 8";
    stop.controllingSwitchId = 12;
    m.stops[1] = stop;
    using D = mp::ui::MidiEventDialog;
    MP_CHECK(D::switchName(m, 10) == "Open Diapason 8", "a drawn switch is named by the stop it reaches");
    MP_CHECK(D::switchName(m, 12) == "Open Diapason 8", "and the stop's own switch by its stop");
    MP_CHECK(D::switchName(m, 20) == "14. GO Principale 8'", "a switch working nothing keeps its own name, made readable");
    MP_CHECK(D::switchName(m, 99) == "Switch 99", "and one the organ does not name says its number");
  }
};
static SwitchNameTest g_switchName;

// Panels (#237): the organ as sections, a footage on its own line, and a
// layout that reads back as it was saved.
class PanelsTest final : public mp::test::Test {
public:
  PanelsTest() : Test("functional.ui.panels", Category::Functional) {}
  void run() override {
    using mp::ui::splitFootage;
    std::string name, foot;
    splitFootage("Trompete harm. 8'", name, foot);
    MP_CHECK(name == "Trompete harm." && foot == "8'", "a footage with a prime: " + name + " / " + foot);
    splitFootage("Nazard 2 2/3'", name, foot);
    MP_CHECK(name == "Nazard" && foot == "2 2/3'", "a fractional footage: " + name + " / " + foot);
    splitFootage("Mixtur IV", name, foot);
    MP_CHECK(name == "Mixtur" && foot == "IV", "a mixture's ranks: " + name + " / " + foot);
    // A half stop's mark stays with its footage, on the footage's line (#1012).
    splitFootage("Gedackt 8' D", name, foot);
    MP_CHECK(name == "Gedackt" && foot == "8' D", "a half stop's mark: " + name + " / " + foot);
    splitFootage("Cornet V (Discant)", name, foot);
    MP_CHECK(name == "Cornet" && foot == "V (Discant)", "a mark in brackets: " + name + " / " + foot);
    splitFootage("Bourdon 16 Bass", name, foot);
    MP_CHECK(name == "Bourdon" && foot == "16 Bass", "a bass half: " + name + " / " + foot);
    splitFootage("Flute 4' Octave", name, foot);
    MP_CHECK(name == "Flute 4' Octave" && foot.empty(), "a word that is no half stop's mark keeps the name whole: " + name);
    splitFootage("Tremolo", name, foot);
    MP_CHECK(name == "Tremolo" && foot.empty(), "a name with no footage stays whole");

    mp::ui::PanelLayout l;
    l.sectionsOff = {"d802", "controls"};
    l.hidden = {"s901", "p55"};
    l.detached = true;
    l.x = 10; l.y = 20; l.w = 1024; l.h = 600;
    l.scheme = 2;
    l.names["w340"] = "Tremulant Great";
    l.names["s901"] = "Trumpet 8'";
    l.title = "Recital set";
    l.scale = 140;
    l.fitToWindow = true;
    mp::ui::PanelLayout back;
    back.fromText(l.toText());
    MP_CHECK(back == l, "a panel's layout reads back as it was saved");

    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                .getChildFile("mp-panels");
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
    const auto odf = defs.getChildFile("two.Organ_Hauptwerk_xml");
    odf.replaceWithText(
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Two manuals</Identification_Name>"
        "<Identification_UniqueOrganID>33</Identification_UniqueOrganID></_General></ObjectList>"
        "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
        "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
        "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
        "<SampleFilename>tone.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
        "<Pitch_ExactSamplePitch>130.81</Pitch_ExactSamplePitch></Sample></ObjectList>"
        "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>A</Name></Rank><Rank><RankID>202</RankID><Name>B</Name></Rank></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\">"
        "<Pipe_SoundEngine01><PipeID>301</PipeID><RankID>201</RankID><NormalMIDINoteNumber>36</NormalMIDINoteNumber></Pipe_SoundEngine01>"
        "<Pipe_SoundEngine01><PipeID>302</PipeID><RankID>202</RankID><NormalMIDINoteNumber>36</NormalMIDINoteNumber></Pipe_SoundEngine01>"
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">"
        "<Pipe_SoundEngine01_Layer><LayerID>401</LayerID><PipeID>301</PipeID></Pipe_SoundEngine01_Layer>"
        "<Pipe_SoundEngine01_Layer><LayerID>402</LayerID><PipeID>302</PipeID></Pipe_SoundEngine01_Layer>"
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">"
        "<Pipe_SoundEngine01_AttackSample><UniqueID>501</UniqueID><LayerID>401</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>"
        "<Pipe_SoundEngine01_AttackSample><UniqueID>502</UniqueID><LayerID>402</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>"
        "</ObjectList><ObjectList ObjectType=\"Keyboard\">"
        "<Keyboard><KeyboardID>701</KeyboardID><Name>I</Name><DefaultInputOutputKeyboardAsgnCode>1</DefaultInputOutputKeyboardAsgnCode>"
        "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>"
        "<Keyboard><KeyboardID>702</KeyboardID><Name>II</Name><DefaultInputOutputKeyboardAsgnCode>2</DefaultInputOutputKeyboardAsgnCode>"
        "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>"
        "</ObjectList><ObjectList ObjectType=\"Division\"><Division><DivisionID>801</DivisionID><Name>G</Name></Division>"
        "<Division><DivisionID>802</DivisionID><Name>S</Name></Division></ObjectList>"
        "<ObjectList ObjectType=\"KeyAction\">"
        "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>801</DestDivisionID>"
        "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>"
        "<KeyAction><SourceKeyboardID>702</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>802</DestDivisionID>"
        "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>"
        // II to I: manual I also plays division S while switch 1103 is drawn.
        "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>802</DestDivisionID>"
        "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys>"
        "<ConditionSwitchID>1103</ConditionSwitchID></KeyAction>"
        "</ObjectList><ObjectList ObjectType=\"Stop\">"
        "<Stop><StopID>901</StopID><Name>A</Name><DivisionID>801</DivisionID><ControllingSwitchID>1101</ControllingSwitchID></Stop>"
        "<Stop><StopID>902</StopID><Name>B</Name><DivisionID>802</DivisionID><ControllingSwitchID>1102</ControllingSwitchID></Stop>"
        "</ObjectList><ObjectList ObjectType=\"StopRank\">"
        "<StopRank><StopID>901</StopID><RankID>201</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
        "<NumberOfMappedDivisionInputNodes>1</NumberOfMappedDivisionInputNodes></StopRank>"
        "<StopRank><StopID>902</StopID><RankID>202</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
        "<NumberOfMappedDivisionInputNodes>1</NumberOfMappedDivisionInputNodes></StopRank>"
        "</ObjectList><ObjectList ObjectType=\"Switch\">"
        "<Switch><SwitchID>1101</SwitchID><Name>A</Name><Latching>Y</Latching></Switch>"
        "<Switch><SwitchID>1102</SwitchID><Name>B</Name><Latching>Y</Latching></Switch>"
        "<Switch><SwitchID>1103</SwitchID><Name>II to I</Name><Latching>Y</Latching></Switch>"
        "</ObjectList></Hauptwerk>");

    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the two-manual organ loads");
    const auto sections = mp::ui::panelSections(proc);
    MP_CHECK(sections.size() >= 2, "a section per division, got " + std::to_string(sections.size()));
    if (sections.size() >= 2) {
      MP_CHECK(sections[0].title == "G" && sections[1].title == "S",
               "in the organ's order, named as the organ names them");
      MP_CHECK(sections[0].elements.size() == 1 && sections[0].elements[0].id == 901,
               "each division holds its own stop");
      MP_CHECK(sections[1].elements.size() == 1 && sections[1].elements[0].id == 902,
               "and the other division its own");
    }
    {
      // The panel's size (#465). At 100 per cent the cells are where they
      // always were; at 200 twice as tall, lower by twice the title; the keys
      // step by ten; Fit picks the largest size at which everything shows.
      juce::MessageManager::getInstance();
      mp::ui::PanelView at100(proc, 0, mp::ui::PanelLayout{});
      at100.setSize(1240, 660);
      const auto a = at100.cellBoundsForTest();
      MP_CHECK(!a.empty() && a[0].getY() == 30 && a[0].getHeight() == 58,
               "at 100 per cent a cell is 58 high, 30 from the top");
      mp::ui::PanelLayout big;
      big.scale = 200;
      mp::ui::PanelView at200(proc, 0, big);
      at200.setSize(1240, 660);
      const auto b = at200.cellBoundsForTest();
      MP_CHECK(!b.empty() && b[0].getY() == 60 && b[0].getHeight() == 116,
               "at 200 per cent a cell is 116 high, 60 from the top");
      at100.keyPressed(juce::KeyPress('=', juce::ModifierKeys::commandModifier, 0));
      MP_CHECK(at100.layout().scale == 110, "Ctrl and + makes the stops bigger by ten per cent");
      at100.keyPressed(juce::KeyPress('0', juce::ModifierKeys::commandModifier, 0));
      MP_CHECK(at100.layout().scale == 100, "Ctrl and 0 puts them back at 100 per cent");
      mp::ui::PanelLayout fit;
      fit.fitToWindow = true;
      mp::ui::PanelView fitted(proc, 0, fit);
      fitted.setSize(1240, 660);
      const auto f = fitted.cellBoundsForTest();
      const auto view = fitted.viewAreaForTest();
      bool inside = !f.empty();
      for (const auto& r : f) inside = inside && r.getRight() <= view.getWidth() && r.getBottom() <= view.getHeight();
      MP_CHECK(inside, "Fit: every cell inside the window");
      MP_CHECK(!f.empty() && f[0].getHeight() > 58, "Fit: two stops are drawn larger than at 100 per cent");
      fitted.keyPressed(juce::KeyPress('-', juce::ModifierKeys::commandModifier, 0));
      MP_CHECK(!fitted.layout().fitToWindow, "a size chosen by hand ends the fit");
    }
    // The program couplers, ticked on the Loading tab and applied by loading
    // the organ again: the organ's own settings are read at that load, and
    // the choice has to survive them as the other Loading choices do.
    MP_CHECK(proc.programCouplerList().empty(), "no program couplers until they are asked for");
    // The bass and melody couplers alone (#1242): only couplers that carry
    // the lowest or the highest key held, kept through a load.
    proc.setBassCouplers(true);
    proc.keepLoadingChoiceForSession();
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads with the bass couplers");
    const auto onlyBassMelody = [&proc] {
      for (const auto& c : proc.programCouplerList())
        if (c.extreme == 0) return false;
      return true;
    };
    MP_CHECK(!proc.programCouplerList().empty() && onlyBassMelody(),
             "the bass and melody couplers, and no pair coupler: " +
                 std::to_string(proc.programCouplerList().size()));
    proc.setBassCouplers(false);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads without them");
    MP_CHECK(proc.programCouplerList().empty(), "turned off, the bass couplers are gone after the load");
    proc.setProgramCouplers(true);
    proc.keepLoadingChoiceForSession();
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads again");
    MP_CHECK(!proc.programCouplerList().empty(),
             "the program couplers are there after the load: " +
                 std::to_string(proc.programCouplerList().size()));
    // Organ > Extra couplers changes the setting and loads again, with the
    // Loading choice above still kept: the new value has to win over it.
    proc.setProgramCouplers(false);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads again without them");
    MP_CHECK(!proc.programCouplers() && proc.programCouplerList().empty(),
             "turned off from the menu, the program couplers stay off after the load");
    proc.setProgramCouplers(true);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads again with them");
    MP_CHECK(proc.programCouplers() && !proc.programCouplerList().empty(),
             "turned on from the menu, the program couplers are there after the load");
    proc.releaseResources();
    root.deleteRecursively();
  }
};
static PanelsTest g_panels;

// A panel of an organ drawn as Bethesda is (#314): each coupler drawn twice,
// on two custom pages, and itself nowhere; a stop's knob drawn as a copy;
// names with categories in front; more pistons declared than drawn.
class PanelCopiesTest final : public mp::test::Test {
public:
  PanelCopiesTest() : Test("functional.ui.panel-copies", Category::Functional) {}
  void run() override {
    auto sw = [](int id, const char* name, bool drawn) {
      return "<Switch><SwitchID>" + std::to_string(id) + "</SwitchID><Name>" + name +
             "</Name><Latching>Y</Latching><Clickable>" + (drawn ? "Y" : "N") + "</Clickable>" +
             (drawn ? "<Disp_ImageSetInstanceID>" + std::to_string(id) + "</Disp_ImageSetInstanceID>" : std::string()) +
             "</Switch>";
    };
    auto both = [](int a, int b) {
      std::string out;
      for (auto [from, to] : {std::pair{a, b}, std::pair{b, a}})
        out += "<SwitchLinkage><SourceSwitchID>" + std::to_string(from) + "</SourceSwitchID><DestSwitchID>" +
               std::to_string(to) + "</DestSwitchID><SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged>"
               "<EngageLinkActionCode>1</EngageLinkActionCode><DisengageLinkActionCode>2</DisengageLinkActionCode>"
               "</SwitchLinkage>";
      return out;
    };
    const std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_UniqueOrganID>314</Identification_UniqueOrganID>"
        "<Identification_Name>Copies</Identification_Name></_General></ObjectList>"
        "<ObjectList ObjectType=\"Keyboard\"><Keyboard><KeyboardID>1</KeyboardID><Name>Great</Name>"
        "<DefaultInputOutputKeyboardAsgnCode>2</DefaultInputOutputKeyboardAsgnCode>"
        "<Hint_PrimaryAssociatedDivisionID>1</Hint_PrimaryAssociatedDivisionID></Keyboard></ObjectList>"
        "<ObjectList ObjectType=\"Division\"><Division><DivisionID>1</DivisionID><Name>Great</Name></Division></ObjectList>"
        "<ObjectList ObjectType=\"KeyAction\"><KeyAction><SourceKeyboardID>1</SourceKeyboardID>"
        "<DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>1</DestDivisionID>"
        "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumberIncrement>12</MIDINoteNumberIncrement>"
        "<ConditionSwitchID>1006</ConditionSwitchID></KeyAction></ObjectList>"
        "<ObjectList ObjectType=\"Switch\">" +
        sw(1006, "Coupler: Great 4", false) + sw(10266, "CustPg1_Coupler 1006", true) +
        sw(10267, "CustPg2_Coupler 1006", true) + sw(12, "StopNode_2224", false) + sw(2224, "Stop: Grt: Principal 8", false) +
        sw(10133, "CustPg1_Stop 2224", true) + sw(501, "Comb piston: General 01", true) +
        sw(502, "Comb piston: General 02", false) +
        "</ObjectList><ObjectList ObjectType=\"SwitchLinkage\">" + both(10266, 1006) + both(10267, 1006) +
        both(10133, 2224) +
        "<SwitchLinkage><SourceSwitchID>2224</SourceSwitchID><DestSwitchID>12</DestSwitchID>"
        "<SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged><EngageLinkActionCode>1</EngageLinkActionCode>"
        "<DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>"
        "</ObjectList><ObjectList ObjectType=\"Stop\"><Stop><StopID>1</StopID><Name>Stop: Grt: Principal 8</Name>"
        "<DivisionID>1</DivisionID><ControllingSwitchID>12</ControllingSwitchID></Stop></ObjectList>"
        "<ObjectList ObjectType=\"Combination\">"
        "<Combination><CombinationID>101</CombinationID><Name>General 01</Name><CombinationTypeCode>101</CombinationTypeCode>"
        "<ActivatingSwitchID>501</ActivatingSwitchID></Combination>"
        "<Combination><CombinationID>102</CombinationID><Name>General 02</Name><CombinationTypeCode>102</CombinationTypeCode>"
        "<ActivatingSwitchID>502</ActivatingSwitchID></Combination>"
        "</ObjectList></Hauptwerk>";
    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-panel-copies");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File file = dir.getChildFile("copies.Organ_Hauptwerk_xml");
    file.replaceWithText(juce::String::fromUTF8(odf.c_str()));
    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(file);
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      std::vector<std::string> great, pistons;
      for (const auto& s : mp::ui::panelSections(proc))
        for (const auto& e : s.elements) {
          const std::string label = e.name + (e.footage.empty() ? "" : " " + e.footage);
          (s.kind == mp::ui::PanelSection::Kind::Presets ? pistons : great).push_back(label);
        }
      auto count = [&](const std::string& label) { return std::count(great.begin(), great.end(), label); };
      std::string all;
      for (const auto& g : great) all += " [" + g + "]";
      MP_CHECK(count("Great 4") == 1, "the coupler drawn twice is one button, named as the organ names it:" + all);
      MP_CHECK(count("Principal 8") == 1, "the stop is named without its categories, once:" + all);
      MP_CHECK(all.find("CustPg") == std::string::npos, "and no copy shows its internal name:" + all);
      MP_CHECK(pistons.size() == 1 && pistons[0] == "General 01",
               "of two generals declared, the one drawn is listed: " + std::to_string(pistons.size()));
      settings.deleteFile();
    }
    dir.deleteRecursively();
  }
};
static PanelCopiesTest g_panelCopies;

// A drawn knob that opens a pipe's pallet of its own, a blower or a
// Zimbelstern, is a button in Other (#518). A stop's knob drawn again on
// another page under the organ's number or the page's name is not, and a
// blower drawn twice is one button.
class PanelOwnPipesTest final : public mp::test::Test {
public:
  PanelOwnPipesTest() : Test("functional.ui.panel-own-pipes", Category::Functional) {}
  void run() override {
    auto sw = [](int id, const char* name, bool drawn) {
      return "<Switch><SwitchID>" + std::to_string(id) + "</SwitchID><Name>" + name +
             "</Name><Latching>Y</Latching><Clickable>" + (drawn ? "Y" : "N") + "</Clickable>" +
             (drawn ? "<Disp_ImageSetInstanceID>" + std::to_string(id) + "</Disp_ImageSetInstanceID>" : std::string()) +
             "</Switch>";
    };
    auto link = [](int from, int to) {
      return "<SwitchLinkage><SourceSwitchID>" + std::to_string(from) + "</SourceSwitchID><DestSwitchID>" +
             std::to_string(to) + "</DestSwitchID><SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged>"
             "<EngageLinkActionCode>1</EngageLinkActionCode><DisengageLinkActionCode>2</DisengageLinkActionCode>"
             "</SwitchLinkage>";
    };
    auto pipe = [](int id, int rank, int pallet) {
      return "<Pipe_SoundEngine01><PipeID>" + std::to_string(id) + "</PipeID><RankID>" + std::to_string(rank) +
             "</RankID>"
             "<ControllingPalletSwitchID>" + std::to_string(pallet) + "</ControllingPalletSwitchID>"
             "<NormalMIDINoteNumber>" + std::to_string(id % 100) + "</NormalMIDINoteNumber></Pipe_SoundEngine01>";
    };
    const std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_UniqueOrganID>315</Identification_UniqueOrganID>"
        "<Identification_Name>Own pipes</Identification_Name></_General></ObjectList>"
        "<ObjectList ObjectType=\"Keyboard\"><Keyboard><KeyboardID>1</KeyboardID><Name>Great</Name>"
        "<DefaultInputOutputKeyboardAsgnCode>2</DefaultInputOutputKeyboardAsgnCode>"
        "<Hint_PrimaryAssociatedDivisionID>1</Hint_PrimaryAssociatedDivisionID></Keyboard></ObjectList>"
        "<ObjectList ObjectType=\"Division\"><Division><DivisionID>1</DivisionID><Name>Great</Name></Division></ObjectList>"
        "<ObjectList ObjectType=\"Switch\">" +
        sw(2224, "Principal 8", true) + sw(2225, "Principal 8 sounds", false) + sw(700, "Blower", true) +
        sw(702, "Blower (Tab 2)", true) + sw(701, "Blower noise", false) + sw(800, "11. Principal 8 (Tab 2)", true) +
        sw(801, "Principal 8 action", false) + sw(900, "Montre 16 (Stop Screen)", true) +
        sw(901, "Montre 16 action", false) +
        "</ObjectList><ObjectList ObjectType=\"SwitchLinkage\">" + link(700, 701) + link(702, 701) + link(800, 801) +
        link(2224, 2225) + link(2224, 801) + link(900, 901) +
        "</ObjectList><ObjectList ObjectType=\"Stop\"><Stop><StopID>1</StopID><Name>Principal 8</Name>"
        "<DivisionID>1</DivisionID><ControllingSwitchID>2225</ControllingSwitchID></Stop></ObjectList>"
        "<ObjectList ObjectType=\"Rank\"><Rank><RankID>2</RankID><Name>Blower</Name></Rank>"
        "<Rank><RankID>3</RankID><Name>Stop action</Name></Rank></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\">" + pipe(236, 2, 701) + pipe(237, 3, 801) + pipe(238, 3, 901) +
        "</ObjectList></Hauptwerk>";
    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-panel-own-pipes");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File file = dir.getChildFile("own-pipes.Organ_Hauptwerk_xml");
    file.replaceWithText(juce::String::fromUTF8(odf.c_str()));
    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(file);
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      std::vector<std::string> labels;
      for (const auto& s : mp::ui::panelSections(proc))
        for (const auto& e : s.elements) labels.push_back(e.name + (e.footage.empty() ? "" : " " + e.footage));
      std::string all;
      for (const auto& l : labels) all += " [" + l + "]";
      auto count = [&](const std::string& part) {
        return std::count_if(labels.begin(), labels.end(),
                             [&](const std::string& l) { return l.find(part) != std::string::npos; });
      };
      MP_CHECK(count("Blower") == 1, "the blower drawn twice is one button:" + all);
      MP_CHECK(count("11.") == 0 && count("Principal 8 (") == 0,
               "the stop's copy on another page is no second button:" + all);
      MP_CHECK(count("Montre") == 0, "a knob that only clicks a stop action is no button:" + all);
      settings.deleteFile();
    }
    dir.deleteRecursively();
  }
};
static PanelOwnPipesTest g_panelOwnPipes;

// The Log tab's checks, the text a phone or tablet player sends with a report
// (#197): the folders Masterpiece writes to, the audio, the organ.
class DiagnosticsReportTest final : public mp::test::Test {
public:
  DiagnosticsReportTest() : Test("functional.ui.diagnostics-report", Category::Functional) {}
  void run() override {
    mp::MasterpieceProcessor proc;
    const auto text = mp::ui::diagnosticsReport(proc);
    MP_CHECK(text.contains("Settings folder: ") && text.contains("Sample cache: ") &&
                 text.contains("Temporary folder: "),
             "each folder Masterpiece writes to is checked");
    MP_CHECK(!text.contains("CANNOT be written"),
             "and each can be written here: " + text.toStdString());
    MP_CHECK(text.contains("No organ is loaded"), "no organ is said plainly");
    MP_CHECK(text.contains("Audio: ") && text.contains("MIDI inputs: ") &&
                 text.contains("Impulse response: none"),
             "audio, MIDI and the room are reported");
  }
};
static DiagnosticsReportTest g_diagnosticsReport;

// Log types switched on one by one in Diagnostics, off by default, each in
// the report (#1423).
class LogTypesTest final : public mp::test::Test {
public:
  LogTypesTest() : Test("functional.diagnostics.log-types", Category::Functional) {}
  void run() override {
    using T = mp::MasterpieceProcessor::LogType;
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    bool anyOn = false;
    for (int t = 0; t < static_cast<int>(T::Count); ++t) anyOn = anyOn || proc.logType(static_cast<T>(t));
    MP_CHECK(!anyOn, "every log type is off by default");
    MP_CHECK(proc.writeLogTypes() == 0, "and none writes a line");
    proc.setLogType(T::Voices, true);
    proc.setLogType(T::DiskStreaming, true);
    MP_CHECK(proc.logType(T::Voices) && proc.logType(T::DiskStreaming) && !proc.logType(T::Memory),
             "a type goes on alone");
    MP_CHECK(proc.writeLogTypes() == 2, "each type on writes its line, the others none");
    MP_CHECK(proc.logTypeLine(T::DiskStreaming).contains("underruns"), "disk streaming counts underruns");
    MP_CHECK(proc.logTypeLine(T::AudioBlocks).contains("late"), "audio blocks count late ones");
    proc.setLogType(T::Midi, true);
    MP_CHECK(proc.midiLogging(), "MIDI is the MIDI log");
    proc.setLogType(T::Midi, false);
    MP_CHECK(!proc.midiLogging(), "and goes off with it");
    const auto text = mp::ui::diagnosticsReport(proc);
    for (const char* name : {"Audio blocks", "Render threads", "Voices", "Compression", "Disk streaming", "MIDI",
                             "Memory"})
      MP_CHECK(text.contains(juce::String("Log ") + name + ": "), std::string("the report has ") + name);
    proc.setLogType(T::Voices, false);
    proc.setLogType(T::DiskStreaming, false);
  }
};
static LogTypesTest g_logTypes;

// Version 3 of the format named a definition "Name.Organ.Hauptwerk.xml", dots
// where later versions use underscores (Wildervank). It is offered beside the
// others.
class OlderDefinitionNamesTest final : public mp::test::Test {
public:
  OlderDefinitionNamesTest() : Test("functional.files.older-definition-names", Category::Functional) {}
  void run() override {
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-older-names");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto older = dir.getChildFile("Wildervank.Organ.Hauptwerk.xml");
    const auto newer = dir.getChildFile("Veendam.Organ_Hauptwerk_xml");
    older.replaceWithText("<Hauptwerk/>");
    newer.replaceWithText("<Hauptwerk/>");
    dir.getChildFile("PackageID001161.InstallationPackageDefinition.Hauptwerk.xml").replaceWithText("<x/>");
    const auto found = mp::MasterpieceProcessor::organVersions(newer);
    MP_CHECK(found.contains(older) && found.contains(newer) && found.size() == 2,
             "the older spelling is listed, a package's own file is not: " + std::to_string(found.size()));
    dir.deleteRecursively();
  }
};
static OlderDefinitionNamesTest g_olderDefinitionNames;

// Version 3 also wrote its table names in lower case (Cembalo Mietke:
// "_general", "keyboard"). The tables are read all the same.
class LowerCaseTablesTest final : public mp::test::Test {
public:
  LowerCaseTablesTest() : Test("functional.odf.lower-case-tables", Category::Functional) {}
  void run() override {
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(
                 "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\" FileFormatVersion=\"3.00\">"
                 "<ObjectList ObjectType=\"_general\"><_general>"
                 "<Identification_UniqueOrganID>377</Identification_UniqueOrganID>"
                 "<Identification_Name>Lower</Identification_Name>"
                 "</_general></ObjectList>"
                 "<ObjectList ObjectType=\"keyboard\"><keyboard>"
                 "<KeyboardID>2</KeyboardID><Name>Upper</Name>"
                 "</keyboard></ObjectList>"
                 "</Hauptwerk>",
                 "Lower.Organ.Hauptwerk.xml", o, m, d),
             "a definition with lower-case table names loads: " +
                 (d.errors.empty() ? std::string() : d.errors.front()));
    MP_CHECK(m.keyboards.size() == 1, "and its keyboard table is read");
    MP_CHECK(m.unknownTables.empty(), "no table of it is taken for an unknown one");
  }
};
static LowerCaseTablesTest g_lowerCaseTables;
#endif  // MP_TEST_HAS_AUDIO

// A three-way drawstop's levels, as Azzio wires its Sesquialtera (#285): a
// rank's level is a perspective slider times a ramp; the ramp is fed by a
// delay control while the wind model runs and by constants otherwise. The
// delay moves; the constants must not hold the ramp where they left it. And
// operation 7 is a product kept in range.
class ConditionalLinkTest final : public mp::test::Test {
public:
  ConditionalLinkTest() : Test("functional.control.conditional-links", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    auto control = [&](mp::Id id, int def) {
      mp::ContinuousControl c;
      c.controlId = id;
      c.defaultValue = def;
      c.clickable = false;
      m.continuousControls[id] = c;
    };
    control(11, 127);  // perspective level
    control(22, 0);    // constant: off
    control(92, 0);    // the delay, driven by the wind
    control(192, 127); // the ramp
    control(13, 0);    // the rank's level
    auto link = [&](mp::Id src, mp::Id dst, mp::Id cond, bool when) {
      mp::ContinuousControlLinkage l;
      l.sourceControlId = src;
      l.destControlId = dst;
      l.conditionSwitchId = cond;
      l.conditionWhenEngaged = when;
      m.controlLinkages.push_back(l);
    };
    link(92, 192, 48, true);   // while the wind model runs
    link(22, 192, 50, false);  // while the no-wind fallback is off
    mp::ContinuousControlDoubleLinkage d;
    d.destControlId = 13;
    d.firstControlId = 11;
    d.secondControlId = 192;
    d.operationCode = 7;
    m.controlDoubleLinkages.push_back(d);

    mp::ContinuousControlBank bank;
    bank.reset(m);
    const std::unordered_set<mp::Id> windOn{48};
    bank.propagate(0, &windOn);
    MP_CHECK(bank.value(192) == 0, "at rest the ramp is closed: " + std::to_string(bank.value(192)));
    bank.setValue(92, 127);
    bank.propagate(0, &windOn);
    MP_CHECK(bank.value(192) == 127, "the delay opens it, the constant does not hold it shut: " +
                                         std::to_string(bank.value(192)));
    MP_CHECK(bank.value(13) == 127, "operation 7: 127 x 127 / 127 = 127, got " + std::to_string(bank.value(13)));
    bank.setValue(92, 64);
    bank.propagate(0, &windOn);
    MP_CHECK(bank.value(13) == 64, "half the ramp is half the level: " + std::to_string(bank.value(13)));
    bank.setValue(11, 0);
    bank.propagate(0, &windOn);
    MP_CHECK(bank.value(13) == 0, "and a perspective at nothing silences it");
  }
};
static ConditionalLinkTest g_conditionalLinks;

// Azzio's three-way Sesquialtera knob, wired as the set wires it (#546): two
// clickable halves, 6 (right, halfway) and 7 (left, fully out), that exclude
// each other with 2/7 wires, three state switches (off 21, middle 22, on 23)
// and the hidden "on in any variant" switch 26 that draws both stops. Moving
// from halfway to fully out used to ring between switches 7, 23 and 21 until
// the step limit (every turn a stop-action noise, a burst of them), and
// moving back from fully out to halfway was undone as it was made.
class ThreeWayKnobTest final : public mp::test::Test {
public:
  ThreeWayKnobTest() : Test("functional.control.three-way-knob", Category::Functional) {}

  static mp::SwitchLinkage wire(mp::Id from, mp::Id to, bool fromEngaged, mp::Id condition, bool conditionEngaged,
                                int engage, int disengage) {
    mp::SwitchLinkage l;
    l.sourceSwitchId = from;
    l.destSwitchId = to;
    l.sourceWhenEngaged = fromEngaged;
    l.conditionSwitchId = condition;
    l.conditionWhenEngaged = conditionEngaged;
    l.engageAction = engage;
    l.disengageAction = disengage;
    return l;
  }

  void run() override {
    mp::OrganModel m;
    for (mp::Id id : {mp::Id{6}, mp::Id{7}, mp::Id{21}, mp::Id{22}, mp::Id{23}, mp::Id{26}}) {
      mp::Switch sw;
      sw.switchId = id;
      m.switches[id] = sw;
    }
    auto add = [&](mp::SwitchLinkage l) { m.switchLinkages.push_back(l); };
    add(wire(22, 26, true, 0, true, 1, 7));
    add(wire(23, 26, true, 0, true, 1, 7));
    add(wire(6, 22, true, 23, false, 1, 2));
    add(wire(7, 23, true, 0, true, 1, 2));
    add(wire(23, 21, false, 22, false, 1, 2));
    add(wire(21, 26, false, 0, true, 1, 2));
    add(wire(7, 6, true, 0, true, 2, 7));
    add(wire(6, 7, true, 7, true, 2, 7));

    mp::SwitchNetwork net;
    net.reset(m);
    auto state = [&] {
      std::string s;
      for (mp::Id id : {mp::Id{6}, mp::Id{7}, mp::Id{21}, mp::Id{22}, mp::Id{23}, mp::Id{26}})
        s += std::to_string(id) + (net.engaged(id) ? "=on " : "=off ");
      return s;
    };
    auto isOff = [&] {
      return net.engaged(21) && !net.engaged(6) && !net.engaged(7) && !net.engaged(22) && !net.engaged(23) &&
             !net.engaged(26);
    };
    auto isHalf = [&] {
      return net.engaged(6) && net.engaged(22) && net.engaged(26) && !net.engaged(7) && !net.engaged(23) &&
             !net.engaged(21);
    };
    auto isFull = [&] {
      return net.engaged(7) && net.engaged(23) && net.engaged(26) && !net.engaged(6) && !net.engaged(22) &&
             !net.engaged(21);
    };
    auto stopsStayedDrawn = [&] {
      for (const auto& [id, on] : net.lastChanges())
        if (id == 26 && !on) return false;
      return true;
    };

    MP_CHECK(isOff(), "the knob comes up out, stops pushed in: " + state());

    net.set(6, true);
    MP_CHECK(isHalf(), "the right half draws it halfway: " + state());

    net.set(7, true);
    MP_CHECK(isFull(), "the left half from halfway draws it fully out: " + state());
    MP_CHECK(!net.lastChangeRanAway(), "and the wiring settles");
    MP_CHECK(net.lastChanges().size() < 16, "in a few moves, not a ringing one: " +
                                                std::to_string(net.lastChanges().size()));
    MP_CHECK(stopsStayedDrawn(), "with the stops drawn throughout");

    net.set(6, true);
    MP_CHECK(isHalf(), "the right half from fully out brings it back to halfway: " + state());
    MP_CHECK(!net.lastChangeRanAway(), "settled");

    net.set(7, true);
    MP_CHECK(isFull(), "and out again: " + state());

    net.set(7, false);
    MP_CHECK(isOff(), "the left half pushed in, from fully out, pushes the knob in: " + state());

    net.set(6, true);
    MP_CHECK(isHalf(), "halfway again: " + state());
    net.set(6, false);
    MP_CHECK(isOff(), "the right half pushed in, from halfway, pushes the knob in: " + state());

    // The rule behind it: a wire that pushes its destination in has nothing
    // to take back when it lets go.
    {
      mp::OrganModel p;
      for (mp::Id id : {mp::Id{1}, mp::Id{2}}) {
        mp::Switch sw;
        sw.switchId = id;
        p.switches[id] = sw;
      }
      p.switchLinkages.push_back(wire(1, 2, true, 0, true, 2, 7));
      mp::SwitchNetwork one;
      one.reset(p);
      one.set(2, true);
      one.set(1, true);
      MP_CHECK(!one.engaged(2), "a 2/7 wire pushes its destination in when its source is drawn");
      one.set(2, true);
      one.set(1, false);
      MP_CHECK(one.engaged(2), "and leaves it where the player put it when the source lets go");
    }
  }
};
static ThreeWayKnobTest g_threeWayKnob;

// A wind gauge's reading between two steps reaches the linkages that read it
// (#546). Azzio's delay chamber reports 63.5 at rest and 65.5 at its 4 inch
// working pressure; the ramp built on it, (gauge - 63.5) * 63.5, has to run
// from nothing to a full 127, and its inverse from 127 to nothing, as the
// chamber fills. Read in whole steps the top of the ramp was 95 of 127, and
// the knob drawn halfway still sounded its second rank at 32/127.
class GaugeReadingTest final : public mp::test::Test {
public:
  GaugeReadingTest() : Test("functional.control.gauge-reading", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    auto control = [&](mp::Id id, int def) {
      mp::ContinuousControl c;
      c.controlId = id;
      c.defaultValue = def;
      c.clickable = false;
      m.continuousControls[id] = c;
    };
    control(91, 63);  // the gauge
    control(92, 0);   // the ramp
    control(93, 127); // its inverse
    mp::ContinuousControlLinkage ramp;
    ramp.sourceControlId = 91;
    ramp.destControlId = 92;
    ramp.increment = -63.5;
    ramp.coefficient = 63.5;
    m.controlLinkages.push_back(ramp);
    mp::ContinuousControlLinkage inverse;
    inverse.sourceControlId = 92;
    inverse.destControlId = 93;
    inverse.invert = true;
    m.controlLinkages.push_back(inverse);

    mp::ContinuousControlBank bank;
    bank.reset(m);
    bank.setExact(91, 63.5);
    bank.propagate();
    MP_CHECK(bank.value(91) == 63, "an exact half rounds down on the gauge: " + std::to_string(bank.value(91)));
    MP_CHECK(bank.value(92) == 0 && bank.value(93) == 127,
             "at rest the ramp is closed and its inverse open: " + std::to_string(bank.value(92)) + " / " +
                 std::to_string(bank.value(93)));
    bank.setExact(91, 64.5);
    bank.propagate();
    MP_CHECK(bank.value(91) == 64, "a pressure of 2 inches reads step 64");
    MP_CHECK(bank.value(92) == 64, "and opens the ramp half way: " + std::to_string(bank.value(92)));
    bank.setExact(91, 65.5);
    bank.propagate();
    MP_CHECK(bank.value(91) == 65, "the working pressure reads step 65 on the gauge");
    MP_CHECK(bank.value(92) == 127 && bank.value(93) == 0,
             "and opens the ramp fully, closing its inverse: " + std::to_string(bank.value(92)) + " / " +
                 std::to_string(bank.value(93)));
    bank.setValue(91, 65);
    bank.propagate();
    MP_CHECK(bank.value(92) == 95, "a whole step is read as the step: " + std::to_string(bank.value(92)));
  }
};
static GaugeReadingTest g_gaugeReading;

#ifdef MP_TEST_HAS_AUDIO
// Two stops on one switch (#285): Azzio's Sesquialtera draws both of its stops
// from one hidden switch. Kept one stop per switch, the second overwrote the
// first, and that switch moved only one of them.
class SharedStopSwitchTest final : public mp::test::Test {
public:
  SharedStopSwitchTest() : Test("functional.control.shared-stop-switch", Category::Functional) {}
  void run() override {
    const juce::File fixture(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    juce::String xml = fixture.loadFileAsString();
    xml = xml.replaceFirstOccurrenceOf(
        "<ObjectList ObjectType=\"Stop\">",
        "<ObjectList ObjectType=\"Stop\"><Stop><StopID>902</StopID><Name>Principal 8 second rank</Name>"
        "<DivisionID>801</DivisionID><ControllingSwitchID>1101</ControllingSwitchID></Stop>");
    xml = xml.replaceFirstOccurrenceOf(
        "<ObjectList ObjectType=\"StopRank\">",
        "<ObjectList ObjectType=\"StopRank\"><StopRank><StopID>902</StopID><RankID>201</RankID>"
        "<MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
        "<NumberOfMappedDivisionInputNodes>1</NumberOfMappedDivisionInputNodes>"
        "<MIDINoteNumIncrementFromDivisionToRank>0</MIDINoteNumIncrementFromDivisionToRank></StopRank>");
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-shared-stop");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto odf = dir.getChildFile("shared.Organ_Hauptwerk_xml");
    odf.replaceWithText(xml);
    mp::MasterpieceProcessor proc;
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the organ loads");
    proc.setSwitchEngaged(1101, true);
    MP_CHECK(proc.stopEngaged(901) && proc.stopEngaged(902), "the switch draws both of its stops");
    proc.setSwitchEngaged(1101, false);
    MP_CHECK(!proc.stopEngaged(901) && !proc.stopEngaged(902), "and pushes both in");
    proc.settingsFileFor(odf).deleteFile();
    dir.deleteRecursively();
  }
};
static SharedStopSwitchTest g_sharedStopSwitch;
#endif

#ifdef MP_TEST_HAS_AUDIO

namespace {

std::string utf8(const juce::String& s) { return std::string(s.toRawUTF8()); }

// The %1, %2 ... a string carries, in order.
juce::String placeholdersOf(const juce::String& s) {
  juce::String out;
  for (int i = 0; i + 1 < s.length(); ++i)
    if (s[i] == '%' && s[i + 1] >= '0' && s[i + 1] <= '9') out << s.substring(i, i + 2);
  return out;
}

juce::String sortedPlaceholders(const juce::String& s) {
  juce::StringArray a;
  const auto p = placeholdersOf(s);
  for (int i = 0; i + 1 < p.length(); i += 2) a.add(p.substring(i, i + 2));
  a.sort(false);
  return a.joinIntoString(",");
}

// The strings inside every TRANS("...") in a source file, with a literal split
// over several lines joined, as the compiler joins it.
std::vector<juce::String> transStringsIn(const juce::File& f) {
  std::vector<juce::String> out;
  // Read as bytes: a juce::String finds a character by walking from its start.
  const std::string text = f.loadFileAsString().toStdString();
  const size_t n = text.size();
  size_t from = 0;
  for (;;) {
    const size_t at = text.find("TRANS(", from);
    if (at == std::string::npos) break;
    from = at + 6;
    if (at > 0 && (std::isalnum(static_cast<unsigned char>(text[at - 1])) != 0 || text[at - 1] == '_')) continue;
    const size_t lineBreak = text.rfind('\n', at);
    const size_t lineStart = lineBreak == std::string::npos ? 0 : lineBreak + 1;
    if (text.substr(lineStart, at - lineStart).find("//") != std::string::npos) continue;
    std::string key;
    size_t i = from;
    bool any = false;
    for (;;) {
      while (i < n && std::isspace(static_cast<unsigned char>(text[i])) != 0) ++i;
      if (i >= n || text[i] != '"') break;
      ++i;
      while (i < n && text[i] != '"') {
        if (text[i] == '\\' && i + 1 < n) {
          ++i;
          switch (text[i]) {
            case 'n': key += '\n'; break;
            case 't': key += '\t'; break;
            default: key += text[i]; break;
          }
        } else {
          key += text[i];
        }
        ++i;
      }
      ++i;
      any = true;
    }
    if (any) out.push_back(juce::String::fromUTF8(key.c_str(), static_cast<int>(key.size())));
  }
  return out;
}

// Every string the program passes through TRANS(), read from the sources the
// way tools/i18n.py reads them. The sources are the list: nothing generated
// from them is kept in the tree, so two changes that each add a string do not
// collide on a shared file.
juce::StringArray sourceStrings() {
  const juce::File root(MP_TEST_SOURCE_DIR);
  juce::StringArray out;
  for (const char* dir : {"src", "apps"}) {
    juce::Array<juce::File> files;
    root.getChildFile(dir).findChildFiles(files, juce::File::findFiles, true, "*.cpp;*.h;*.mm");
    files.sort();
    for (const auto& f : files)
      for (const auto& s : transStringsIn(f)) out.addIfNotAlreadyThere(s);
  }
  return out;
}

}  // namespace

// The program speaks the player's language (#290). Each language file ships
// inside the program, so each has to read, leave nothing empty, cover every
// string in the sources and hold none the sources no longer have. Fixed with
// tools/i18n.py, which lists what each language lacks.
class LanguageFilesTest final : public mp::test::Test {
public:
  LanguageFilesTest() : Test("functional.i18n.language-files", Category::Functional) {}
  void run() override {
    const auto keys = sourceStrings();
    MP_CHECK(keys.size() > 300, "the sources were scanned");

    const auto languages = mp::availableLanguages();
    for (const char* wanted : {"es", "de", "nl", "pl", "cs", "fr", "it", "pt"}) {
      bool found = false;
      for (const auto& l : languages) found = found || l.code == wanted;
      MP_CHECK(found, std::string(wanted) + " is shipped");
    }

    for (const auto& l : languages) {
      const std::string code = utf8(l.code);
      const auto text = mp::translationText(l.code);
      MP_CHECK(text.isNotEmpty(), code + ": the file is embedded");
      MP_CHECK(!text.startsWithChar(0xfeff), code + ": the file has no byte order mark");
      MP_CHECK(l.name.isNotEmpty() && l.name != l.code, code + ": the file names its language");

      juce::LocalisedStrings file(text, false);
      MP_CHECK(file.getLanguageName() == l.name, code + ": the list shows the name the file gives");
      MP_CHECK(file.getCountryCodes().size() > 0, code + ": the file lists its countries");

      for (const auto& line : juce::StringArray::fromLines(text)) {
        const auto t = line.trim();
        MP_CHECK(!(t.startsWithChar('"') && t.endsWith("= \"\"")), code + ": an empty translation: " + utf8(t));
      }
      for (const auto& key : keys) {
        MP_CHECK(file.getMappings().containsKey(key), code + ": missing: " + utf8(key));
        const auto value = file.getMappings()[key];
        MP_CHECK(value.trim().isNotEmpty(), code + ": empty: " + utf8(key));
        MP_CHECK(sortedPlaceholders(key) == sortedPlaceholders(value),
                 code + ": the placeholders differ: " + utf8(key));
      }
      for (const auto& key : file.getMappings().getAllKeys())
        MP_CHECK(keys.contains(key), code + ": not in the sources: " + utf8(key));
    }
  }
};
static LanguageFilesTest g_languageFiles;

// A language may come in parts: es.txt and any es.<topic>.txt beside it, so
// two changes that each add strings write different files. The parts read as
// one language, the main file first, and only the main file names a language.
class LanguagePartsTest final : public mp::test::Test {
public:
  LanguagePartsTest() : Test("functional.i18n.language-parts", Category::Functional) {}
  void run() override {
    MP_CHECK(mp::languageOfFile("es.txt") == "es", "es.txt is Spanish");
    MP_CHECK(mp::languageOfFile("es.reverb.txt") == "es", "es.reverb.txt is Spanish");
    MP_CHECK(mp::languageOfFile("dir/de.midi-ports.txt") == "de", "a folder in the name is ignored");
    MP_CHECK(mp::isMainLanguageFile("es.txt"), "es.txt is the main file");
    MP_CHECK(!mp::isMainLanguageFile("es.reverb.txt"), "es.reverb.txt is a part");

    const auto joined = mp::joinLanguageFiles(
        "es", {{"es.zz.txt", "\"Late\" = \"Tarde\""},
               {"de.txt", "language: Deutsch\n\"Settings\" = \"Einstellungen\"\n"},
               {"es.aa.txt", "\"Early\" = \"Pronto\"\n"},
               {"es.txt", juce::String::fromUTF8("language: Espa\xc3\xb1ol\ncountries: es\n\"Settings\" = \"Ajustes\"\n")}});
    MP_CHECK(joined.startsWith("language:"), "the main file comes first");
    MP_CHECK(joined.indexOf("Pronto") < joined.indexOf("Tarde"), "the parts follow in name order");
    MP_CHECK(!joined.contains("Einstellungen"), "another language is left out");
    juce::LocalisedStrings file(joined, false);
    MP_CHECK(file.getLanguageName() == juce::String::fromUTF8("Espa\xc3\xb1ol"), "the language keeps its name");
    MP_CHECK(file.translate("Settings") == "Ajustes" && file.translate("Early") == "Pronto" &&
                 file.translate("Late") == "Tarde",
             "every part's strings are read, a part without a final newline too");

    for (const auto& l : mp::availableLanguages())
      MP_CHECK(!l.code.containsChar('.'), "a part is never listed as a language: " + utf8(l.code));
  }
};
static LanguagePartsTest g_languageParts;

// Choosing a language makes TRANS() answer in it, a string the file lacks stays
// English, and a placeholder survives the trip.
class ChooseLanguageTest final : public mp::test::Test {
public:
  ChooseLanguageTest() : Test("functional.i18n.choose-language", Category::Functional) {}
  void run() override {
    MP_CHECK(mp::applyLanguage("en") == "en", "English is always available");
    MP_CHECK(TRANS("Settings") == "Settings", "English is the text in the code");

    MP_CHECK(mp::applyLanguage("es") == "es", "Spanish is chosen");
    MP_CHECK(TRANS("Settings") == juce::String::fromUTF8("Ajustes"), "Settings in Spanish");
    MP_CHECK(TRANS("Frame %1 of %2").replace("%1", "3").replace("%2", "12") == "Paso 3 de 12",
             "a placeholder string reads correctly with numbers put in");
    MP_CHECK(TRANS("A sentence no file has") == "A sentence no file has", "an untranslated string stays English");

    MP_CHECK(mp::applyLanguage("de") == "de", "German is chosen");
    MP_CHECK(TRANS("Settings") == juce::String::fromUTF8("Einstellungen"), "Settings in German");
    MP_CHECK(TRANS("Frame %1 of %2").replace("%1", "3").replace("%2", "12") == "Schritt 3 von 12",
             "the German word order is the file's own");

    struct Expected { const char* code; const char* settings; const char* frame; };
    const Expected others[] = {
        {"nl", "Instellingen", "Stap 3 van 12"},
        {"pl", "Ustawienia", "Krok 3 z 12"},
        {"cs", "Nastavení", "Krok 3 z 12"},
        {"fr", "Réglages", "Pas 3 sur 12"},
        {"it", "Impostazioni", "Passo 3 di 12"},
        {"pt", "Configurações", "Passo 3 de 12"},
    };
    for (const auto& e : others) {
      MP_CHECK(mp::applyLanguage(e.code) == e.code, std::string(e.code) + " is chosen");
      MP_CHECK(TRANS("Settings") == juce::String::fromUTF8(e.settings), std::string(e.code) + ": Settings");
      MP_CHECK(TRANS("Frame %1 of %2").replace("%1", "3").replace("%2", "12") == juce::String::fromUTF8(e.frame),
               std::string(e.code) + ": the frame label");
    }

    MP_CHECK(mp::applyLanguage("DE") == "de", "a code is taken in any case");
    MP_CHECK(mp::applyLanguage("xx") == "en", "a language with no file is English");
    MP_CHECK(TRANS("Settings") == "Settings", "and speaks English");

    const auto system = mp::applyLanguage("");
    MP_CHECK(system == mp::systemLanguageCode(), "an empty choice follows the system");
    mp::applyLanguage("en");
  }
};
static ChooseLanguageTest g_chooseLanguage;
#endif
