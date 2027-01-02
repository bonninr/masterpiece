// When the sample cache serves, and when it is made again. A small organ is
// opened again and again; between two loads random settings change, Save is
// pressed, another organ is opened first, files are written again. Every load must
// hold the samples a load without a cache holds, bit for bit; and a cache is
// made again only when those samples differ from the ones it held (#1896).
//
//   MP_FUZZ_SECONDS=600 MP_FUZZ_SEED=7 mp_tests --only functional.fuzz.cache
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_core/Temperament.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <random>
#include <thread>

namespace {

using mp::test::Category;
using Proc = mp::MasterpieceProcessor;
using Library = mp::SampleLibrary;

struct Dice {
  std::mt19937 rng;
  explicit Dice(uint32_t seed) : rng(seed) {}
  int in(int low, int high) { return low + static_cast<int>(rng() % static_cast<uint32_t>(high - low + 1)); }
  bool one(int of) { return in(1, of) == 1; }
};

struct Log final : juce::Logger {
  Log() : previous(juce::Logger::getCurrentLogger()) { juce::Logger::setCurrentLogger(this); }
  ~Log() override { juce::Logger::setCurrentLogger(previous); }
  void logMessage(const juce::String& m) override {
    if (!m.startsWith("cache:")) return;
    const juce::ScopedLock lock(writing);
    lines.add(m);
  }
  juce::String all() const {
    const juce::ScopedLock lock(writing);
    return lines.joinIntoString(" | ");
  }
  juce::Logger* previous;
  juce::CriticalSection writing;
  juce::StringArray lines;
};

constexpr int kRanks = 2, kPipes = 6, kFirstKey = 60;

// Two ranks of six pipes, each with a release. The first rank's files say
// their pitch and are a little off it, so tuning at load has work to do.
juce::File writeOrgan(const juce::File& root, int number, Dice& d) {
  const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile(juce::String(number).paddedLeft('0', 6));
  const auto defs = root.getChildFile("OrganDefinitions");
  pkg.createDirectory();
  defs.createDirectory();
  juce::WavAudioFormat wav;
  // The files' own rates: at times one that a device at 96 kHz holds as it
  // is and a device at 48 kHz does not.
  const double rates[] = {48000.0, 48000.0, 44100.0, 96000.0};
  juce::String samples, ranks, pipes, layers, attacks, releases, stops, stopRanks, switches;
  for (int r = 0; r < kRanks; ++r) {
    const double fileRate = rates[d.in(0, 3)];
    ranks << "<Rank><RankID>" << 201 + r << "</RankID><Name>R" << r << "</Name></Rank>";
    stops << "<Stop><StopID>" << 901 + r << "</StopID><Name>S" << r << "</Name><DivisionID>801</DivisionID><ControllingSwitchID>"
          << 1101 + r << "</ControllingSwitchID></Stop>";
    switches << "<Switch><SwitchID>" << 1101 + r << "</SwitchID><Name>S" << r << "</Name><Latching>Y</Latching></Switch>";
    stopRanks << "<StopRank><StopID>" << 901 + r << "</StopID><RankID>" << 201 + r
              << "</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>" << kFirstKey
              << "</MIDINoteNumOfFirstMappedDivisionInputNode><NumberOfMappedDivisionInputNodes>" << kPipes
              << "</NumberOfMappedDivisionInputNodes></StopRank>";
    for (int p = 0; p < kPipes; ++p) {
      const int id = 1000 * (r + 1) + p;
      const double hz = 440.0 * std::pow(2.0, (kFirstKey + p - 69) / 12.0) * (1.0 + 0.001 * d.in(-4, 4));
      for (const bool rel : {false, true}) {
        const juce::String file = juce::String(id) + (rel ? "r.wav" : ".wav");
        const int frames = rel ? 40000 : 9600;
        juce::StringPairArray meta;
        if (!rel) {
          meta.set("NumSampleLoops", "1");
          meta.set("Loop0Start", juce::String(frames / 3));
          meta.set("Loop0End", juce::String(frames - 200));
        }
        std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile(file).createOutputStream());
        std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os.release(), fileRate, 2, 24, meta, 0));
        juce::AudioBuffer<float> tone(2, frames);
        for (int c = 0; c < 2; ++c)
          for (int i = 0; i < frames; ++i)
            tone.setSample(c, i, static_cast<float>((c ? 0.08 : 0.1) * (rel ? 1.0 - static_cast<double>(i) / frames : 1.0) *
                                                    std::sin(6.283185307 * hz * i / fileRate)));
        w->writeFromAudioSampleBuffer(tone, 0, frames);
        samples << "<Sample><SampleID>" << id * 10 + (rel ? 1 : 0) << "</SampleID><InstallationPackageID>" << number
                << "</InstallationPackageID><SampleFilename>" << file << "</SampleFilename>";
        if (r == 0)
          samples << "<Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode><Pitch_ExactSamplePitch>"
                  << juce::String(hz, 4) << "</Pitch_ExactSamplePitch>";
        samples << "</Sample>";
      }
      pipes << "<Pipe_SoundEngine01><PipeID>" << id << "</PipeID><RankID>" << 201 + r << "</RankID><NormalMIDINoteNumber>"
            << kFirstKey + p << "</NormalMIDINoteNumber></Pipe_SoundEngine01>";
      layers << "<Pipe_SoundEngine01_Layer><LayerID>" << id << "</LayerID><PipeID>" << id << "</PipeID></Pipe_SoundEngine01_Layer>";
      attacks << "<Pipe_SoundEngine01_AttackSample><UniqueID>" << id << "</UniqueID><LayerID>" << id << "</LayerID><SampleID>"
              << id * 10 << "</SampleID></Pipe_SoundEngine01_AttackSample>";
      releases << "<Pipe_SoundEngine01_ReleaseSample><UniqueID>" << id << "</UniqueID><LayerID>" << id << "</LayerID><SampleID>"
               << id * 10 + 1 << "</SampleID></Pipe_SoundEngine01_ReleaseSample>";
    }
  }
  const auto list = [](const char* type, const juce::String& body) {
    return "<ObjectList ObjectType=\"" + juce::String(type) + "\">" + body + "</ObjectList>";
  };
  const auto odf = defs.getChildFile("cache" + juce::String(number) + ".Organ_Hauptwerk_xml");
  odf.replaceWithText(
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">" +
      list("_General", "<_General><Identification_Name>Cache fuzz " + juce::String(number) +
                           "</Identification_Name><Identification_UniqueOrganID>" + juce::String(9300 + number) +
                           "</Identification_UniqueOrganID></_General>") +
      list("RequiredInstallationPackage", "<RequiredInstallationPackage><InstallationPackageID>" + juce::String(number) +
                                              "</InstallationPackageID><Name>P</Name></RequiredInstallationPackage>") +
      list("Sample", samples) + list("Rank", ranks) + list("Pipe_SoundEngine01", pipes) + list("Pipe_SoundEngine01_Layer", layers) +
      list("Pipe_SoundEngine01_AttackSample", attacks) + list("Pipe_SoundEngine01_ReleaseSample", releases) +
      list("Keyboard", "<Keyboard><KeyboardID>701</KeyboardID><Name>I</Name><DefaultInputOutputKeyboardAsgnCode>1"
                       "</DefaultInputOutputKeyboardAsgnCode><KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys>"
                       "<KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>") +
      list("Division", "<Division><DivisionID>801</DivisionID><Name>Gt</Name></Division>") +
      list("KeyAction", "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision>"
                        "<DestDivisionID>801</DestDivisionID><ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode>"
                        "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>") +
      list("Stop", stops) +
      // The second organ has a temperament of its own.
      (number == 2 ? list("Temperament", "<Temperament><TemperamentID>1</TemperamentID><Name>Meantone 1/4 comma</Name></Temperament>")
                   : juce::String()) +
      list("StopRank", stopRanks) + list("Switch", switches) + "</Hauptwerk>");
  return odf;
}

// One number for every sample held: the frames as they are in memory, and
// what the voices go by.
juce::String heldBy(const Library& lib) {
  std::map<mp::Id, const mp::SampleBuffer*> all;
  for (int r = 0; r < kRanks; ++r)
    for (int p = 0; p < kPipes; ++p)
      for (int rel = 0; rel < 2; ++rel) {
        const mp::Id id = (1000 * (r + 1) + p) * 10 + rel;
        all[id] = lib.describe(id);
      }
  uint64_t h = 1469598103934665603ull;
  const auto mix = [&h](const void* data, size_t n) {
    const auto* b = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
  };
  const auto number = [&](double v) { mix(&v, sizeof v); };
  const auto frames = [&](const auto& v) {
    number(static_cast<double>(v.size()));
    if (!v.empty()) mix(v.data(), v.size() * sizeof(*v.data()));
  };
  for (const auto& [id, s] : all) {
    number(static_cast<double>(id));
    if (s == nullptr) continue;
    for (const double v : {static_cast<double>(s->numFrames), static_cast<double>(s->totalFrames()), static_cast<double>(s->numChannels),
                           static_cast<double>(s->sampleRate), static_cast<double>(s->pcmScale), static_cast<double>(s->loopStart),
                           static_cast<double>(s->loopEnd), static_cast<double>(s->releaseCue), static_cast<double>(s->bakedRatio),
                           static_cast<double>(s->loopFadeBaked), static_cast<double>(s->shelfBaked), static_cast<double>(s->streams())})
      number(v);
    for (const auto& l : s->allLoops) {
      number(static_cast<double>(l.start));
      number(static_cast<double>(l.end));
    }
    frames(s->pcm16);
    frames(s->pcm20);
    frames(s->pcm24);
    frames(s->frames);
    if (s->coded != nullptr) frames(s->coded->data);
  }
  return juce::String::toHexString(static_cast<juce::int64>(h));
}

struct Change {
  const char* name;
  std::function<void(Proc&, Dice&)> make;
};

}  // namespace

class FuzzCacheTest final : public mp::test::Test {
public:
  FuzzCacheTest() : Test("functional.fuzz.cache", Category::Functional) {}

  static std::vector<Change> changes() {
    using mp::SampleStorage;
    return {
        // Nothing the samples depend on.
        {"volume", [](Proc& p, Dice& d) { p.apvts().getParameter("masterGain")->setValueNotifyingHost(0.1f * static_cast<float>(d.in(1, 9))); }},
        {"transposer", [](Proc& p, Dice& d) { p.setTranspose(d.in(-6, 6)); }},
        {"stops", [](Proc& p, Dice& d) { p.setStopEngaged(901 + d.in(0, 1), d.one(2)); p.saveCurrentState(); }},
        {"kept on", [](Proc& p, Dice& d) { p.setKeptOn(1101, d.one(2)); }},
        {"pipe drift", [](Proc& p, Dice& d) { p.setPipeDetuneCents(static_cast<float>(d.in(0, 6))); }},
        {"wind sway", [](Proc& p, Dice& d) { p.setWindSwayCents(static_cast<float>(d.in(0, 6))); }},
        {"wind realism", [](Proc& p, Dice& d) { p.setWindRealism(d.in(0, 3)); }},
        {"wind darkening", [](Proc& p, Dice& d) { p.setWindDarkening(0.1f * static_cast<float>(d.in(0, 9))); }},
        {"program couplers", [](Proc& p, Dice& d) { p.setProgramCouplers(d.one(2)); }},
        {"bass couplers", [](Proc& p, Dice& d) { p.setBassCouplers(d.one(2)); }},
        {"release tail", [](Proc& p, Dice& d) { p.setReleaseTailMs(100 * d.in(0, 20)); }},
        {"wind model", [](Proc& p, Dice& d) { auto s = p.engineSwitch(); s.enableWindModel = d.one(2); p.setEngineSwitch(s); }},
        {"load first", [](Proc& p, Dice& d) { p.setLoadFirst(static_cast<mp::LoadFirst>(d.in(1, 4))); }},
        {"play while loading", [](Proc& p, Dice& d) { p.setPlayWhileLoading(d.one(2)); }},
        {"when memory is full", [](Proc& p, Dice& d) { p.setKeepMostUsed(d.one(2)); }},
        {"cache saving", [](Proc& p, Dice& d) { p.setCacheWhilePlaying(d.one(2)); }},
        {"organ cache", [](Proc& p, Dice& d) { p.setOrganCache(d.one(2) ? Proc::OrganCache::Own : Proc::OrganCache::AsProgram); }},
        // What the samples may depend on.
        {"pitch", [](Proc& p, Dice& d) { p.setMasterPitchHz(d.one(3) ? 0.0 : 430.0 + d.in(0, 15)); }},
        {"temperament", [](Proc& p, Dice& d) {
           const auto& all = mp::temperamentLibrary();
           p.setTemperament(d.one(3) ? std::string() : all[static_cast<size_t>(d.in(0, static_cast<int>(all.size()) - 1))].name);
         }},
        {"pitch from A", [](Proc& p, Dice& d) { p.setPitchFromA(d.one(2)); }},
        {"original pitch", [](Proc& p, Dice& d) { auto s = p.engineSwitch(); s.playAtOriginalOrganPitch = d.one(2); p.setEngineSwitch(s); }},
        {"simple sound", [](Proc& p, Dice& d) { auto s = p.engineSwitch(); s.simpleWavOnly = d.one(2); p.setEngineSwitch(s); }},
        {"tuning at load", [](Proc& p, Dice& d) { p.setTuneAtLoad(!d.one(3)); }},
        {"storage", [](Proc& p, Dice& d) {
           const SampleStorage all[] = {SampleStorage::Int16, SampleStorage::Int20, SampleStorage::Int24, SampleStorage::Float32};
           p.setSampleStorage(all[d.in(0, 3)]);
         }},
        {"compression", [](Proc& p, Dice& d) {
           p.setCodeSamples(!d.one(3));
           const mp::SplitRiceLevel all[] = {mp::SplitRiceLevel::Adaptive, mp::SplitRiceLevel::Light, mp::SplitRiceLevel::Medium};
           p.setCodeLevel(all[d.in(0, 2)]);
         }},
        {"mono", [](Proc& p, Dice& d) { p.setLoadMono(d.one(2)); }},
        {"mono pedal", [](Proc& p, Dice& d) { p.setMonoPedal(d.one(2)); }},
        {"mono rank", [](Proc& p, Dice& d) { p.setMonoRanks(d.one(2) ? std::set<mp::Id>{201} : std::set<mp::Id>{}); }},
        {"releases from disk", [](Proc& p, Dice& d) { p.setStreamReleases(d.one(2)); }},
        {"short releases", [](Proc& p, Dice& d) { p.setShortReleases(d.one(2)); }},
        {"release length", [](Proc& p, Dice& d) { p.setReleaseMaxMs(d.one(2) ? 0 : 50 * d.in(1, 6)); }},
        {"notes loaded", [](Proc& p, Dice& d) { p.setSparseEvery(d.in(1, 3)); }},
        {"stop left out", [](Proc& p, Dice& d) { p.setExcludedStops(d.one(2) ? std::set<mp::Id>{902} : std::set<mp::Id>{}); }},
        {"loading for this organ", [](Proc& p, Dice&) { p.saveLoadingForOrgan(); }},
        {"loading for every organ", [](Proc& p, Dice&) { p.saveLoadingForAll(); }},
    };
  }

  // The settings that decide by themselves what a cache holds.
  static bool loading(const juce::String& since) {
    for (const char* name : {"tuning at load", "simple sound", "storage", "compression", "mono", "releases from disk", "short releases",
                             "release length", "notes loaded", "stop left out", "loading for"})
      if (since.contains(name)) return true;
    return false;
  }

  struct Outcome {
    bool ok = false, read = false, saved = false;
    juce::String held, why;
  };

  // The organ opened as a player opens it, and everything in.
  static Outcome open(Proc& p, const juce::File& odf, bool cached) {
    Log log;
    if (!cached) p.overrideCacheMode(Library::CacheMode::Off);
    Outcome o;
    o.ok = p.loadOrgan(odf, 0, false).ok;
    juce::MidiBuffer none;
    juce::AudioBuffer<float> buf(2, 256);
    for (int i = 0; i < 4000 && (p.samplesFilling().samples > 0 || p.cacheWriting()); ++i) {
      buf.clear();
      p.processBlock(buf, none);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    o.held = heldBy(p.sampleLibrary());
    o.why = log.all();
    o.read = !o.why.contains("not read") && p.cacheBytesRead() > 0;
    o.saved = o.why.contains("cache: saved");
    return o;
  }

  void round(uint32_t seed) {
    Dice d(seed);
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("mp_fuzz_cache", {}, true);
    const auto data = dir.getChildFile("data");
    data.createDirectory();
    const auto previous = mp::dataFolder();
    mp::setDataFolder(data);
    const juce::File organs[] = {writeOrgan(dir, 1, d), writeOrgan(dir, 2, d)};
    const auto all = changes();
    juce::String inCache[2];
    juce::StringArray since[2];
    double rate = 48000.0;
    const auto ready = [&](Proc& p) {
      p.loadGlobalDefaults();
      p.setCacheDirectory(dir.getChildFile("cache"));
      p.setPlayConfigDetails(0, 2, rate, 256);
      p.prepareToPlay(rate, 256);
    };
    // Opens an organ and holds it against a load with no cache, whose
    // changes to the settings files are taken back.
    const auto check = [&](Proc& p, int which, int step, const juce::String& first) {
      const auto& odf = organs[which];
      const auto changed = since[which].joinIntoString(", ");
      const juce::String about = "seed " + juce::String(static_cast<int>(seed)) + " step " + juce::String(step) + " organ " +
                                 juce::String(which + 1) + first + " after " + (changed.isEmpty() ? "nothing" : changed);
      const auto copy = dir.getChildFile("data-before");
      copy.deleteRecursively();
      data.copyDirectoryTo(copy);
      juce::String wanted;
      {
        Proc fresh;
        ready(fresh);
        wanted = open(fresh, odf, false).held;
      }
      data.deleteRecursively();
      copy.copyDirectoryTo(data);
      const auto now = open(p, odf, true);
      ++loads_;
      if (!now.ok) ++wrong_[about + ": the organ does not open"];
      if (now.held != wanted) ++wrong_[(now.read ? "read: " : "made: ") + about + ": " + now.why];
      if (now.read) ++read_;
      // A loading setting may make no difference to an organ this small, and
      // the compression makes none to its 24-bit files held at 20 bits.
      const bool noMatter = (now.why.contains("other settings") && loading(changed)) ||
                            (now.why.contains("another compression") && p.sampleStorage() == mp::SampleStorage::Int20);
      if (!now.read && now.saved && inCache[which] == now.held && !noMatter) ++again_[about + ": " + now.why];
      if (now.saved || now.read) inCache[which] = now.held;
      since[which].clear();
    };
    for (int step = 0; step < 14; ++step) {
      if (d.one(6)) {
        rate = rate > 50000.0 ? 48000.0 : 96000.0;
        for (auto& s : since) s.add("device rate");
      }
      Proc p;
      ready(p);
      const int which = d.one(3) ? 1 : 0;
      // At times another organ is opened first in the same session.
      juce::String first;
      if (d.one(3)) {
        check(p, 1 - which, step, first);
        first = " with organ " + juce::String(2 - which) + " opened before";
      }
      check(p, which, step, first);
      for (int n = d.in(0, 3); n > 0; --n) {
        const auto& c = all[static_cast<size_t>(d.in(0, static_cast<int>(all.size()) - 1))];
        c.make(p, d);
        for (auto& s : since) s.add(c.name);
      }
      if (d.one(8)) {
        organs[which].replaceWithText(organs[which].loadFileAsString());
        since[which].add("definition written again");
      }
      if (d.one(8)) {
        dir.getChildFile("OrganInstallationPackages/000001/Thumbs.db").replaceWithText(juce::String(step));
        since[0].add("another file in the folder");
      }
      // Save, or the end of the program with what it saves by itself.
      if (d.one(3)) p.saveSettingsIfDirty();
      else p.saveEverything();
    }
    mp::setDataFolder(previous);
    dir.deleteRecursively();
  }

  void run() override {
    const char* s = std::getenv("MP_FUZZ_SECONDS");
    const char* from = std::getenv("MP_FUZZ_SEED");
    const double seconds = s != nullptr ? std::atof(s) : 0.0;
    const uint32_t first = from != nullptr ? static_cast<uint32_t>(std::strtoul(from, nullptr, 10)) : 1u;
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    uint32_t seed = first;
    int rounds = 0;
    do {
      round(seed++);
      ++rounds;
    } while (rounds < 2 || std::chrono::steady_clock::now() < end);
    std::printf("    fuzz: %d rounds from seed %u, %d loads, %d from the cache, %d made again for the same samples, %d wrong\n", rounds,
                first, loads_, read_, static_cast<int>(again_.size()), static_cast<int>(wrong_.size()));
    int shown = 0;
    for (const auto& [what, n] : wrong_)
      if (++shown <= 12) std::printf("    other samples than without a cache (%d): %s\n", n, what.substring(0, 700).toRawUTF8());
    shown = 0;
    for (const auto& [what, n] : again_)
      if (++shown <= 25) std::printf("    made again for the same samples (%d): %s\n", n, what.substring(0, 700).toRawUTF8());
    MP_CHECK(wrong_.empty(), "every load holds the samples a load without a cache holds: " + std::to_string(wrong_.size()) + " did not");
    MP_CHECK(again_.empty(), "a cache is made again only for other samples: " + std::to_string(again_.size()) + " were not");
    MP_CHECK(read_ > 0, "some loads read the cache");
  }

private:
  int loads_ = 0, read_ = 0;
  std::map<juce::String, int> wrong_, again_;
};
static FuzzCacheTest g_fuzzCache;

#endif  // MP_TEST_HAS_AUDIO
