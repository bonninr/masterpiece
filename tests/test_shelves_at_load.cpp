// A pipe's voicing shelf and harmonic level filtered into its samples at load
// (#1749): the organ sounds as it does with the filters run by every voice,
// and only samples that play at their pipe's own pitch are filtered.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

using mp::test::Category;

constexpr double kRate = 48000.0;
constexpr int kBlock = 256;
constexpr double kPi = 3.141592653589793;

void setBakeShelves(const char* value) {
#ifdef _WIN32
  _putenv_s("MP_FEAT_BAKE_SHELVES", value);
#else
  if (*value == '\0') unsetenv("MP_FEAT_BAKE_SHELVES");
  else setenv("MP_FEAT_BAKE_SHELVES", value, 1);
#endif
}

struct KeepFile {
  juce::File file;
  bool existed = false;
  juce::String content;
  explicit KeepFile(juce::File f) : file(std::move(f)) {
    existed = file.existsAsFile();
    if (existed) content = file.loadFileAsString();
  }
  ~KeepFile() {
    if (existed) file.replaceWithText(content);
    else file.deleteFile();
  }
};

struct Shape {
  int bits = 24;
  int channels = 1;
  double voicingDb = 4.0;    // a high shelf at 2 kHz
  double harmonicDb = -3.0;  // the third and upper harmonics
  double level = 0.15;       // of the fundamental; harmonic h at level / h
  bool share = false;        // key 62 plays key 60's sample, a tone higher
};

// Three pipes, keys 60 to 62, each a looped tone with ten harmonics recorded
// 12 cents sharp of its note, so the load retunes it.
struct ShelfOrgan {
  juce::File odf, root;
  ShelfOrgan(const juce::String& name, const Shape& s) {
    root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
    root.deleteRecursively();
    const auto defs = root.getChildFile("OrganDefinitions");
    const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    defs.createDirectory();
    pkg.createDirectory();
    juce::String samples, pipes, layers, attacks;
    for (int k = 0; k < 3; ++k) {
      const double hz = 440.0 * std::pow(2.0, (60 + k - 69) / 12.0) * std::pow(2.0, 12.0 / 1200.0);
      const juce::String file = "t" + juce::String(k) + ".wav";
      const int period = static_cast<int>(std::lround(kRate / hz * 100.0));
      const double exact = kRate / (period / 100.0);
      {
        juce::WavAudioFormat fmt;
        std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile(file).createOutputStream());
        juce::StringPairArray meta;
        meta.set("NumSampleLoops", "1");
        meta.set("Loop0Start", "4000");
        meta.set("Loop0End", juce::String(4000 + period));
        std::unique_ptr<juce::AudioFormatWriter> w(
            fmt.createWriterFor(os.release(), kRate, static_cast<unsigned>(s.channels), s.bits, meta, 0));
        juce::AudioBuffer<float> tone(s.channels, 48000);
        for (int c = 0; c < s.channels; ++c)
          for (int i = 0; i < 48000; ++i) {
            double v = 0.0;
            for (int h = 1; h <= 10; ++h)
              v += s.level / h * std::sin(2.0 * kPi * exact * h * i / kRate + 0.3 * h * (c + 1));
            tone.setSample(c, i, static_cast<float>(v));
          }
        w->writeFromAudioSampleBuffer(tone, 0, 48000);
      }
      const juce::String id(101 + k), pipe(3000 + k), layer(4000 + k), attack(5000 + k);
      samples << "<Sample><SampleID>" << id << "</SampleID><InstallationPackageID>1</InstallationPackageID>"
              << "<SampleFilename>" << file << "</SampleFilename><Pitch_SpecificationMethodCode>4</Pitch_SpecificationMethodCode>"
              << "<Pitch_ExactSamplePitch>" << juce::String(exact, 6) << "</Pitch_ExactSamplePitch></Sample>";
      pipes << "<Pipe_SoundEngine01><PipeID>" << pipe << "</PipeID><RankID>201</RankID><NormalMIDINoteNumber>"
            << juce::String(60 + k) << "</NormalMIDINoteNumber></Pipe_SoundEngine01>";
      layers << "<Pipe_SoundEngine01_Layer><LayerID>" << layer << "</LayerID><PipeID>" << pipe << "</PipeID>"
             << "<VoicingEQ01_TransitionFrequencyKHertz>2</VoicingEQ01_TransitionFrequencyKHertz>"
             << "<VoicingEQ01_TransitionWidthAsPercentOfTransitionFrequency>100</VoicingEQ01_TransitionWidthAsPercentOfTransitionFrequency>"
             << "<VoicingEQ01_HighFrequencyBoostDecibels>" << juce::String(s.voicingDb)
             << "</VoicingEQ01_HighFrequencyBoostDecibels>"
             << "<HarmonicShaping_ThirdAndUpperHarmonicsLevelAdjustDecibels>" << juce::String(s.harmonicDb)
             << "</HarmonicShaping_ThirdAndUpperHarmonicsLevelAdjustDecibels></Pipe_SoundEngine01_Layer>";
      const juce::String reads = s.share && k == 2 ? juce::String(101) : id;
      attacks << "<Pipe_SoundEngine01_AttackSample><UniqueID>" << attack << "</UniqueID><LayerID>" << layer
              << "</LayerID><SampleID>" << reads << "</SampleID></Pipe_SoundEngine01_AttackSample>";
    }
    odf = defs.getChildFile("shelves.Organ_Hauptwerk_xml");
    odf.replaceWithText(
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Shelves</Identification_Name>"
        "<Identification_UniqueOrganID>1749</Identification_UniqueOrganID></_General></ObjectList>"
        "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
        "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
        "<ObjectList ObjectType=\"Sample\">" + samples + "</ObjectList>"
        "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>R</Name></Rank></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\">" + pipes +
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">" + layers +
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">" + attacks +
        "</ObjectList><ObjectList ObjectType=\"Keyboard\">"
        "<Keyboard><KeyboardID>701</KeyboardID><Name>I</Name><DefaultInputOutputKeyboardAsgnCode>1</DefaultInputOutputKeyboardAsgnCode>"
        "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>"
        "</ObjectList><ObjectList ObjectType=\"Division\"><Division><DivisionID>801</DivisionID><Name>G</Name></Division></ObjectList>"
        "<ObjectList ObjectType=\"KeyAction\">"
        "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>801</DestDivisionID>"
        "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>"
        "</ObjectList><ObjectList ObjectType=\"Stop\"><Stop><StopID>901</StopID><Name>S</Name><DivisionID>801</DivisionID>"
        "<ControllingSwitchID>1101</ControllingSwitchID></Stop></ObjectList>"
        "<ObjectList ObjectType=\"StopRank\"><StopRank><StopID>901</StopID><RankID>201</RankID>"
        "<MIDINoteNumOfFirstMappedDivisionInputNode>60</MIDINoteNumOfFirstMappedDivisionInputNode>"
        "<NumberOfMappedDivisionInputNodes>3</NumberOfMappedDivisionInputNodes></StopRank></ObjectList>"
        "<ObjectList ObjectType=\"Switch\"><Switch><SwitchID>1101</SwitchID><Name>W</Name><Latching>Y</Latching></Switch>"
        "</ObjectList></Hauptwerk>");
  }
};

struct Heard {
  std::vector<float> left, right;
  size_t shelved = 0;
  size_t retuned = 0;
};

// `key` held for two seconds and let go for one, the filters in the samples
// (`bake`) or in the voices.
Heard play(const juce::File& odf, bool bake, bool tuned, int key) {
  setBakeShelves(bake ? "1" : "0");
  Heard h;
  {
    mp::MasterpieceProcessor proc;
    proc.licenceAsker = [](const std::string&, const std::string&) { return true; };
    proc.prepareToPlay(kRate, kBlock);
    proc.setTuneAtLoad(tuned);
    proc.overrideCacheMode(mp::SampleLibrary::CacheMode::Off);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
    h.shelved = proc.shelvedSamples();
    h.retuned = proc.retunedSamples();
    proc.setStopEngaged(901, true);
    juce::AudioBuffer<float> buffer(2, kBlock);
    const int blocks = static_cast<int>(3.0 * kRate / kBlock);
    const int up = static_cast<int>(2.0 * kRate / kBlock);
    for (int block = 0; block < blocks; ++block) {
      juce::MidiBuffer m;
      if (block == 0) m.addEvent(juce::MidiMessage::noteOn(1, key, 0.8f), 0);
      if (block == up) m.addEvent(juce::MidiMessage::noteOff(1, key), 0);
      buffer.clear();
      proc.processBlock(buffer, m);
      h.left.insert(h.left.end(), buffer.getReadPointer(0), buffer.getReadPointer(0) + kBlock);
      h.right.insert(h.right.end(), buffer.getReadPointer(1), buffer.getReadPointer(1) + kBlock);
    }
    proc.releaseResources();
  }
  setBakeShelves("");
  return h;
}

double rmsOf(const std::vector<float>& x) {
  double s = 0.0;
  for (float v : x) s += static_cast<double>(v) * v;
  return x.empty() ? 0.0 : std::sqrt(s / static_cast<double>(x.size()));
}

// How far apart two renders are, in dB below the first one's level, over
// frames `from` to `to` (all of them by default).
double apartDb(const Heard& a, const Heard& b, size_t from = 0, size_t to = 0) {
  if (a.left.size() != b.left.size() || a.left.empty()) return 0.0;
  if (to == 0 || to > a.left.size()) to = a.left.size();
  std::vector<float> d, both;
  for (size_t i = from; i < to; ++i) {
    d.push_back(a.left[i] - b.left[i]);
    d.push_back(a.right[i] - b.right[i]);
    both.push_back(a.left[i]);
    both.push_back(a.right[i]);
  }
  return 20.0 * std::log10(std::max(rmsOf(d), 1e-12) / std::max(rmsOf(both), 1e-12));
}

class ShelvesAtLoadTest final : public mp::test::Test {
public:
  ShelvesAtLoadTest() : Test("functional.samples.shelves-at-load.organ", Category::Functional) {}
  void run() override {
    mp::MasterpieceProcessor probe;
    KeepFile global(probe.globalSettingsFile());
    global.file.getParentDirectory().createDirectory();

    struct Case {
      const char* name;
      Shape shape;
    };
    Shape mono24;
    Shape stereo16;
    stereo16.bits = 16;
    stereo16.channels = 2;
    for (const Case& c : {Case{"24-bit mono", mono24}, Case{"16-bit stereo", stereo16}}) {
      const ShelfOrgan organ("mp-shelves-at-load", c.shape);
      KeepFile organSettings(probe.settingsFileFor(organ.odf));
      const Heard live = play(organ.odf, false, true, 61);
      const Heard baked = play(organ.odf, true, true, 61);
      const std::string label = c.name;
      MP_CHECK(live.shelved == 0, label + ": the switch off filters nothing");
      MP_CHECK(baked.retuned == 3 && baked.shelved == 3,
               label + ": every retuned sample holds its shelves (" + std::to_string(baked.shelved) + " of " +
                   std::to_string(baked.retuned) + ")");
      const double db = apartDb(live, baked);
      std::printf("        %s: filtered at load against in the voices, %.1f dB apart (attack %.1f, held %.1f, "
                  "let go %.1f)\n",
                  c.name, db, apartDb(live, baked, 0, 4000), apartDb(live, baked, 4000, 96000),
                  apartDb(live, baked, 96000, 0));
      {
        size_t at = 0;
        float most = 0.0f;
        for (size_t i = 0; i < live.left.size(); ++i)
          if (std::fabs(live.left[i] - baked.left[i]) > most) most = std::fabs(live.left[i] - baked.left[i]), at = i;
        std::printf("        %s: largest step %.6f at frame %d\n", c.name, most, static_cast<int>(at));
      }
      MP_CHECK(rmsOf(live.left) > 0.01, label + ": the pipe sounds");
      MP_CHECK(db < -60.0, label + ": the same sound, held and let go (" + std::to_string(db) + " dB apart)");
      organ.root.deleteRecursively();
    }

    // Not retuned at load: the voices keep the filters.
    {
      const ShelfOrgan organ("mp-shelves-at-load", mono24);
      KeepFile organSettings(probe.settingsFileFor(organ.odf));
      const Heard asRecorded = play(organ.odf, true, false, 61);
      MP_CHECK(asRecorded.retuned == 0 && asRecorded.shelved == 0,
               "with tuning at load off, no sample holds its shelves");
      const Heard live = play(organ.odf, false, false, 61);
      MP_CHECK(apartDb(live, asRecorded) < -120.0, "and the organ sounds as before");
      organ.root.deleteRecursively();
    }

    // A sample two pipes play at different pitches: a shelf in its frames
    // would move with the pitch, so the voices keep it.
    {
      Shape shared;
      shared.share = true;
      const ShelfOrgan organ("mp-shelves-at-load", shared);
      KeepFile organSettings(probe.settingsFileFor(organ.odf));
      const Heard baked = play(organ.odf, true, true, 62);
      const Heard live = play(organ.odf, false, true, 62);
      MP_CHECK(baked.shelved == 1, "only the sample one pitch plays holds its shelves (" +
                                       std::to_string(baked.shelved) + ")");
      const double db = apartDb(live, baked);
      MP_CHECK(db < -60.0, "the pipe on a shared sample sounds the same (" + std::to_string(db) + " dB apart)");
      organ.root.deleteRecursively();
    }

    // A boost that would take the frames past full scale stays in the voices.
    {
      Shape loud;
      loud.level = 0.4;
      loud.voicingDb = 9.0;
      loud.harmonicDb = 6.0;
      const ShelfOrgan organ("mp-shelves-at-load", loud);
      KeepFile organSettings(probe.settingsFileFor(organ.odf));
      const Heard baked = play(organ.odf, true, true, 61);
      MP_CHECK(baked.shelved == 0, "a boost past full scale is left to the voices (" +
                                       std::to_string(baked.shelved) + ")");
      organ.root.deleteRecursively();
    }
  }
};
static ShelvesAtLoadTest g_shelvesAtLoad;

// The sample cache keeps which samples hold their shelves: the second load
// reads them back filtered, and other shelves write the cache again.
class ShelvesAtLoadCacheTest final : public mp::test::Test {
public:
  ShelvesAtLoadCacheTest() : Test("functional.samples.shelves-at-load.cache", Category::Functional) {}
  void run() override {
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-shelves-cache");
    root.deleteRecursively();
    root.createDirectory();
    const auto cacheDir = root.getChildFile("cache");
    cacheDir.createDirectory();
    {
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::FileOutputStream> os(root.getChildFile("s1.wav").createOutputStream());
      juce::StringPairArray meta;
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", "3000");
      meta.set("Loop0End", "40000");
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), kRate, 2, 24, meta, 0));
      juce::AudioBuffer<float> tone(2, 48000);
      for (int c = 0; c < 2; ++c)
        for (int i = 0; i < 48000; ++i)
          tone.setSample(c, i, static_cast<float>(0.2 * std::sin(2.0 * kPi * 523.0 * i / kRate) +
                                                  0.1 * std::sin(2.0 * kPi * 4100.0 * i / kRate + c)));
      w->writeFromAudioSampleBuffer(tone, 0, 48000);
    }
    mp::OrganModel model;
    mp::SampleRef ref;
    ref.sampleId = 1;
    ref.fileName = "s1.wav";
    model.samples[1] = ref;
    struct Loaded {
      std::unique_ptr<mp::SampleLibrary> lib;
      std::vector<float> frames;
      bool shelved = false;
    };
    const auto load = [&](double db) {
      Loaded l;
      l.lib = std::make_unique<mp::SampleLibrary>();
      l.lib->setLoadThreads(1);
      l.lib->setStorage(mp::SampleStorage::Int24);
      l.lib->setCacheDir(cacheDir.getFullPathName().toStdString());
      l.lib->setCacheMode(mp::SampleLibrary::CacheMode::Single);
      l.lib->setCacheIdentity("shelves", "stamp");
      l.lib->setBake(kRate, [](mp::Id, double) { return 1.005; }, "ratio");
      const std::vector<std::array<double, 3>> shelves{{2.0, 100.0, db}};
      l.lib->setBakeShelves([shelves](mp::Id, double) { return shelves; }, "db" + std::to_string(db));
      mp::LoadProgress progress;
      progress.resetBudget(0);
      const auto report =
          l.lib->loadAll(model, root.getFullPathName().toStdString(), 0, mp::LoopSelection::Longest, &progress);
      MP_CHECK(report.loaded == 1, "the sample loads");
      l.lib->finishCacheWrite(false);
      auto of = l.lib->provider();
      if (const mp::SampleBuffer* b = of(1)) {
        l.shelved = b->shelfBaked;
        for (int64_t f = 0; f < b->numFrames; ++f)
          for (int c = 0; c < b->numChannels; ++c) l.frames.push_back(b->sample(f, c));
      }
      return l;
    };
    const Loaded first = load(4.0);
    MP_CHECK(first.lib->cacheBytesRead() == 0 && first.shelved, "the first load filters the sample");
    const Loaded second = load(4.0);
    MP_CHECK(second.lib->cacheBytesRead() > 0, "the second load reads the cache");
    MP_CHECK(second.shelved && second.frames == first.frames, "and gets the filtered sample back");
    const Loaded other = load(-2.0);
    MP_CHECK(other.lib->cacheBytesRead() == 0 && other.shelved, "another shelf writes the cache again");
    MP_CHECK(other.frames != first.frames, "with other frames");
    root.deleteRecursively();
  }
};
static ShelvesAtLoadCacheTest g_shelvesAtLoadCache;

}  // namespace
#endif
