// The organ's own pitch where the definition does not state it (mattrixed,
// #1271). Alessandria states no AudioEngine_BasePitchHz and its A pipes are
// recorded at 448 Hz: taken as 440, "the organ's own" was called 440 while it
// sounded at 448, and choosing 440 changed nothing. Now it is read from the
// A pipes' recorded pitch; a stated base pitch is kept as stated.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace {

using mp::test::Category;

// One rank: A pipes over four octaves and a C, recorded at A = `recordedA`.
juce::File writeOrgan(const juce::File& root, double recordedA, bool statePitch) {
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
      tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 448.0 * i / 48000.0)));
    w->writeFromAudioSampleBuffer(tone, 0, 48000);
  }
  juce::String samples, pipes, layers, attacks;
  const int notes[] = {45, 57, 60, 69, 81};
  int k = 0;
  for (const int note : notes) {
    const juce::String n(k++);
    const double hz = recordedA * std::pow(2.0, (note - 69) / 12.0);
    samples << "<Sample><SampleID>10" << n << "</SampleID><InstallationPackageID>1</InstallationPackageID>"
            << "<SampleFilename>tone.wav</SampleFilename><Pitch_SpecificationMethodCode>4</Pitch_SpecificationMethodCode>"
            << "<Pitch_ExactSamplePitch>" << juce::String(hz, 3) << "</Pitch_ExactSamplePitch></Sample>";
    pipes << "<Pipe_SoundEngine01><PipeID>30" << n << "</PipeID><RankID>201</RankID><NormalMIDINoteNumber>" << note
          << "</NormalMIDINoteNumber></Pipe_SoundEngine01>";
    layers << "<Pipe_SoundEngine01_Layer><LayerID>40" << n << "</LayerID><PipeID>30" << n
           << "</PipeID></Pipe_SoundEngine01_Layer>";
    attacks << "<Pipe_SoundEngine01_AttackSample><UniqueID>50" << n << "</UniqueID><LayerID>40" << n
            << "</LayerID><SampleID>10" << n << "</SampleID></Pipe_SoundEngine01_AttackSample>";
  }
  const auto odf = defs.getChildFile("pitch.Organ_Hauptwerk_xml");
  odf.replaceWithText(
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
      "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Own pitch</Identification_Name>"
      "<Identification_UniqueOrganID>1271</Identification_UniqueOrganID>" +
      juce::String(statePitch ? "<AudioEngine_BasePitchHz>440</AudioEngine_BasePitchHz>" : "") +
      "</_General></ObjectList>"
      "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
      "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
      "<ObjectList ObjectType=\"Sample\">" + samples + "</ObjectList>"
      "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>Principale 8</Name></Rank></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01\">" + pipes + "</ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">" + layers + "</ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">" + attacks + "</ObjectList>"
      "<ObjectList ObjectType=\"Keyboard\">"
      "<Keyboard><KeyboardID>701</KeyboardID><Name>I</Name><DefaultInputOutputKeyboardAsgnCode>1</DefaultInputOutputKeyboardAsgnCode>"
      "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>"
      "</ObjectList><ObjectList ObjectType=\"Division\"><Division><DivisionID>801</DivisionID><Name>GO</Name></Division></ObjectList>"
      "<ObjectList ObjectType=\"KeyAction\">"
      "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>801</DestDivisionID>"
      "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>"
      "</ObjectList><ObjectList ObjectType=\"Stop\">"
      "<Stop><StopID>901</StopID><Name>Principale 8</Name><DivisionID>801</DivisionID><ControllingSwitchID>1101</ControllingSwitchID></Stop>"
      "</ObjectList><ObjectList ObjectType=\"StopRank\">"
      "<StopRank><StopID>901</StopID><RankID>201</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
      "<NumberOfMappedDivisionInputNodes>61</NumberOfMappedDivisionInputNodes></StopRank>"
      "</ObjectList><ObjectList ObjectType=\"Switch\">"
      "<Switch><SwitchID>1101</SwitchID><Name>Principale 8</Name><Latching>Y</Latching></Switch>"
      "</ObjectList></Hauptwerk>");
  return odf;
}

class OwnPitchTest final : public mp::test::Test {
public:
  OwnPitchTest() : Test("functional.tuning.own-pitch", Category::Functional) {}
  void run() override {
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-own-pitch");
    struct Case {
      double recordedA;
      bool stated;
      double expected;
      const char* what;
    };
    const Case cases[] = {
        {448.0, false, 448.0, "no base pitch stated, recorded at 448: the organ's own is 448"},
        {440.0, false, 440.0, "no base pitch stated, recorded at 440: 440"},
        {448.0, true, 440.0, "a stated 440 is kept as stated"},
    };
    for (const auto& c : cases) {
      const juce::File odf = writeOrgan(root, c.recordedA, c.stated);
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(odf);
      settings.deleteFile();
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, std::string("the organ loads: ") + c.what);
      MP_CHECK(std::abs(proc.nativePitchHz() - c.expected) < 0.15,
               std::string(c.what) + ", got " + std::to_string(proc.nativePitchHz()));
      if (!c.stated && c.recordedA == 448.0) {
        MP_CHECK(std::abs(proc.masterPitchHz() - 448.0) < 0.15, "and it plays there until another is chosen");
        proc.setMasterPitchHz(440.0);
        MP_CHECK(std::abs(proc.masterPitchHz() - 440.0) < 0.01, "440 chosen is 440, below the organ's own");
        proc.setMasterPitchHz(0.0);
      }
      settings.deleteFile();
    }
    root.deleteRecursively();
  }
};
static OwnPitchTest g_ownPitch;

// A GrandOrgue organ states no pitch; its samples do (#1801). Onderhorst, at
// 411.6 Hz, was called 440, and 415 played it a semitone lower.
class GrandOrgueOwnPitchTest final : public mp::test::Test {
public:
  GrandOrgueOwnPitchTest() : Test("functional.tuning.own-pitch-grandorgue", Category::Functional) {}

  // Three octaves of pipes, each a tone at its note with A at `recordedA`, the files' notes saying so.
  static juce::File write(const juce::File& root, double recordedA) {
    root.deleteRecursively();
    root.createDirectory();
    const double off = 12.0 * std::log2(recordedA / 440.0);
    juce::String pipes;
    for (int i = 0; i < 37; ++i) {
      const int key = 45 + i;
      const double note = key + off, hz = 440.0 * std::pow(2.0, (note - 69.0) / 12.0);
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::FileOutputStream> os(root.getChildFile("p" + juce::String(key) + ".wav").createOutputStream());
      juce::StringPairArray meta;
      const int whole = static_cast<int>(std::floor(note));
      meta.set("MidiUnityNote", juce::String(whole));
      meta.set("MidiPitchFraction", juce::String(static_cast<int>(static_cast<juce::uint32>((note - whole) * 4294967295.0))));
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", "1000");
      meta.set("Loop0End", "23000");
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 24, meta, 0));
      juce::AudioBuffer<float> tone(1, 24000);
      for (int n = 0; n < 24000; ++n)
        tone.setSample(0, n, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265358979 * hz * n / 48000.0)));
      w->writeFromAudioSampleBuffer(tone, 0, 24000);
      pipes << "Pipe" << juce::String(i + 1).paddedLeft('0', 3) << "=p" << key << ".wav\n";
    }
    const auto odf = root.getChildFile("own.organ");
    odf.replaceWithText("[Organ]\nChurchName=Own pitch\nHasPedals=N\nNumberOfManuals=1\nNumberOfWindchestGroups=1\n"
                        "NumberOfPanels=0\nAmplitudeLevel=100\n[WindchestGroup001]\nName=Main\n"
                        "[Manual001]\nName=Great\nNumberOfLogicalKeys=37\nFirstAccessibleKeyMIDINoteNumber=45\n"
                        "FirstAccessibleKeyLogicalKeyNumber=1\nNumberOfAccessibleKeys=37\nNumberOfStops=1\nStop001=1\n"
                        "[Stop001]\nName=Principal 8\nDisplayed=N\nDefaultToEngaged=Y\nNumberOfLogicalPipes=37\n"
                        "NumberOfAccessiblePipes=37\nFirstAccessiblePipeLogicalKeyNumber=1\n"
                        "FirstAccessiblePipeLogicalPipeNumber=1\nWindchestGroup=1\n" + pipes,
                        false, false, "\n");
    return odf;
  }

  // The pitch the A above middle C sounds at, from its zero crossings, before
  // the first loop: the loop is no whole number of cycles.
  static double sounds(mp::MasterpieceProcessor& proc) {
    juce::AudioBuffer<float> buffer(proc.getTotalNumOutputChannels(), 256);
    std::vector<float> out;
    juce::MidiBuffer midi;
    proc.pressKeyDirect(proc.organModel().keyboards.begin()->first, 69, true);
    for (int b = 0; b < 80; ++b) {
      proc.processBlock(buffer, midi);
      if (b >= 10) out.insert(out.end(), buffer.getReadPointer(0), buffer.getReadPointer(0) + 256);
    }
    proc.pressKeyDirect(proc.organModel().keyboards.begin()->first, 69, false);
    for (int b = 0; b < 300; ++b) proc.processBlock(buffer, midi);
    double first = -1.0, last = -1.0;
    int cycles = -1;
    for (size_t i = 1; i < out.size(); ++i)
      if (out[i - 1] < 0.0f && out[i] >= 0.0f) {
        last = static_cast<double>(i - 1) + out[i - 1] / static_cast<double>(out[i - 1] - out[i]);
        if (first < 0.0) first = last;
        ++cycles;
      }
    return cycles > 0 ? 48000.0 * cycles / (last - first) : 0.0;
  }

  void run() override {
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-own-pitch-go");
    for (const double recorded : {411.6, 392.0, 440.0}) {
      const auto odf = write(root, recorded);
      mp::MasterpieceProcessor proc;
      proc.settingsFileFor(odf).deleteFile();
      proc.prepareToPlay(48000.0, 256);
      const auto loaded = proc.loadOrgan(odf, 0, false);
      MP_CHECK(loaded.ok, "the organ loads: " + loaded.error);
      const std::string at = " at " + std::to_string(recorded) + ": ";
      MP_CHECK(std::abs(proc.nativePitchHz() - recorded) < 0.1, "its own pitch" + at + std::to_string(proc.nativePitchHz()));
      const double own = sounds(proc);
      MP_CHECK(std::abs(own - recorded) < 0.3, "it plays as recorded" + at + std::to_string(own));
      proc.setMasterPitchHz(415.0);
      const double chosen = sounds(proc);
      MP_CHECK(std::abs(chosen - 415.0) < 0.3, "415 sounds at 415" + at + std::to_string(chosen));
      proc.settingsFileFor(odf).deleteFile();
    }
    // The same from a package, whose samples are never files on disk.
    {
      write(root, 411.6);
      juce::ZipFile::Builder zip;
      const juce::String index = "[General]\nTitle=Own pitch\nPackageID=1801\nOrganCount=1\nDependencyCount=0\n"
                                 "[Organ000]\nFilename=own.organ\nTitle=Own pitch\n";
      zip.addEntry(new juce::MemoryInputStream(index.toRawUTF8(), index.getNumBytesAsUTF8(), true), 0,
                   "organindex.ini", juce::Time::getCurrentTime());
      for (const auto& f : root.findChildFiles(juce::File::findFiles, false))
        zip.addFile(f, 0, f.getFileName());
      const auto packs = root.getSiblingFile("mp-own-pitch-pack");
      packs.deleteRecursively();
      packs.createDirectory();
      const auto package = packs.getChildFile("own.orgue");
      {
        juce::FileOutputStream os(package);
        zip.writeToStream(os, nullptr);
      }
      root.deleteRecursively();
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      juce::String error;
      const auto odfs = proc.openPackagedOrgan(package, error);
      MP_CHECK(odfs.size() == 1, "the package opens: " + error.toStdString());
      proc.settingsFileFor(odfs[0]).deleteFile();
      MP_CHECK(proc.loadOrgan(odfs[0], 0, false).ok, "its organ loads");
      MP_CHECK(std::abs(proc.nativePitchHz() - 411.6) < 0.1, "its own pitch: " + std::to_string(proc.nativePitchHz()));
      const double own = sounds(proc);
      MP_CHECK(std::abs(own - 411.6) < 0.3, "and it plays as recorded: " + std::to_string(own));
      proc.settingsFileFor(odfs[0]).deleteFile();
      packs.deleteRecursively();
    }
    root.deleteRecursively();
  }
};
static GrandOrgueOwnPitchTest g_grandOrgueOwnPitch;

// A later load takes the notes from the organ's cache: a large organ's A pipes
// are a thousand files, seconds to open at every load. With the files away the
// cache is all there is, and the organ keeps its pitch and plays from it.
class OwnPitchCachedTest final : public mp::test::Test {
public:
  OwnPitchCachedTest() : Test("functional.tuning.own-pitch-cached", Category::Functional) {}
  void run() override {
    const auto temp = juce::File::getSpecialLocation(juce::File::tempDirectory);
    const auto root = temp.getChildFile("mp-own-pitch-cached"), caches = temp.getChildFile("mp-own-pitch-caches");
    const auto suiteCache = mp::MasterpieceProcessor::defaultCacheDirectory();
    caches.deleteRecursively();
    caches.createDirectory();
    mp::MasterpieceProcessor::setCacheDirectoryForTests(caches);
    const auto odf = GrandOrgueOwnPitchTest::write(root, 411.6);
    juce::File settings;
    const auto opens = [&](double pitch, bool cached, const std::string& when) {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, when + ": the organ loads");
      MP_CHECK(std::abs(proc.nativePitchHz() - pitch) < 0.1, when + ": its own pitch is " + std::to_string(proc.nativePitchHz()));
      MP_CHECK((proc.sampleLibrary().cacheBytesRead() > 0) == cached, when + (cached ? ": its cache is taken" : ": its files are read"));
      const double own = GrandOrgueOwnPitchTest::sounds(proc);
      MP_CHECK(std::abs(own - pitch) < 0.3, when + ": it sounds at " + std::to_string(own));
      for (int i = 0; i < 400 && proc.cacheWriting(); ++i) juce::Thread::sleep(10);
      proc.saveSettings();
      settings = proc.settingsFileFor(odf);
    };
    const auto wavs = [&root] { return root.findChildFiles(juce::File::findFiles, false, "*.wav"); };
    const auto cacheFile = [&caches] { return caches.findChildFiles(juce::File::findFiles, false, "*.mpcache"); };
    opens(411.6, false, "first load");
    opens(411.6, true, "later load");
    {
      // A cache whose list of samples is damaged says nothing of their notes: the files do.
      MP_CHECK(cacheFile().size() == 1, "one cache");
      juce::MemoryBlock whole;
      cacheFile()[0].loadFileAsData(whole);
      static_cast<char*>(whole.getData())[whole.getSize() - 40] ^= 1;
      cacheFile()[0].replaceWithData(whole.getData(), whole.getSize());
      opens(411.6, false, "cache damaged");
    }
    // The same names, sizes and times over nothing but zeros: only a load that opens no file still knows the pitch.
    for (const auto& f : wavs()) {
      const std::filesystem::path path(f.getFullPathName().toStdString());
      const auto written = std::filesystem::last_write_time(path);
      const juce::MemoryBlock zeros(static_cast<size_t>(f.getSize()), true);
      MP_CHECK(f.replaceWithData(zeros.getData(), zeros.getSize()), "zeros over the file");
      std::filesystem::last_write_time(path, written);
    }
    opens(411.6, true, "files not opened");
    for (const auto& f : wavs()) f.deleteFile();
    opens(411.6, true, "files away");
    GrandOrgueOwnPitchTest::write(root, 392.0);
    opens(392.0, false, "other files");
    opens(392.0, true, "other files, later load");
    mp::MasterpieceProcessor::setCacheDirectoryForTests(suiteCache);
    settings.deleteFile();
    caches.deleteRecursively();
    root.deleteRecursively();
  }
};
static OwnPitchCachedTest g_ownPitchCached;

// A real set: its own A, and how near its A pipes sound to it.
//   MP_PROBE_ODF=... mp_tests --only probe.own-pitch
class OwnPitchProbe final : public mp::test::Test {
public:
  OwnPitchProbe() : Test("probe.own-pitch", Category::Functional) {}
  void run() override {
    const char* path = std::getenv("MP_PROBE_ODF");
    if (path == nullptr) return;
    const juce::File odf(juce::String::fromUTF8(path));
    const auto data = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-own-pitch-data");
    data.deleteRecursively();
    data.createDirectory();
    mp::setDataFolder(data);
    std::set<mp::Id> others;
    mp::Id rank = 0;
    {
      mp::MasterpieceProcessor pre;
      pre.prepareToPlay(48000.0, 256);
      MP_CHECK(pre.loadOrgan(odf, 0, true).ok, "the definition reads");
      for (const auto& [id, r] : pre.organModel().ranks) {
        others.insert(id);
        if (r.isNoise || r.noiseEffect) continue;
        for (const auto& p : r.pipes)
          if (p.midiNote == 69 && p.basePitch64ftHarmonicNum == 8 && !p.layers.empty() &&
              (rank == 0 || id < rank))
            rank = id;
      }
    }
    if (rank == 0) return;
    others.erase(rank);
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    proc.setExcludedRanks(others);
    proc.overrideCacheMode(mp::SampleLibrary::CacheMode::Off);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "one rank loads");
    std::printf("    %s: own A %.1f Hz\n", odf.getFileName().toRawUTF8(), proc.nativePitchHz());
    const auto& r = proc.organModel().ranks.at(rank);
    for (const auto& p : r.pipes) {
      if (p.midiNote != 69 || p.layers.empty() || p.layers.front().attacks.empty()) continue;
      const auto& s = p.layers.front().attacks.front().sample;
      const double target = proc.nativePitchHz() * std::pow(2.0, p.baseTuningDeviationCents / 1200.0);
      const double file = s.fileMidiNote >= 0.0 ? 440.0 * std::pow(2.0, (s.fileMidiNote - 69.0) / 12.0) : 0.0;
      const double ratio = target / s.resolvedPitchHz;
      std::printf("    rank %s A: file %.2f Hz, its tuning %+.1f cents; sounds %.2f Hz, and %.2f Hz with 415 chosen\n",
                  r.name.c_str(), file, p.baseTuningDeviationCents, file * ratio, file * ratio * 415.0 / proc.nativePitchHz());
      // A GrandOrgue set still plays as recorded, moved only by its own tuning.
      if (proc.grandOrgueSet())
        MP_CHECK(std::abs(1200.0 * std::log2(ratio) - p.baseTuningDeviationCents) < 0.01,
                 "it plays as recorded: " + std::to_string(ratio));
    }
    data.deleteRecursively();
  }
};
static OwnPitchProbe g_ownPitchProbe;

}  // namespace

#endif
