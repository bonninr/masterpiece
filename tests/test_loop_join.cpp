// A loop whose two ends are out of step: its fade would cancel the held note
// for a moment at every wrap, so the load moves the loop's start into step.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

using mp::test::Category;
constexpr double kPi = 3.14159265358979323846;
constexpr double kRate = 48000.0;
constexpr int kBlock = 256;

// Five pipes of one tone each, a hundred frames a period, on keys 60 to 64: a
// loop half a period out of step, the same beside a sound loop, a sound loop
// alone, a loop whose end is sharper than its start, so that no place is in
// step for the whole fade, and the same beside a sound loop.
struct LoopOrgan {
  juce::File odf;
  static constexpr int kPeriod = 100;
  static constexpr int kPipes = 5;
  explicit LoopOrgan(const juce::File& root) {
    root.deleteRecursively();
    const auto defs = root.getChildFile("OrganDefinitions");
    const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    defs.createDirectory();
    pkg.createDirectory();
    const std::vector<std::vector<int>> loops[kPipes] = {{{12000, 36000 + kPeriod / 2}},
                                                         {{12000, 36000}, {14000, 40000 + kPeriod / 2}},
                                                         {{12000, 36000}},
                                                         {{12000, 40000}},
                                                         {{12000, 24000}, {12000, 40000}}};
    juce::String samples, pipes, layers, attacks;
    for (int k = 0; k < kPipes; ++k) {
      const juce::String file = "t" + juce::String(k) + ".wav";
      juce::StringPairArray meta;
      meta.set("NumSampleLoops", juce::String(static_cast<int>(loops[k].size())));
      for (size_t n = 0; n < loops[k].size(); ++n) {
        const juce::String key = "Loop" + juce::String(static_cast<int>(n));
        meta.set(key + "Start", juce::String(loops[k][n][0]));
        meta.set(key + "End", juce::String(loops[k][n][1] - 1));  // the file names the last frame of the loop
      }
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile(file).createOutputStream());
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), kRate, 1, 24, meta, 0));
      juce::AudioBuffer<float> tone(1, 48000);
      double at = 0.0;
      for (int i = 0; i < 48000; ++i) {
        tone.setSample(0, i, static_cast<float>(0.3 * std::sin(at) + 0.1 * std::sin(2.0 * at + 0.4) +
                                                0.05 * std::sin(3.0 * at + 1.1)));
        // The last two pipes rise by 2.5 % from 26,000 to 32,000 frames.
        const double sharp = k < 3 ? 0.0 : 0.025 * std::clamp((i - 26000) / 6000.0, 0.0, 1.0);
        at += 2.0 * kPi / kPeriod * (1.0 + sharp);
      }
      w->writeFromAudioSampleBuffer(tone, 0, 48000);
      w.reset();
      const juce::String id(101 + k), pipe(3000 + k), layer(4000 + k), attack(5000 + k);
      samples << "<Sample><SampleID>" << id << "</SampleID><InstallationPackageID>1</InstallationPackageID>"
              << "<SampleFilename>" << file << "</SampleFilename><Pitch_SpecificationMethodCode>4</Pitch_SpecificationMethodCode>"
              << "<Pitch_ExactSamplePitch>" << juce::String(440.0 * std::pow(2.0, (60 + k - 69) / 12.0), 6)
              << "</Pitch_ExactSamplePitch></Sample>";
      pipes << "<Pipe_SoundEngine01><PipeID>" << pipe << "</PipeID><RankID>201</RankID><NormalMIDINoteNumber>"
            << juce::String(60 + k) << "</NormalMIDINoteNumber></Pipe_SoundEngine01>";
      layers << "<Pipe_SoundEngine01_Layer><LayerID>" << layer << "</LayerID><PipeID>" << pipe
             << "</PipeID></Pipe_SoundEngine01_Layer>";
      attacks << "<Pipe_SoundEngine01_AttackSample><UniqueID>" << attack << "</UniqueID><LayerID>" << layer
              << "</LayerID><SampleID>" << id << "</SampleID>"
              << "<LoopCrossfadeLengthInSrcSampleMs>80</LoopCrossfadeLengthInSrcSampleMs></Pipe_SoundEngine01_AttackSample>";
    }
    odf = defs.getChildFile("loops.Organ_Hauptwerk_xml");
    odf.replaceWithText(
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Loops</Identification_Name>"
        "<Identification_UniqueOrganID>4412</Identification_UniqueOrganID></_General></ObjectList>"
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
        "<NumberOfMappedDivisionInputNodes>5</NumberOfMappedDivisionInputNodes></StopRank></ObjectList>"
        "<ObjectList ObjectType=\"Switch\"><Switch><SwitchID>1101</SwitchID><Name>W</Name><Latching>Y</Latching></Switch>"
        "</ObjectList></Hauptwerk>");
  }
};

class LoopJoinTest final : public mp::test::Test {
public:
  LoopJoinTest() : Test("functional.samples.loop-join", Category::Functional) {}

  // How far the quietest twentieth of a second of the held key lies under its
  // usual level, in dB, from half a second in: past the attack, over five
  // wraps or more.
  static double fall(mp::MasterpieceProcessor& proc, int key) {
    juce::AudioBuffer<float> buffer(2, kBlock);
    juce::MidiBuffer on, off, none;
    on.addEvent(juce::MidiMessage::noteOn(1, key, 0.8f), 0);
    off.addEvent(juce::MidiMessage::noteOff(1, key), 0);
    std::vector<float> out;
    for (int block = 0; block < static_cast<int>(4.0 * kRate / kBlock); ++block) {
      buffer.clear();
      proc.processBlock(buffer, block == 0 ? on : none);
      out.insert(out.end(), buffer.getReadPointer(0), buffer.getReadPointer(0) + kBlock);
    }
    for (int block = 0; block < static_cast<int>(kRate / kBlock); ++block) {
      buffer.clear();
      proc.processBlock(buffer, block == 0 ? off : none);
    }
    std::vector<double> levels;
    const size_t window = 1000;
    for (size_t at = 24000; at + window <= out.size(); at += window / 2) {
      double sum = 0.0;
      for (size_t i = at; i < at + window; ++i) sum += static_cast<double>(out[i]) * out[i];
      levels.push_back(sum);
    }
    std::vector<double> sorted = levels;
    std::sort(sorted.begin(), sorted.end());
    const double usual = sorted[sorted.size() / 2];
    MP_CHECK(usual > 1.0e-3, "key " + std::to_string(key) + " sounds");
    return 10.0 * std::log10(std::max(sorted.front(), 1.0e-12) / std::max(usual, 1.0e-12));
  }

  void run() override {
    const auto temp = juce::File::getSpecialLocation(juce::File::tempDirectory);
    const juce::File before = mp::dataFolder();
    const auto data = temp.getChildFile("mp-loop-join-data");
    data.deleteRecursively();
    data.createDirectory();
    mp::setDataFolder(data);
    const LoopOrgan organ(temp.getChildFile("mp-loop-join"));
    // Held as the counts of the file, as floats, from the cache the first one
    // wrote, and retuned: each takes its own way through the reader.
    struct Way {
      const char* name;
      mp::SampleStorage storage;
      bool cached, tuned, bypassed = false;
    };
    for (const Way& way : {Way{" as recorded", mp::SampleStorage::Int24, true, false},
                           Way{" from the cache", mp::SampleStorage::Int24, true, false},
                           Way{" as floats", mp::SampleStorage::Float32, false, false},
                           Way{" with all effects bypassed", mp::SampleStorage::Int24, false, false, true},
                           Way{" tuned at load", mp::SampleStorage::Int24, false, true}}) {
      const std::string how = way.name;
      mp::MasterpieceProcessor proc;
      proc.licenceAsker = [](const std::string&, const std::string&) { return true; };
      proc.prepareToPlay(kRate, kBlock);
      proc.setTuneAtLoad(way.tuned || way.bypassed);
      auto engine = proc.engineSwitch();
      engine.simpleWavOnly = way.bypassed;
      proc.setEngineSwitch(engine);
      proc.setSampleStorage(way.storage);
      proc.setCacheDirectory(data.getChildFile("cache"));
      proc.overrideCacheMode(way.cached ? mp::SampleLibrary::CacheMode::PerOrgan : mp::SampleLibrary::CacheMode::Off);
      MP_CHECK(proc.loadOrgan(organ.odf, 0, false).ok, "the organ loads");
      MP_CHECK(proc.engineSwitch().simpleWavOnly == way.bypassed, "with the effects as set");
      while (proc.cacheWriting()) juce::Thread::sleep(5);
      if (!way.tuned) {
        const auto provide = proc.sampleLibrary().provider();
        const mp::SampleBuffer* apart = provide(101);
        const mp::SampleBuffer* both = provide(102);
        const mp::SampleBuffer* sound = provide(103);
        const mp::SampleBuffer* rising = provide(104);
        const mp::SampleBuffer* spare = provide(105);
        const bool all = apart != nullptr && both != nullptr && sound != nullptr && rising != nullptr && spare != nullptr;
        MP_CHECK(all, "all five samples are loaded");
        if (!all) break;
        // In step: a whole number of periods, the end where the file has it.
        const int64_t length = apart->loopEnd - apart->loopStart;
        std::printf("       %s: loop out of step from %lld to %lld, %lld frames\n", way.name, static_cast<long long>(apart->loopStart),
                    static_cast<long long>(apart->loopEnd), static_cast<long long>(length));
        MP_CHECK(apart->loopEnd == 36000 + LoopOrgan::kPeriod / 2, "the loop ends where its file says");
        MP_CHECK(length % LoopOrgan::kPeriod == 0, "the loop holds whole periods");
        MP_CHECK(std::llabs(apart->loopStart - 12000) == LoopOrgan::kPeriod / 2, "its start moved to the nearest place in step");
        MP_CHECK(sound->loopStart == 12000 && sound->loopEnd == 36000, "a sound loop stays where its file has it");
        MP_CHECK(both->allLoops.size() == 2, "a file with two loops keeps both");
        for (const auto& loop : both->allLoops)
          MP_CHECK((loop.end - loop.start) % LoopOrgan::kPeriod == 0, "each of its loops holds whole periods");
        MP_CHECK(both->allLoops.empty() || both->allLoops.front().start == 12000, "and its sound loop stays");
        std::printf("        rising loop: %lld to %lld with a fade of %lld frames in it\n",
                    static_cast<long long>(rising->loopStart), static_cast<long long>(rising->loopEnd),
                    static_cast<long long>(rising->loopFadeBaked));
        MP_CHECK(rising->loopFadeBaked > 0 && rising->loopFadeBaked < 3840, "a rising loop gets a shorter fade");
        MP_CHECK(sound->loopFadeBaked == 0 && apart->loopFadeBaked == 0, "the others leave the fade to the voice");
        MP_CHECK(spare->allLoops.empty() && spare->loopStart == 12000 && spare->loopEnd == 24000,
                 "a rising loop beside a sound one is left out");
      }
      proc.setStopEngaged(901, true);
      for (const int key : {60, 61, 62, 63, 64}) {
        const double db = fall(proc, key);
        std::printf("        key %d%s: the quietest moment %.2f dB under the note\n", key, how.c_str(), db);
        MP_CHECK(db > -1.0, "key " + std::to_string(key) + how + " holds its level through its loop (" +
                                std::to_string(db) + " dB)");
      }
      proc.releaseResources();
    }
    mp::setDataFolder(before);
    data.deleteRecursively();
  }
};
static LoopJoinTest g_loopJoin;

// The loops of a real organ as the program holds them, run by hand:
// MP_PROBE_ODF names the definition. How many still lose level in the fade
// their pipe asks for, and how many have a shorter one in their frames.
class RealLoopJoinsProbe final : public mp::test::Test {
public:
  RealLoopJoinsProbe() : Test("probe.real-set.loop-joins", Category::Functional) {}

  void run() override {
    const char* odf = std::getenv("MP_PROBE_ODF");
    if (odf == nullptr) return;
    mp::MasterpieceProcessor proc;
    proc.licenceAsker = [](const std::string&, const std::string&) { return true; };
    proc.prepareToPlay(kRate, kBlock);
    proc.setTuneAtLoad(false);
    proc.setSampleStorage(mp::SampleStorage::Int24);
    proc.overrideCacheMode(mp::SampleLibrary::CacheMode::Off);
    const double from = juce::Time::getMillisecondCounterHiRes();
    const auto loaded = proc.loadOrgan(juce::File(juce::String::fromUTF8(odf)), 0, false);
    MP_CHECK(loaded.ok, "the organ loads");
    std::printf("    joins: loaded in %.1f s%s\n", (juce::Time::getMillisecondCounterHiRes() - from) / 1000.0,
                loaded.incomplete ? ", as far as the memory goes" : "");
    std::map<mp::Id, std::pair<double, std::string>> fades;
    for (const auto& [id, rank] : proc.organModel().ranks)
      for (const auto& pipe : rank.pipes)
        for (const auto& layer : pipe.layers)
          if (!rank.isNoise && !layer.percussive && layer.loopStartFrames < 0)
            for (const auto& a : layer.attacks) fades.emplace(a.sample.sampleId, std::make_pair(layer.loopCrossfadeMs, a.sample.fileName));
    const auto provide = proc.sampleLibrary().provider();
    int loops = 0, faded = 0, under[3] = {0, 0, 0};
    double worst = 0.0;
    std::string which;
    for (const auto& [id, fade] : fades) {
      const mp::SampleBuffer* b = provide(id);
      if (b == nullptr || b->loopStart < 0 || (b->pcm24.empty() && b->pcm16.empty())) continue;
      const auto at = [b](int64_t f, int c) {
        const auto i = static_cast<size_t>(f * b->numChannels + c);
        return b->pcm24.empty() ? static_cast<double>(b->pcm16[i]) : static_cast<double>(static_cast<float>(b->pcm24[i]));
      };
      if (b->loopFadeBaked > 0) ++faded;
      auto spans = b->allLoops;
      if (spans.empty()) spans.push_back({b->loopStart, b->loopEnd});
      for (const auto& loop : spans) {
        ++loops;
        const int64_t n = b->loopFadeBaked > 0 ? 0
                              : std::min({static_cast<int64_t>(fade.first * 0.001 * b->sampleRate), loop.start - 1,
                                          loop.end - loop.start - 1});
        const int64_t window = std::max<int64_t>(static_cast<int64_t>(0.005 * b->sampleRate), n / 8);
        double least = 1.0;
        for (int64_t w = 0; w + window <= n; w += window / 2) {
          double blend = 0.0, own = 0.0, next = 0.0;
          for (int64_t i = w; i < w + window; ++i) {
            const double left = static_cast<double>(n - i) / static_cast<double>(n);
            const double share = left * left * (3.0 - 2.0 * left);
            for (int c = 0; c < b->numChannels; ++c) {
              const double x = at(loop.end - n + i, c), y = at(loop.start - n + i, c);
              blend += (x * share + y * (1.0 - share)) * (x * share + y * (1.0 - share));
              own += x * x;
              next += y * y;
            }
          }
          if (std::min(own, next) > 0.0) least = std::min(least, blend / std::min(own, next));
        }
        const double db = 10.0 * std::log10(std::max(least, 1.0e-9));
        for (int k = 0; k < 3; ++k) under[k] += db < (k == 0 ? -1.0 : k == 1 ? -1.5 : -3.0) ? 1 : 0;
        if (db < worst) {
          worst = db;
          which = fade.second;
        }
      }
    }
    std::printf("    joins: %d loops of %d samples; lose over 1 dB %d, over 1.5 dB %d, over 3 dB %d; worst %.1f dB %s; %d with a shorter fade in their frames\n",
                loops, static_cast<int>(fades.size()), under[0], under[1], under[2], worst, which.c_str(), faded);
  }
};
static RealLoopJoinsProbe g_realLoopJoins;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
