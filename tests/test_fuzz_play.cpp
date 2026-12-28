// The whole program under random hands: an audio thread that never stops,
// random MIDI into it, and meanwhile organs opened, cancelled and opened
// again, settings changed, frames stored and called, stops kept on. The sound
// stays finite, and once every key is up and every stop is in, it is silent.
// Then settings files with random words in them, read at a start.
//
//   MP_FUZZ_SECONDS=600 MP_FUZZ_SEED=7 mp_tests --only functional.fuzz
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <random>
#include <thread>

namespace {

using mp::test::Category;

struct Dice {
  std::mt19937 rng;
  explicit Dice(uint32_t seed) : rng(seed) {}
  int in(int low, int high) { return low + static_cast<int>(rng() % static_cast<uint32_t>(high - low + 1)); }
  bool one(int of) { return in(1, of) == 1; }
  double real(double low, double high) { return low + (high - low) * (rng() / 4294967295.0); }
};
double fuzzSeconds() {
  const char* s = std::getenv("MP_FUZZ_SECONDS");
  return s != nullptr ? std::atof(s) : 0.0;
}
uint32_t fuzzSeed() {
  const char* s = std::getenv("MP_FUZZ_SEED");
  return s != nullptr ? static_cast<uint32_t>(std::strtoul(s, nullptr, 10)) : 1u;
}

struct Room {
  juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("mp_fuzz_play", {}, true);
  Room() { dir.createDirectory(); }
  ~Room() { dir.deleteRecursively(); }
};

constexpr int kRanks = 4, kPipes = 14, kFirstKey = 48;

// Two manuals and a pedal of real rows: four ranks of fourteen pipes, each
// with a release of its own, and a coupler from the second manual.
juce::File writeOrgan(const juce::File& root, int number, Dice& d) {
  const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile(juce::String(number).paddedLeft('0', 6));
  const auto defs = root.getChildFile("OrganDefinitions");
  pkg.createDirectory();
  defs.createDirectory();
  juce::WavAudioFormat wav;
  const auto write = [&](const juce::String& name, int frames, bool release) {
    juce::StringPairArray meta;
    if (!release) {
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", juce::String(frames / 3));
      meta.set("Loop0End", juce::String(frames - 200));
    }
    const int channels = d.one(3) ? 1 : 2, bits = d.one(2) ? 16 : 24;
    std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile(name).createOutputStream());
    std::unique_ptr<juce::AudioFormatWriter> w(
        wav.createWriterFor(os.release(), 48000.0, static_cast<unsigned>(channels), bits, meta, 0));
    juce::AudioBuffer<float> tone(channels, frames);
    const double hz = d.real(80.0, 1500.0);
    for (int c = 0; c < channels; ++c)
      for (int i = 0; i < frames; ++i)
        tone.setSample(c, i, static_cast<float>(0.1 * (release ? 1.0 - static_cast<double>(i) / frames : 1.0) * std::sin(6.283185307 * hz * i / 48000.0)));
    w->writeFromAudioSampleBuffer(tone, 0, frames);
  };
  juce::String samples, ranks, pipes, layers, attacks, releases, stops, stopRanks, switches;
  for (int r = 0; r < kRanks; ++r) {
    ranks << "<Rank><RankID>" << 201 + r << "</RankID><Name>R" << r << "</Name></Rank>";
    stops << "<Stop><StopID>" << 901 + r << "</StopID><Name>S" << r << "</Name><DivisionID>" << 801 + r % 2
          << "</DivisionID><ControllingSwitchID>" << 1101 + r << "</ControllingSwitchID></Stop>";
    switches << "<Switch><SwitchID>" << 1101 + r << "</SwitchID><Name>S" << r << "</Name><Latching>Y</Latching></Switch>";
    stopRanks << "<StopRank><StopID>" << 901 + r << "</StopID><RankID>" << 201 + r << "</RankID>"
              << "<MIDINoteNumOfFirstMappedDivisionInputNode>" << kFirstKey << "</MIDINoteNumOfFirstMappedDivisionInputNode>"
              << "<NumberOfMappedDivisionInputNodes>" << kPipes << "</NumberOfMappedDivisionInputNodes></StopRank>";
    for (int p = 0; p < kPipes; ++p) {
      const int id = 1000 * (r + 1) + p;
      for (const bool rel : {false, true}) {
        const juce::String file = juce::String(id) + (rel ? "r.wav" : ".wav");
        write(file, rel ? d.in(2000, 30000) : d.in(8000, 60000), rel);
        samples << "<Sample><SampleID>" << id * 10 + (rel ? 1 : 0) << "</SampleID><InstallationPackageID>" << number
                << "</InstallationPackageID><SampleFilename>" << file << "</SampleFilename></Sample>";
      }
      pipes << "<Pipe_SoundEngine01><PipeID>" << id << "</PipeID><RankID>" << 201 + r << "</RankID><NormalMIDINoteNumber>" << kFirstKey + p
            << "</NormalMIDINoteNumber></Pipe_SoundEngine01>";
      layers << "<Pipe_SoundEngine01_Layer><LayerID>" << id << "</LayerID><PipeID>" << id << "</PipeID></Pipe_SoundEngine01_Layer>";
      attacks << "<Pipe_SoundEngine01_AttackSample><UniqueID>" << id << "</UniqueID><LayerID>" << id << "</LayerID><SampleID>" << id * 10
              << "</SampleID></Pipe_SoundEngine01_AttackSample>";
      releases << "<Pipe_SoundEngine01_ReleaseSample><UniqueID>" << id << "</UniqueID><LayerID>" << id << "</LayerID><SampleID>" << id * 10 + 1
               << "</SampleID></Pipe_SoundEngine01_ReleaseSample>";
    }
  }
  juce::String keyboards, divisions, actions;
  for (int k = 0; k < 2; ++k) {
    keyboards << "<Keyboard><KeyboardID>" << 701 + k << "</KeyboardID><Name>K" << k << "</Name><DefaultInputOutputKeyboardAsgnCode>" << k + 1
              << "</DefaultInputOutputKeyboardAsgnCode><KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys>"
                 "<KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>";
    divisions << "<Division><DivisionID>" << 801 + k << "</DivisionID><Name>D" << k << "</Name></Division>";
    actions << "<KeyAction><SourceKeyboardID>" << 701 + k << "</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision>"
            << "<DestDivisionID>" << 801 + k << "</DestDivisionID><ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode>"
            << "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>";
  }
  actions << "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>Y</DestIsKeyboardNotDivision>"
             "<DestKeyboardID>702</DestKeyboardID><ConditionSwitchID>1120</ConditionSwitchID><ActionTypeCode>1</ActionTypeCode>"
             "<ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>";
  switches << "<Switch><SwitchID>1120</SwitchID><Name>II/I</Name><Latching>Y</Latching></Switch>";
  const auto odf = defs.getChildFile("fuzz" + juce::String(number) + ".Organ_Hauptwerk_xml");
  const auto list = [](const char* type, const juce::String& body) {
    return "<ObjectList ObjectType=\"" + juce::String(type) + "\">" + body + "</ObjectList>";
  };
  odf.replaceWithText("<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">" +
                      list("_General", "<_General><Identification_Name>Fuzz " + juce::String(number) +
                                           "</Identification_Name><Identification_UniqueOrganID>" + juce::String(9100 + number) +
                                           "</Identification_UniqueOrganID></_General>") +
                      list("RequiredInstallationPackage", "<RequiredInstallationPackage><InstallationPackageID>" + juce::String(number) +
                                                              "</InstallationPackageID><Name>P</Name></RequiredInstallationPackage>") +
                      list("Sample", samples) + list("Rank", ranks) + list("Pipe_SoundEngine01", pipes) +
                      list("Pipe_SoundEngine01_Layer", layers) + list("Pipe_SoundEngine01_AttackSample", attacks) +
                      list("Pipe_SoundEngine01_ReleaseSample", releases) + list("Keyboard", keyboards) + list("Division", divisions) +
                      list("KeyAction", actions) + list("Stop", stops) + list("StopRank", stopRanks) + list("Switch", switches) +
                      "</Hauptwerk>");
  return odf;
}

// The sound device: blocks one after another on a thread of its own, with
// random keys and controllers, some of them nonsense.
class Device {
public:
  Device(mp::MasterpieceProcessor& p, uint32_t seed) : p_(p), dice_(seed) {}
  void start() {
    thread_ = std::thread([this] { run(); });
  }
  ~Device() { stop(); }
  void stop() {
    stop_.store(true);
    if (thread_.joinable()) thread_.join();
  }
  // Every key up, and no more of them.
  void handsOff() { handsOff_.store(true); }
  std::string wrong() {
    const std::lock_guard<std::mutex> lock(mutex_);
    return wrong_;
  }
  float loudestLately() { return loudest_.exchange(0.0f); }
  uint64_t blocks() const { return blocks_.load(); }

private:
  juce::MidiMessage anything() {
    const int ch = dice_.in(1, 3);
    switch (dice_.in(0, 11)) {
      case 0: return juce::MidiMessage::controllerEvent(ch, dice_.in(0, 127), dice_.in(0, 127));
      case 1: return juce::MidiMessage::programChange(ch, dice_.in(0, 127));
      case 2: return juce::MidiMessage::pitchWheel(ch, dice_.in(0, 16383));
      case 3: return dice_.one(6) ? juce::MidiMessage::allNotesOff(ch) : juce::MidiMessage::noteOn(ch, dice_.in(0, 127), 0.5f);
      case 4: {
        juce::uint8 bytes[24];
        const int n = dice_.in(1, 24);
        for (int i = 0; i < n; ++i) bytes[i] = static_cast<juce::uint8>(dice_.in(0, 127));
        return juce::MidiMessage::createSysExMessage(bytes, n);
      }
      default: break;
    }
    const int note = kFirstKey + dice_.in(-2, kPipes + 1);
    return dice_.one(2) ? juce::MidiMessage::noteOn(dice_.in(1, 2), note, static_cast<float>(dice_.real(0.0, 1.0)))
                        : juce::MidiMessage::noteOff(dice_.in(1, 2), note);
  }
  void run() {
    juce::AudioBuffer<float> buf(2, 256);
    bool released = false;
    while (!stop_.load()) {
      const int n = dice_.one(3) ? dice_.in(1, 256) : 256;
      juce::AudioBuffer<float> block(buf.getArrayOfWritePointers(), 2, n);
      block.clear();
      juce::MidiBuffer midi;
      if (!handsOff_.load()) {
        for (int m = dice_.one(3) ? dice_.in(0, 6) : 0; m > 0; --m) midi.addEvent(anything(), dice_.in(0, n - 1));
      } else if (!released) {
        released = true;
        for (int ch = 1; ch <= 3; ++ch)
          for (int k = 0; k < 128; ++k) midi.addEvent(juce::MidiMessage::noteOff(ch, k), 0);
      }
      {
        // As the program's own player does it.
        const juce::ScopedLock lock(p_.getCallbackLock());
        p_.processBlock(block, midi);
      }
      for (int c = 0; c < 2; ++c)
        for (int i = 0; i < n; ++i) {
          const float v = block.getSample(c, i);
          if (!std::isfinite(v) || std::abs(v) > 200.0f) {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (wrong_.empty()) wrong_ = "the sound is " + std::to_string(v) + " in block " + std::to_string(blocks_.load());
          }
        }
      const float now = block.getMagnitude(0, n);
      float before = loudest_.load();
      while (now > before && !loudest_.compare_exchange_weak(before, now)) {}
      blocks_.fetch_add(1);
      if (dice_.one(3)) std::this_thread::sleep_for(std::chrono::microseconds(dice_.in(50, 1500)));
    }
  }
  mp::MasterpieceProcessor& p_;
  Dice dice_;
  std::thread thread_;
  std::atomic<bool> stop_{false}, handsOff_{false};
  std::atomic<float> loudest_{0.0f};
  std::atomic<uint64_t> blocks_{0};
  std::mutex mutex_;
  std::string wrong_;
};

void loadingSettings(mp::MasterpieceProcessor& p, Dice& d) {
  const mp::SampleStorage storages[] = {mp::SampleStorage::Int24, mp::SampleStorage::Int16, mp::SampleStorage::Int20, mp::SampleStorage::Float32};
  p.setSampleStorage(storages[d.in(0, 3)]);
  p.setCodeSamples(d.one(2));
  const mp::SplitRiceLevel levels[] = {mp::SplitRiceLevel::Adaptive, mp::SplitRiceLevel::Light, mp::SplitRiceLevel::Medium};
  p.setCodeLevel(levels[d.in(0, 2)]);
  p.setLoadMono(d.one(5));
  p.setStreamReleases(d.one(4));
  p.setShortReleases(d.one(3));
  p.setMonoPedal(d.one(3));
  std::set<mp::Id> mono;
  for (int r = 0; r < kRanks; ++r)
    if (d.one(3)) mono.insert(201 + r);
  p.setMonoRanks(mono);
  p.setPlayWhileLoading(!d.one(5));
  p.setKeepMostUsed(!d.one(3));
  p.setLoadFirst(static_cast<mp::LoadFirst>(d.in(1, 4)));
  p.setCountPlayed(!d.one(4));
  for (const char* key : {"storage", "compress", "mono", "stream"}) p.overrideSetting(key);
  // At times a memory that holds part of the organ.
  const int64_t voices = p.voicePoolBytes(p.voicePool(), mp::MasterpieceProcessor::kShortestRingSeconds);
  p.overrideMemoryLimitMB(d.one(3) ? static_cast<int>(voices / (1024 * 1024)) + d.in(2, 14) : 0);
}

class FuzzPlayTest final : public mp::test::Test {
public:
  FuzzPlayTest() : Test("functional.fuzz.play", Category::Functional) {}

  static void act(mp::MasterpieceProcessor& p, Dice& d, const juce::File (&odfs)[2], juce::MemoryBlock& state) {
    const auto stop = [&] { return static_cast<mp::Id>(901 + d.in(0, kRanks - 1)); };
    switch (d.in(0, 33)) {
      case 0:
      case 1:
        loadingSettings(p, d);
        p.loadOrgan(odfs[d.in(0, 1)], d.one(5) ? 4000 : 0, false);
        break;
      case 2: p.stopLoadingSamples(); break;
      case 3: p.holdSampleFill(true); break;
      case 4: p.holdSampleFill(false); break;
      case 5:
        p.holdSampleFill(false);
        p.finishLoadingSamples();
        break;
      case 6: p.savePlayedPipes(d.one(2)); break;
      case 7: p.forgetPlayedPipes(); break;
      case 8: p.setKeptOn(static_cast<mp::Id>(1101 + d.in(0, kRanks)), d.one(2)); break;
      case 9: p.stepperOff(); break;
      case 10: p.stepperHundred(d.in(-1, 101)); break;
      case 11: p.stepperDigit(d.in(0, 9)); break;
      case 12: p.setCaptureMode(d.one(2)); break;
      case 13: p.stepperNext(); break;
      case 14: p.stepperPrev(); break;
      case 15: d.one(2) ? p.stepperInsertFrame() : p.stepperDeleteFrame(); break;
      case 16: p.pressGeneral(d.in(0, 12)); break;
      case 17: p.pressGeneralCancel(); break;
      case 18: p.stepMasterVolume(d.one(2) ? 1 : -1); break;
      case 19: p.setVolumeButtons(static_cast<float>(d.real(0.1, 12.0)), static_cast<float>(d.real(-80.0, 0.0)), static_cast<float>(d.real(-20.0, 12.0))); break;
      case 20: p.setWindDarkening(static_cast<float>(d.real(-0.5, 3.0))); break;
      case 21: p.setTranspose(d.in(-12, 12)); break;
      case 22: p.gotoCrescendoStep(d.in(-1, 40)); break;
      case 23: p.setPlayersCrescendoAlways(d.one(2)); break;
      case 24:
        p.setScopedCount(d.in(0, 20));
        p.setShowScope(d.one(2));
        p.setScopeArmed(d.one(2));
        break;
      case 25: p.getStateInformation(state); break;
      case 26:
        if (state.getSize() > 0) p.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        break;
      case 27: p.saveEverything(); break;
      case 28: d.one(2) ? p.saveLoadingForOrgan() : p.saveLoadingForAll(); break;
      case 29: p.deleteOwnLoading(); break;
      case 30:
        p.setFrameButtons(d.in(0, 120));
        p.setStopGlow(d.one(2));
        break;
      default: p.setStopEngaged(stop(), !d.one(3)); break;
    }
    // What the windows ask as they are drawn.
    (void)p.loadedShareOfStops();
    (void)p.samplesFilling();
    (void)p.samplesLeftOnDisk();
    (void)p.sampleLibrary().residentBytes();
  }

  void round(uint32_t seed) {
    Dice d(seed);
    Room room;
    const juce::File odfs[2] = {writeOrgan(room.dir, 1, d), writeOrgan(room.dir, 2, d)};
    const std::string about = "seed " + std::to_string(seed) + ": ";
    mp::MasterpieceProcessor p;
    p.setCacheDirectory(room.dir.getChildFile("cache"));
    p.setCacheMode(d.one(4) ? mp::SampleLibrary::CacheMode::Off : mp::SampleLibrary::CacheMode::PerOrgan);
    p.setPlayConfigDetails(0, 2, 48000.0, 256);
    p.prepareToPlay(48000.0, 256);
    Device device(p, seed * 101u);
    device.start();
    loadingSettings(p, d);
    MP_CHECK(p.loadOrgan(odfs[0], 0, false).ok, about + "the organ opens");
    juce::MemoryBlock state;
    for (int i = d.in(40, 120); i > 0; --i) {
      act(p, d, odfs, state);
      if (d.one(3)) juce::Thread::sleep(d.in(0, 12));
      const auto wrong = device.wrong();
      MP_CHECK(wrong.empty(), about + wrong);
    }
    // Hands off, stops in: silence follows.
    p.holdSampleFill(false);
    device.handsOff();
    p.setCaptureMode(false);
    p.setTranspose(0);
    for (int s = 0; s <= kRanks; ++s) p.setKeptOn(static_cast<mp::Id>(1101 + s), false);
    for (int s = 0; s < kRanks; ++s) p.setStopEngaged(static_cast<mp::Id>(901 + s), false);
    bool silent = false;
    int voices = 0;
    for (int wait = 0; wait < 60 && !silent; ++wait) {
      const uint64_t from = device.blocks();
      while (device.blocks() < from + 400) juce::Thread::sleep(2);
      const juce::ScopedLock lock(p.getCallbackLock());
      voices = p.voiceEngine().activeVoiceCount();
      silent = device.loudestLately() < 0.0001f && voices == 0;
    }
    device.stop();
    MP_CHECK(device.wrong().empty(), about + device.wrong());
    MP_CHECK(silent, about + "silence after every key is up: " + std::to_string(voices) + " voices, " +
                         std::to_string(device.loudestLately()));
    // And it still plays: a key on a stop, whatever went before.
    loadingSettings(p, d);
    p.overrideMemoryLimitMB(0);
    MP_CHECK(p.loadOrgan(odfs[1], 0, false).ok, about + "an organ opens after it all");
    p.finishLoadingSamples();
    p.stopLoadingSamples();
  }

  void run() override {
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(fuzzSeconds());
    uint32_t seed = fuzzSeed();
    int rounds = 0;
    do {
      round(seed++);
      ++rounds;
    } while (rounds < 3 || std::chrono::steady_clock::now() < end);
    std::printf("    fuzz: %d rounds from seed %u\n", rounds, fuzzSeed());
  }
};
FuzzPlayTest g_fuzzPlay;

// Settings files with values out of range, lines cut and words from
// elsewhere: the program starts, an organ opens and plays, and what it
// writes back it reads the same.
class FuzzSettingsTest final : public mp::test::Test {
public:
  FuzzSettingsTest() : Test("functional.fuzz.settings", Category::Functional) {}

  static juce::String spoil(const juce::String& text, Dice& d) {
    auto lines = juce::StringArray::fromLines(text);
    const char* words[] = {"0", "-1", "1", "2", "999999999", "-2147483649", "1e39", "nan", "inf", "-inf", "", " ", "x", "0.5", "\"", "|", "32",
                           "\xc3\xa9", "4294967296", "0 0 0 0 0 0 0 0 0 0 0 0"};
    const auto word = [&] { return juce::String::fromUTF8(words[d.in(0, static_cast<int>(std::size(words)) - 1)]); };
    for (int n = d.in(1, 12); n > 0; --n) {
      if (lines.isEmpty()) break;
      const int i = d.in(0, lines.size() - 1);
      auto parts = juce::StringArray::fromTokens(lines[i], " ", "");
      switch (d.in(0, 6)) {
        case 0: lines.remove(i); break;
        case 1: lines.insert(i, lines[d.in(0, lines.size() - 1)]); break;
        case 2: lines.set(i, lines[i].substring(0, d.in(0, lines[i].length()))); break;
        case 3: lines.set(i, juce::String::repeatedString("9", d.in(1, 400))); break;
        default:
          if (parts.size() > 1) parts.set(d.in(1, parts.size() - 1), word());
          else parts.add(word());
          lines.set(i, parts.joinIntoString(" "));
      }
    }
    return lines.joinIntoString("\n");
  }

  void round(uint32_t seed) {
    Dice d(seed);
    Room room;
    const auto odf = writeOrgan(room.dir, 1, d);
    const std::string about = "seed " + std::to_string(seed) + ": ";
    juce::File global;
    juce::String good;
    juce::MemoryBlock state;
    const auto fresh = [&](mp::MasterpieceProcessor& p) {
      p.setCacheDirectory(room.dir.getChildFile("cache"));
      p.setCacheMode(mp::SampleLibrary::CacheMode::Off);
      p.setPlayConfigDetails(0, 2, 48000.0, 256);
      p.prepareToPlay(48000.0, 256);
    };
    {
      mp::MasterpieceProcessor p;
      global = p.globalSettingsFile();
      global.deleteFile();
      fresh(p);
      loadingSettings(p, d);
      p.setVolumeButtons(2.0f, -40.0f, 6.0f);
      p.setStopGlow(true);
      p.setFrameButtons(40);
      p.setPlayersCrescendoAlways(true);
      MP_CHECK(p.loadOrgan(odf, 0, false).ok, about + "the organ opens");
      p.setKeptOn(1101, true);
      p.setWindDarkening(0.4f);
      p.setCaptureMode(true);
      p.stepperDigit(3);
      p.setCaptureMode(false);
      p.saveEverything();
      p.getStateInformation(state);
      good = global.loadFileAsString();
    }
    for (int k = 0; k < 4; ++k) {
      global.replaceWithText(spoil(good, d));
      // The organ's own files too.
      juce::Array<juce::File> own;
      mp::dataFolder().findChildFiles(own, juce::File::findFiles, true, "*");
      std::vector<std::pair<juce::File, juce::MemoryBlock>> kept;
      for (const auto& f : own) {
        if (f == global || f.getSize() > 200000 || f.getSize() == 0 || f.hasFileExtension("log;txt;wav") || !d.one(2)) continue;
        juce::MemoryBlock b;
        f.loadFileAsData(b);
        kept.push_back({f, b});
        if (d.one(2)) f.replaceWithText(spoil(b.toString(), d));
        else {
          for (int n = d.in(1, 8); n > 0; --n) b[static_cast<size_t>(d.in(0, static_cast<int>(b.getSize()) - 1))] = static_cast<char>(d.in(0, 255));
          f.replaceWithData(b.getData(), b.getSize());
        }
      }
      {
        mp::MasterpieceProcessor p;
        p.loadGlobalDefaults();
        fresh(p);
        MP_CHECK(p.loadOrgan(odf, 0, false).ok, about + "an organ opens with a spoilt settings file");
        juce::MemoryBlock bad(state);
        for (int n = d.in(0, 6); n > 0 && bad.getSize() > 0; --n)
          bad[static_cast<size_t>(d.in(0, static_cast<int>(bad.getSize()) - 1))] = static_cast<char>(d.in(0, 255));
        if (d.one(2)) p.setStateInformation(bad.getData(), static_cast<int>(bad.getSize()));
        p.setStopEngaged(901, true);
        juce::AudioBuffer<float> buf(2, 256);
        for (int b = 0; b < 40; ++b) {
          juce::MidiBuffer m;
          if (b == 2) m.addEvent(juce::MidiMessage::noteOn(1, 50, 0.8f), 0);
          if (b == 30) m.addEvent(juce::MidiMessage::noteOff(1, 50), 0);
          buf.clear();
          p.processBlock(buf, m);
          for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 256; ++i) MP_CHECK(std::isfinite(buf.getSample(c, i)), about + "the sound is a number");
        }
        for (int i = 0; i < 5; ++i) p.stepMasterVolume(d.one(2) ? 1 : -1);
        (void)p.stepperHundred(d.in(0, 99));
        p.saveEverything();
      }
      const auto written = global.loadFileAsString();
      {
        mp::MasterpieceProcessor p;
        p.loadGlobalDefaults();
        p.saveEverything();
        const auto was = juce::StringArray::fromLines(written), now = juce::StringArray::fromLines(global.loadFileAsString());
        juce::String other;
        for (const auto& l : was) if (!now.contains(l)) other << " -" << l;
        for (const auto& l : now) if (!was.contains(l)) other << " +" << l;
        MP_CHECK(other.isEmpty(), about + "what it writes it reads back the same:" + other.substring(0, 300).toStdString());
      }
      for (const auto& [f, b] : kept) f.replaceWithData(b.getData(), b.getSize());
    }
    global.deleteFile();
  }

  void run() override {
    // As the program starts, for a file holds only what differs from that.
    mp::MasterpieceProcessor::setPlayWhileLoadingForTests(true);
    const struct Back {
      ~Back() { mp::MasterpieceProcessor::setPlayWhileLoadingForTests(false); }
    } back;
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(fuzzSeconds());
    uint32_t seed = fuzzSeed();
    int rounds = 0;
    do {
      round(seed++);
      ++rounds;
    } while (rounds < 3 || std::chrono::steady_clock::now() < end);
    std::printf("    fuzz: %d rounds from seed %u\n", rounds, fuzzSeed());
  }
};
FuzzSettingsTest g_fuzzSettings;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
