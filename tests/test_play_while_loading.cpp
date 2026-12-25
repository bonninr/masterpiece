// An organ played while its samples come in from the cache: which ones come
// first, a key whose pipe is still on its way, a damaged cache, and the
// record of the pipes played that orders the next load.
#include "MpTest.h"

#include "../src/mp_control/LoadingOrder.h"

#include <algorithm>
#include <sstream>

using mp::test::Category;

namespace {

// Three manuals and a pedal of one rank each, a rank no stop draws, and a
// noise: rank 1 the pedal, 2 the Positif, 3 the Great, 4 the Récit.
mp::OrganModel threeManuals() {
  mp::OrganModel m;
  const auto division = [&m](mp::Id id, const char* name, int manual) {
    mp::Division d;
    d.divisionId = id;
    d.name = name;
    d.manualNumber = manual;
    m.divisions[id] = d;
  };
  division(1, "Pedal", 0);
  division(2, "Positif", 1);
  division(3, "Great", 2);
  division(4, "Swell", 3);
  for (mp::Id r = 1; r <= 6; ++r) {
    mp::Rank rank;
    rank.rankId = r;
    rank.isNoise = r == 6;
    const int low = 36, high = r == 1 ? 67 : 96;
    for (int note = low; note <= high; ++note) {
      mp::Pipe pipe;
      pipe.pipeId = r * 1000 + note;
      pipe.midiNote = note;
      mp::PipeLayer layer;
      mp::AttackSample a;
      a.sample.sampleId = pipe.pipeId * 10;
      layer.attacks.push_back(a);
      mp::ReleaseSample rel;
      rel.sample.sampleId = pipe.pipeId * 10 + 1;
      layer.releases.push_back(rel);
      pipe.layers.push_back(layer);
      rank.pipes.push_back(pipe);
    }
    m.ranks[r] = rank;
    if (r <= 4) {
      mp::Stop s;
      s.stopId = r;
      s.divisionId = r;
      mp::StopRankEntry e;
      e.rankId = r;
      s.ranks.push_back(e);
      m.stops[r] = s;
    }
  }
  return m;
}

int tierOf(const std::vector<std::vector<mp::Id>>& tiers, mp::Id sample) {
  for (size_t t = 0; t < tiers.size(); ++t)
    if (std::find(tiers[t].begin(), tiers[t].end(), sample) != tiers[t].end()) return static_cast<int>(t);
  return -1;
}
size_t samplesIn(const std::vector<std::vector<mp::Id>>& tiers) {
  size_t n = 0;
  for (const auto& t : tiers) n += t.size();
  return n;
}

class LoadingOrderTest final : public mp::test::Test {
public:
  LoadingOrderTest() : Test("functional.load.order", Category::Functional) {}

  void run() override {
    const auto m = threeManuals();
    size_t all = 0;
    for (const auto& [id, rank] : m.ranks) all += rank.pipes.size() * 2;
    mp::PlayedPipes played;
    const auto sample = [](int rank, int note) { return (rank * 1000 + note) * 10; };

    // Main manual: the Great and the pedal, from the middle outwards.
    auto t = mp::loadingTiers(m, mp::LoadFirst::MainManual, played);
    MP_CHECK(samplesIn(t) == all, "every sample is in one tier");
    MP_CHECK(tierOf(t, sample(3, 60)) == 0 && tierOf(t, sample(1, 50)) == 0, "the Great's middle octaves and the pedal's come first");
    MP_CHECK(tierOf(t, sample(3, 60) + 1) == 0, "a pipe's release comes with its attack");
    MP_CHECK(tierOf(t, sample(3, 96)) > 0 && tierOf(t, sample(3, 96)) < tierOf(t, sample(2, 60)), "then the rest of the Great");
    MP_CHECK(tierOf(t, sample(2, 96)) < tierOf(t, sample(4, 60)), "the lowest manual before the third");
    MP_CHECK(tierOf(t, sample(4, 96)) < tierOf(t, sample(5, 60)), "a rank no stop draws after the manuals");
    MP_CHECK(tierOf(t, sample(5, 96)) < tierOf(t, sample(6, 60)), "the noises last");
    MP_CHECK(mp::loadingTiers(m, mp::LoadFirst::LastSession, played) == t, "with nothing played yet, Last session is the same");

    // Whole ranks: one a tier.
    t = mp::loadingTiers(m, mp::LoadFirst::WholeRanks, played);
    MP_CHECK(t.size() == m.ranks.size() && samplesIn(t) == all, "a rank a tier");
    MP_CHECK(tierOf(t, sample(1, 36)) == tierOf(t, sample(1, 67)), "whole");

    // The last session: two pipes of the Swell; the one before, one of the
    // Great.
    played.endSession({{3060, 9}});
    played.endSession({{4040, 1}, {4041, 2}});
    t = mp::loadingTiers(m, mp::LoadFirst::LastSession, played);
    MP_CHECK(samplesIn(t) == all, "every sample is in one tier with a record too");
    MP_CHECK(t[0].size() == 4 && tierOf(t, sample(4, 40)) == 0 && tierOf(t, sample(4, 41)) == 0, "last session's pipes first");
    MP_CHECK(tierOf(t, sample(3, 60)) == 1, "then the ones played before");
    MP_CHECK(tierOf(t, sample(4, 90)) == 2, "then the rest of their ranks");
    MP_CHECK(tierOf(t, sample(1, 50)) == 3, "then as the main manual's order has it");
    t = mp::loadingTiers(m, mp::LoadFirst::MostPlayed, played);
    MP_CHECK(tierOf(t, sample(3, 60)) == 0 && tierOf(t, sample(4, 41)) >= tierOf(t, sample(3, 60)), "the most played first");

    // The record: a session with nothing played changes nothing, the count
    // fades, a pipe long unplayed is forgotten; written and read back.
    const auto before = played.pipes().at(3060).total;
    played.endSession({});
    MP_CHECK(played.pipes().at(3060).total == before && played.pipes().at(4041).last == 2, "a silent session leaves the record");
    std::ostringstream os;
    played.write(os);
    mp::PlayedPipes back;
    std::istringstream is(os.str());
    MP_CHECK(back.read(is) && back.pipes().size() == 3 && back.pipes().at(4041).last == 2 &&
                 std::abs(back.pipes().at(3060).total - before) < 0.06f,
             "the record comes back as it was written");
    for (int i = 0; i < 20; ++i) played.endSession({{4040, 1}});
    MP_CHECK(played.pipes().count(3060) == 0 && played.pipes().count(4040) == 1, "a pipe long unplayed is forgotten");
    std::istringstream other("something else");
    MP_CHECK(!back.read(other) && back.pipes().size() == 3, "a file that is no record changes nothing");
  }
};
static LoadingOrderTest g_loadingOrder;

}  // namespace

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/SampleLibrary.h"

#include <cmath>
#include <cstdlib>
#include <cstring>

namespace {

void writeLoop(const juce::File& f, double hz, int frames, int bits) {
  juce::WavAudioFormat wav;
  juce::StringPairArray meta;
  meta.set("NumSampleLoops", "1");
  meta.set("Loop0Start", juce::String(frames / 3));
  meta.set("Loop0End", juce::String(frames - 100));
  std::unique_ptr<juce::FileOutputStream> os(f.createOutputStream());
  std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os.release(), 48000.0, 1, bits, meta, 0));
  juce::AudioBuffer<float> tone(1, frames);
  for (int i = 0; i < frames; ++i)
    tone.setSample(0, i, 0.3f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * hz * i / 48000.0)));
  w->writeFromAudioSampleBuffer(tone, 0, frames);
}

template <typename T>
bool sameBytes(const T& a, const T& b) {
  return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(*a.data())) == 0);
}

struct Room {
  juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_play_while_loading");
  Room() {
    dir.deleteRecursively();
    dir.createDirectory();
  }
  ~Room() { dir.deleteRecursively(); }
};

class PlayWhileLoadingTest final : public mp::test::Test {
public:
  PlayWhileLoadingTest() : Test("functional.load.play-while-loading", Category::Functional) {}

  static constexpr int kFiles = 40;
  using L = mp::SampleLibrary;

  static int load(L& lib, const Room& room, const mp::OrganModel& model, bool early) {
    lib.setCacheDir(room.dir.getChildFile("cache").getFullPathName().toStdString());
    lib.setCacheMode(L::CacheMode::PerOrgan);
    lib.setCacheIdentity("Early-1", "definition 01|100");
    L::LoadOrder order;
    order.playWhileLoading = early;
    order.tiers = {{31, 32}, {5}};
    lib.setLoadOrder(order);
    lib.holdFill(true);  // the first tier comes in, the rest waits for the test
    const int n = lib.loadAll(model, room.dir.getFullPathName().toStdString(), 0, mp::LoopSelection::Longest).loaded;
    lib.finishCacheWrite(false);
    return n;
  }

  void run() override {
    Room room;
    mp::OrganModel model;
    for (int i = 1; i <= kFiles; ++i) {
      const auto name = "s" + std::to_string(i) + ".wav";
      writeLoop(room.dir.getChildFile(name), 100.0 + 7.0 * i, 6000 + 500 * i, i % 3 == 0 ? 16 : 24);
      mp::SampleRef ref;
      ref.sampleId = i;
      ref.fileName = name;
      model.samples[i] = ref;
    }
    mp::SampleRef shared;
    shared.sampleId = 100;
    shared.fileName = "s7.wav";
    model.samples[100] = shared;

    const std::pair<const char*, std::function<void(L&)>> forms[] = {
        {"as recorded", [](L&) {}},
        {"16-bit", [](L& l) { l.setStorage(mp::SampleStorage::Int16); }},
        {"20-bit", [](L& l) { l.setStorage(mp::SampleStorage::Int20); }},
        {"32-bit float", [](L& l) { l.setStorage(mp::SampleStorage::Float32); }},
        {"coded", [](L& l) { l.setCodeSamples(true); }},
    };
    for (const auto& [name, form] : forms) {
      const std::string n(name);
      room.dir.getChildFile("cache").deleteRecursively();
      L whole, early;
      form(whole);
      form(early);
      MP_CHECK(load(whole, room, model, false) == kFiles + 1, n + ": the files load");
      MP_CHECK(load(early, room, model, true) == kFiles + 1, n + ": the cache opens");

      // The first tier is there; the rest is known, and not there yet.
      MP_CHECK(early.filling().samples == kFiles - 2 && early.filling().samplesTotal == kFiles,
               n + ": two samples are in: " + std::to_string(early.filling().samples) + " to come");
      MP_CHECK(early.provider()(31) != nullptr && early.provider()(32) != nullptr, n + ": those of the first tier");
      MP_CHECK(early.provider()(5) == nullptr && early.provider()(100) == nullptr, n + ": a later one has no sound yet");
      for (int i = 1; i <= kFiles; ++i) {
        const auto *a = whole.describe(i), *b = early.describe(i);
        MP_CHECK(a != nullptr && b != nullptr && a->numFrames == b->numFrames && a->numChannels == b->numChannels &&
                     a->loopStart == b->loopStart && a->loopEnd == b->loopEnd && a->sampleRate == b->sampleRate &&
                     a->fileMidiNote == b->fileMidiNote && a->pcmScale == b->pcmScale,
                 n + ": sample " + std::to_string(i) + " is described before it is in");
      }
      MP_CHECK(std::abs(static_cast<double>(early.residentBytes()) / static_cast<double>(whole.residentBytes()) - 1.0) < 0.02,
               n + ": the memory it will take is known");
      MP_CHECK(early.codedCount() == whole.codedCount(), n + ": and what is compressed");

      early.holdFill(false);
      early.finishFill(false);
      MP_CHECK(early.filling().samples == 0 && !early.fillFailed(), n + ": the rest comes in");
      for (int i = 1; i <= kFiles; ++i) {
        const auto *a = whole.provider()(i), *b = early.provider()(i);
        MP_CHECK(b != nullptr, n + ": sample " + std::to_string(i) + " is in");
        if (b == nullptr) return;
        const bool coded = (a->coded != nullptr) == (b->coded != nullptr) &&
                           (a->coded == nullptr || sameBytes(a->coded->data, b->coded->data));
        MP_CHECK(sameBytes(a->pcm16, b->pcm16) && sameBytes(a->pcm24, b->pcm24) && sameBytes(a->pcm20, b->pcm20) &&
                     sameBytes(a->frames, b->frames) && coded,
                 n + ": sample " + std::to_string(i) + " is as the file has it");
      }
      MP_CHECK(early.provider()(100) == early.provider()(7), n + ": two samples of one file, one buffer");
    }

    // Stopped half way: what is in stays, and nothing hangs.
    {
      L early;
      room.dir.getChildFile("cache").deleteRecursively();
      load(early, room, model, false);
      load(early, room, model, true);
      early.finishFill(true);
      MP_CHECK(early.provider()(31) != nullptr && early.filling().samples == 0, "stopped, with the first samples in");
      early.clear();
      MP_CHECK(early.provider()(31) == nullptr, "and let go");
    }
    // A late sample damaged on the disk: its pipe is silent, the program
    // says so, and the next load reads the files.
    {
      auto caches = room.dir.getChildFile("cache").findChildFiles(juce::File::findFiles, false, "*.mpcache");
      MP_CHECK(caches.size() == 1, "one cache is there");
      if (caches.size() != 1) return;
      juce::MemoryBlock bytes;
      caches[0].loadFileAsData(bytes);
      auto* data = static_cast<char*>(bytes.getData());
      data[bytes.getSize() * 3 / 4] = static_cast<char>(data[bytes.getSize() * 3 / 4] ^ 0x40);
      caches[0].replaceWithData(bytes.getData(), bytes.getSize());
      L early;
      MP_CHECK(load(early, room, model, true) == kFiles + 1, "a cache damaged further on opens");
      early.holdFill(false);
      early.finishFill(false);
      int silent = 0;
      for (int i = 1; i <= kFiles; ++i) silent += early.provider()(i) == nullptr ? 1 : 0;
      MP_CHECK(early.fillFailed() && silent == 1, "one sample is missing, and said: " + std::to_string(silent));
      MP_CHECK(!caches[0].existsAsFile(), "the cache is removed");
      L again;
      MP_CHECK(load(again, room, model, true) == kFiles + 1 && again.filling().samples == 0 && again.provider()(1) != nullptr,
               "the next load reads the files");
    }
  }
};
static PlayWhileLoadingTest g_playWhileLoading;

// Eight pipes of one stop, a file each.
juce::File writeEight(const juce::File& root) {
  const auto defs = root.getChildFile("OrganDefinitions");
  const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
  defs.createDirectory();
  pkg.createDirectory();
  juce::String samples, pipes, layers, attacks;
  for (int i = 0; i < 8; ++i) {
    const juce::String file = "p" + juce::String(i) + ".wav";
    writeLoop(pkg.getChildFile(file), 220.0 + 20.0 * i, 48000, 24);
    samples << "<Sample><SampleID>" << 101 + i << "</SampleID><InstallationPackageID>1</InstallationPackageID><SampleFilename>" << file
            << "</SampleFilename></Sample>";
    pipes << "<Pipe_SoundEngine01><PipeID>" << 301 + i << "</PipeID><RankID>201</RankID><NormalMIDINoteNumber>" << 36 + i
          << "</NormalMIDINoteNumber></Pipe_SoundEngine01>";
    layers << "<Pipe_SoundEngine01_Layer><LayerID>" << 401 + i << "</LayerID><PipeID>" << 301 + i << "</PipeID></Pipe_SoundEngine01_Layer>";
    attacks << "<Pipe_SoundEngine01_AttackSample><UniqueID>" << 501 + i << "</UniqueID><LayerID>" << 401 + i << "</LayerID><SampleID>"
            << 101 + i << "</SampleID></Pipe_SoundEngine01_AttackSample>";
  }
  const auto odf = defs.getChildFile("eight.Organ_Hauptwerk_xml");
  odf.replaceWithText(
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
      "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Eight</Identification_Name>"
      "<Identification_UniqueOrganID>1844</Identification_UniqueOrganID></_General></ObjectList>"
      "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
      "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
      "<ObjectList ObjectType=\"Sample\">" + samples + "</ObjectList>"
      "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>A</Name></Rank></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01\">" + pipes + "</ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">" + layers + "</ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">" + attacks + "</ObjectList>"
      "<ObjectList ObjectType=\"Keyboard\"><Keyboard><KeyboardID>701</KeyboardID><Name>I</Name>"
      "<DefaultInputOutputKeyboardAsgnCode>1</DefaultInputOutputKeyboardAsgnCode>"
      "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard></ObjectList>"
      "<ObjectList ObjectType=\"Division\"><Division><DivisionID>801</DivisionID><Name>G</Name></Division></ObjectList>"
      "<ObjectList ObjectType=\"KeyAction\"><KeyAction><SourceKeyboardID>701</SourceKeyboardID>"
      "<DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>801</DestDivisionID>"
      "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode>"
      "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction></ObjectList>"
      "<ObjectList ObjectType=\"Stop\"><Stop><StopID>901</StopID><Name>A</Name><DivisionID>801</DivisionID>"
      "<ControllingSwitchID>1101</ControllingSwitchID></Stop></ObjectList>"
      "<ObjectList ObjectType=\"StopRank\"><StopRank><StopID>901</StopID><RankID>201</RankID>"
      "<MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
      "<NumberOfMappedDivisionInputNodes>8</NumberOfMappedDivisionInputNodes></StopRank></ObjectList>"
      "<ObjectList ObjectType=\"Switch\"><Switch><SwitchID>1101</SwitchID><Name>A</Name><Latching>Y</Latching></Switch></ObjectList>"
      "</Hauptwerk>");
  return odf;
}

class KeyBeforeItsPipeTest final : public mp::test::Test {
public:
  KeyBeforeItsPipeTest() : Test("functional.load.key-before-its-pipe", Category::Functional) {}

  // One block with these messages, and its loudest sample.
  static float block(mp::MasterpieceProcessor& p, std::initializer_list<juce::MidiMessage> messages = {}) {
    juce::AudioBuffer<float> buf(2, 256);
    buf.clear();
    juce::MidiBuffer m;
    for (const auto& one : messages) m.addEvent(one, 0);
    p.processBlock(buf, m);
    return buf.getMagnitude(0, 256);
  }

  void run() override {
    Room room;
    const auto odf = writeEight(room.dir);
    const auto start = [&](mp::MasterpieceProcessor& p) {
      p.setCacheDirectory(room.dir.getChildFile("cache"));
      p.setCacheMode(mp::SampleLibrary::CacheMode::PerOrgan);
      p.prepareToPlay(48000.0, 256);
      const bool ok = p.loadOrgan(odf, 0, false).ok;
      p.setStopEngaged(901, true);
      return ok;
    };
    {
      // The first load reads the files; keys 38 and 39 are played.
      mp::MasterpieceProcessor p;
      MP_CHECK(start(p) && p.samplesFilling().samples == 0, "the first load reads every file");
      block(p, {juce::MidiMessage::noteOn(1, 38, 0.8f), juce::MidiMessage::noteOn(1, 39, 0.8f)});
      block(p, {juce::MidiMessage::noteOff(1, 38), juce::MidiMessage::noteOff(1, 39)});
      block(p, {juce::MidiMessage::noteOn(1, 39, 0.8f)});
      block(p, {juce::MidiMessage::noteOff(1, 39)});
      p.savePlayedPipes(true);
    }
    {
      mp::MasterpieceProcessor p;
      p.holdSampleFill(true);
      MP_CHECK(start(p), "the second load opens the cache");
      MP_CHECK(p.playedPipesKnown() == 2, "the pipes played are remembered: " + std::to_string(p.playedPipesKnown()));
      MP_CHECK(p.samplesFilling().samples == 6, "and in memory first, the other six to come: " +
                                                    std::to_string(p.samplesFilling().samples));
      // A pipe that is in sounds at once.
      block(p, {juce::MidiMessage::noteOn(1, 38, 0.8f)});
      MP_CHECK(block(p) > 0.01f, "a pipe of the last session sounds");
      block(p, {juce::MidiMessage::noteOff(1, 38)});
      for (int i = 0; i < 400; ++i) block(p);
      MP_CHECK(block(p) < 0.0001f, "silence");
      // Two on their way: silent, one let go before it comes.
      block(p, {juce::MidiMessage::noteOn(1, 36, 0.8f), juce::MidiMessage::noteOn(1, 42, 0.8f)});
      for (int i = 0; i < 20; ++i) block(p);
      MP_CHECK(block(p) < 0.0001f, "a pipe on its way is silent");
      block(p, {juce::MidiMessage::noteOff(1, 42)});
      p.holdSampleFill(false);
      p.finishLoadingSamples();
      float loudest = 0.0f;
      for (int i = 0; i < 40; ++i) loudest = std::max(loudest, block(p));
      MP_CHECK(loudest > 0.01f, "the held key sounds once its pipe is in");
      MP_CHECK(p.voiceEngine().activeVoiceCount() == 1, "the key let go does not: " +
                                                            std::to_string(p.voiceEngine().activeVoiceCount()) + " voices");
      block(p, {juce::MidiMessage::noteOff(1, 36)});
      for (int i = 0; i < 400; ++i) block(p);
      MP_CHECK(block(p) < 0.0001f, "and it stops with its key");
      p.forgetPlayedPipes();
    }
    {
      // Off: everything in memory before the organ opens.
      mp::MasterpieceProcessor p;
      p.setPlayWhileLoading(false);
      MP_CHECK(start(p) && p.samplesFilling().samples == 0 && p.playedPipesKnown() == 0,
               "off, the organ opens with every pipe, and the record is gone");
      p.setPlayWhileLoading(true);
    }
  }
};
static KeyBeforeItsPipeTest g_keyBeforeItsPipe;

// How soon a real organ opens from its cache, run by hand: MP_PROBE_ODF names
// the definition. A first load writes the cache, packed with Adaptive, and a
// few chords leave a record of the pipes played. Then the organ opens with
// everything in memory, and with each choice of Load first.
class OpenRealOrganProbe final : public mp::test::Test {
public:
  OpenRealOrganProbe() : Test("probe.load.play-while-loading", Category::Functional) {}

  void run() override {
    const char* odf = std::getenv("MP_PROBE_ODF");
    if (odf == nullptr) return;
    Room room;
    const auto seconds = [](double from) { return (juce::Time::getMillisecondCounterHiRes() - from) / 1000.0; };
    const auto open = [&](mp::MasterpieceProcessor& p) {
      p.licenceAsker = [](const std::string&, const std::string&) { return true; };
      p.setCacheDirectory(room.dir.getChildFile("cache"));
      p.setCacheMode(mp::SampleLibrary::CacheMode::PerOrgan);
      p.setCodeSamples(true);
      p.setCodeLevel(mp::SplitRiceLevel::Adaptive);
      p.prepareToPlay(48000.0, 256);
      const auto loaded = p.loadOrgan(juce::File(juce::String::fromUTF8(odf)), 0, false);
      MP_CHECK(loaded.ok && !loaded.incomplete, "the whole organ loads");
    };
    {
      mp::MasterpieceProcessor p;
      const double from = juce::Time::getMillisecondCounterHiRes();
      open(p);
      std::printf("    open: first load, from the files %.1f s\n", seconds(from));
      while (p.cacheWriting()) juce::Thread::sleep(50);
      std::printf("    open: cache written after %.1f s, %.0f MB\n", seconds(from),
                  static_cast<double>(p.sampleLibrary().residentBytes()) / 1048576.0);
      for (const auto& [id, stop] : p.organModel().stops) p.setStopEngaged(id, true);
      juce::AudioBuffer<float> buf(2, 256);
      for (int chord = 0; chord < 8; ++chord)
        for (const bool on : {true, false}) {
          juce::MidiBuffer m;
          for (const int key : {48, 55, 60, 64, 67})
            m.addEvent(on ? juce::MidiMessage::noteOn(1, key + chord, 0.8f) : juce::MidiMessage::noteOff(1, key + chord), 0);
          for (int i = 0; i < 40; ++i) {
            buf.clear();
            p.processBlock(buf, m);
            m.clear();
          }
        }
      p.savePlayedPipes(true);
    }
    const auto timed = [&](const char* name, bool early, mp::LoadFirst first) {
      mp::MasterpieceProcessor p;
      p.setPlayWhileLoading(early);
      p.setLoadFirst(first);
      const double from = juce::Time::getMillisecondCounterHiRes();
      open(p);
      const double opened = seconds(from);
      const auto left = p.samplesFilling();
      while (p.samplesFilling().samples > 0) juce::Thread::sleep(5);
      std::printf("    open: %-14s opens in %.2f s with %d samples to come, all in after %.2f s, %d pipes on record\n", name,
                  opened, static_cast<int>(left.samples), seconds(from), p.playedPipesKnown());
      MP_CHECK(!p.samplesFillFailed(), "every sample came in");
    };
    // The first reads the cache from the disk into the system's own memory.
    for (int round = 0; round < 2; ++round) {
      timed("everything", false, mp::LoadFirst::LastSession);
      timed("last session", true, mp::LoadFirst::LastSession);
      timed("most played", true, mp::LoadFirst::MostPlayed);
      timed("main manual", true, mp::LoadFirst::MainManual);
      timed("whole ranks", true, mp::LoadFirst::WholeRanks);
    }
  }
};
static OpenRealOrganProbe g_openRealOrgan;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
