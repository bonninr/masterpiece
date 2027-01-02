// A bell rings for as long as its recording does. A set writes one in either
// of two ways, and a short strike on each was cut off:
//
// - Not sustaining (Main_Sustaining), with no release: a chime, a celesta. The
//   key strikes it and has no more say, whatever loop its file has. Taken for
//   a pipe that sustains on that loop, it stopped a tenth of a second after
//   its key.
// - A release of silence that fades in over several seconds: the bell rings on
//   in its attack meanwhile. A release length cut the silence short, and the
//   voice ended with it while the bell still sounded.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

using mp::test::Category;

constexpr double kRate = 48000.0;
constexpr double kKeyHz = 65.40639132514966;  // MIDI note 36
constexpr int kBlock = 256;

std::vector<float> writeFile(const juce::File& file, double seconds, int loopStart, int loopEnd,
                             const std::function<double(double)>& at) {
  std::vector<float> v(static_cast<size_t>(seconds * kRate));
  for (size_t i = 0; i < v.size(); ++i) v[i] = static_cast<float>(at(static_cast<double>(i) / kRate));
  juce::StringPairArray meta;
  if (loopEnd > 0) {
    meta.set("NumSampleLoops", "1");
    meta.set("Loop0Start", juce::String(loopStart));
    meta.set("Loop0End", juce::String(loopEnd - 1));  // the loop's last frame
  }
  juce::WavAudioFormat fmt;
  std::unique_ptr<juce::FileOutputStream> os(file.createOutputStream());
  std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), kRate, 1, 24, meta, 0));
  const float* one[1] = {v.data()};
  w->writeFromFloatArrays(one, 1, static_cast<int>(v.size()));
  return v;
}

// One stop with one pipe, on key 36. `layer` is the rest of its layer's row,
// after the two numbers; a compact row writes its fields as letters.
struct Stop {
  std::string attack, release;
  double fadeMs = 0.0;  // into the release
  double hz = kKeyHz;   // what its files sound at
  bool compact = false;
  std::string layer;
  bool noise = false;  // on tuning scheme 4, as a set's noises are
};

juce::File writeOrgan(const juce::File& root, const std::vector<Stop>& stops) {
  const auto defs = root.getChildFile("OrganDefinitions");
  defs.createDirectory();
  std::string samples, ranks, pipes, layers, attacks, releases, drawn, stopRanks, switches;
  for (size_t i = 1; i <= stops.size(); ++i) {
    const Stop& s = stops[i - 1];
    const std::string n = std::to_string(i), hz = std::to_string(s.hz);
    const auto sample = [&](const std::string& id, const std::string& name) {
      samples += "<Sample><SampleID>" + id + "</SampleID><InstallationPackageID>1</InstallationPackageID><SampleFilename>" +
                 name + "</SampleFilename><Pitch_SpecificationMethodCode>4</Pitch_SpecificationMethodCode>"
                 "<Pitch_ExactSamplePitch>" + hz + "</Pitch_ExactSamplePitch></Sample>";
    };
    sample("10" + n, s.attack);
    ranks += "<Rank><RankID>20" + n + "</RankID><Name>R" + n + "</Name></Rank>";
    pipes += "<Pipe_SoundEngine01><PipeID>30" + n + "</PipeID><RankID>20" + n +
             "</RankID><NormalMIDINoteNumber>36</NormalMIDINoteNumber>" +
             (s.noise ? "<Pitch_Tempered_BaseTuningSchemeCode>4</Pitch_Tempered_BaseTuningSchemeCode>" : "") +
             "</Pipe_SoundEngine01>";
    layers += s.compact ? "<o><a>40" + n + "</a><b>30" + n + "</b>" + s.layer + "</o>"
                        : "<Pipe_SoundEngine01_Layer><LayerID>40" + n + "</LayerID><PipeID>30" + n + "</PipeID>" +
                              s.layer + "</Pipe_SoundEngine01_Layer>";
    attacks += "<Pipe_SoundEngine01_AttackSample><UniqueID>50" + n + "</UniqueID><LayerID>40" + n +
               "</LayerID><SampleID>10" + n +
               "</SampleID><LoopCrossfadeLengthInSrcSampleMs>80</LoopCrossfadeLengthInSrcSampleMs>"
               "</Pipe_SoundEngine01_AttackSample>";
    if (!s.release.empty()) {
      sample("15" + n, s.release);
      releases += "<Pipe_SoundEngine01_ReleaseSample><UniqueID>60" + n + "</UniqueID><LayerID>40" + n +
                  "</LayerID><SampleID>15" + n + "</SampleID><ReleaseCrossfadeLengthMs>" + std::to_string(s.fadeMs) +
                  "</ReleaseCrossfadeLengthMs></Pipe_SoundEngine01_ReleaseSample>";
    }
    drawn += "<Stop><StopID>90" + n + "</StopID><Name>S" + n + "</Name><DivisionID>801</DivisionID><ControllingSwitchID>110" +
             n + "</ControllingSwitchID></Stop>";
    stopRanks += "<StopRank><StopID>90" + n + "</StopID><RankID>20" + n +
                 "</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
                 "<NumberOfMappedDivisionInputNodes>1</NumberOfMappedDivisionInputNodes></StopRank>";
    switches += "<Switch><SwitchID>110" + n + "</SwitchID><Name>S" + n + "</Name><Latching>Y</Latching></Switch>";
  }
  const auto list = [](const char* type, const std::string& rows) {
    return "<ObjectList ObjectType=\"" + std::string(type) + "\">" + rows + "</ObjectList>";
  };
  const auto odf = defs.getChildFile("bells.Organ_Hauptwerk_xml");
  odf.replaceWithText(juce::String(
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">" +
      list("_General", "<_General><Identification_Name>Bells</Identification_Name>"
                       "<Identification_UniqueOrganID>38</Identification_UniqueOrganID></_General>") +
      list("RequiredInstallationPackage", "<RequiredInstallationPackage><InstallationPackageID>1</InstallationPackageID>"
                                          "<Name>P</Name></RequiredInstallationPackage>") +
      list("Sample", samples) + list("Rank", ranks) + list("Pipe_SoundEngine01", pipes) +
      list("Pipe_SoundEngine01_Layer", layers) + list("Pipe_SoundEngine01_AttackSample", attacks) +
      list("Pipe_SoundEngine01_ReleaseSample", releases) +
      list("Keyboard", "<Keyboard><KeyboardID>701</KeyboardID><Name>I</Name>"
                       "<DefaultInputOutputKeyboardAsgnCode>1</DefaultInputOutputKeyboardAsgnCode>"
                       "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys>"
                       "<KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>") +
      list("Division", "<Division><DivisionID>801</DivisionID><Name>G</Name></Division>") +
      list("KeyAction", "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision>"
                        "<DestDivisionID>801</DestDivisionID><ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode>"
                        "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>") +
      list("Stop", drawn) + list("StopRank", stopRanks) + list("Switch", switches) + "</Hauptwerk>"));
  return odf;
}

// What one stop sounds on key 36, from the strike to its last voice's end.
struct Heard {
  std::vector<float> out;
  double end = -1.0;  // seconds after the strike; below 0 where it never ended
};

Heard play(mp::MasterpieceProcessor& proc, mp::Id stop, double keySeconds, double seconds, int block = kBlock) {
  proc.setStopEngaged(stop, true);
  Heard h;
  juce::AudioBuffer<float> buf(2, block);
  const int up = static_cast<int>(std::lround(keySeconds * kRate)) / block;
  for (int b = 0; b * block < seconds * kRate; ++b) {
    juce::MidiBuffer m;
    if (b == 0) m.addEvent(juce::MidiMessage::noteOn(1, 36, 0.8f), 0);
    if (b == up) m.addEvent(juce::MidiMessage::noteOff(1, 36), 0);
    buf.clear();
    proc.processBlock(buf, m);
    h.out.insert(h.out.end(), buf.getReadPointer(0), buf.getReadPointer(0) + block);
    if (b > 0 && proc.voiceStats().activeVoices == 0) {
      h.end = (b + 1) * block / kRate;
      break;
    }
  }
  juce::MidiBuffer m;
  m.addEvent(juce::MidiMessage::noteOff(1, 36), 0);
  buf.clear();
  proc.processBlock(buf, m);
  proc.setStopEngaged(stop, false);
  for (int b = 0; b < 2000 && proc.voiceStats().activeVoices > 0; ++b) {
    juce::MidiBuffer none;
    buf.clear();
    proc.processBlock(buf, none);
  }
  return h;
}

std::string fixed(double v) { return juce::String(v, 3).toStdString(); }

class StruckByDefinitionTest final : public mp::test::Test {
public:
  StruckByDefinitionTest() : Test("functional.playing.struck-by-definition", Category::Functional) {}
  void run() override {
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-struck");
    root.deleteRecursively();
    const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    pkg.createDirectory();
    // Three seconds of a bell. Its file has a loop from 1.5 s to 2.4 s, while
    // it still rings.
    std::vector<float> bell;
    for (const char* name : {"a.wav", "b.wav", "c.wav", "d.wav", "e.wav"})
      bell = writeFile(pkg.getChildFile(name), 3.0, 72000, 115200, [](double t) {
        const double w = 2.0 * 3.14159265358979 * kKeyHz * t;
        return 0.25 * (std::sin(w) * std::exp(-t / 1.2) + 0.5 * std::sin(2.76 * w) * std::exp(-t / 0.7));
      });
    const auto odf = writeOrgan(root, {
        {"a.wav", "", 0.0, kKeyHz, false, "<Main_Sustaining>N</Main_Sustaining>"},
        {"b.wav", "", 0.0, kKeyHz, true, ""},          // a compact row leaves out what is N
        {"c.wav", "", 0.0, kKeyHz, true, "<d>Y</d>"},
        {"d.wav", "", 0.0, kKeyHz, false, ""},         // a full row that says nothing sustains
        {"e.wav", "", 0.0, kKeyHz, false, "<Main_Sustaining>N</Main_Sustaining>", true},
    });
    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    settings.deleteFile();
    proc.prepareToPlay(kRate, kBlock);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");

    // Struck: the whole recording as it is, the loop's place included,
    // whether the key goes up at once or stays down.
    for (const mp::Id stop : {901, 902})
      for (const double key : {0.1, 5.0}) {
        const Heard h = play(proc, stop, key, 5.0);
        const std::string how = std::string(stop == 901 ? "full" : "compact") + " row, key " +
                                (key < 1.0 ? "let go" : "held") + ": ";
        MP_CHECK(h.end > 2.95 && h.end < 3.05,
                 how + "the bell rings to the end of its 3 s, not " + fixed(h.end) + " s");
        double same = 0.0, all = 0.0;
        for (size_t i = 0; i < 48000; ++i) {
          same += static_cast<double>(h.out[i]) * static_cast<double>(bell[i]);
          all += static_cast<double>(bell[i]) * static_cast<double>(bell[i]);
        }
        const double gain = same / all;
        MP_CHECK(gain > 0.01, how + "it is heard");
        double worst = 0.0;
        size_t where = 0;
        for (size_t from = 0; from + 2400 < bell.size(); from += 2400) {
          double off = 0.0, level = 0.0;
          for (size_t i = from; i < from + 2400; ++i) {
            const double want = gain * static_cast<double>(bell[i]);
            off += (static_cast<double>(h.out[i]) - want) * (static_cast<double>(h.out[i]) - want);
            level += want * want;
          }
          if (const double d = std::sqrt(off / level); d > worst) {
            worst = d;
            where = from;
          }
        }
        MP_CHECK(worst < 0.03, how + "as recorded, all through (off by " + fixed(100.0 * worst) + " % at " +
                                   fixed(static_cast<double>(where) / kRate) + " s)");
      }

    // The control: one that sustains holds on its loop, and stops with its key.
    // So does a noise with a loop, a tremulant's motor, whatever its row says.
    for (const auto& [stop, what] : {std::pair{903, "compact row: a pipe that sustains"},
                                     std::pair{904, "full row: a pipe that sustains"}, std::pair{905, "a noise with a loop"}}) {
      const Heard h = play(proc, stop, 4.0, 5.0);
      MP_CHECK(h.end > 4.0 && h.end < 4.2,
               std::string(what) + " sounds for as long as its key (" + fixed(h.end) + " s of 4)");
    }
    settings.deleteFile();
    root.deleteRecursively();
  }
};
StruckByDefinitionTest g_struckByDefinition;

class RingUnderSilentReleaseTest final : public mp::test::Test {
public:
  RingUnderSilentReleaseTest() : Test("functional.playing.ring-under-silent-release", Category::Functional) {}
  void run() override {
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-ring");
    root.deleteRecursively();
    const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    pkg.createDirectory();
    // A steady tone, so that what is heard of it after its key is the fade
    // itself: 64 Hz, 750 frames to a period, its loop a whole number of them.
    constexpr double kToneHz = 64.0;
    const auto tone = [](double t) { return 0.3 * std::sin(2.0 * 3.14159265358979 * kToneHz * t); };
    writeFile(pkg.getChildFile("ring.wav"), 1.25, 9000, 54000, tone);
    writeFile(pkg.getChildFile("pipe.wav"), 1.25, 9000, 54000, tone);
    writeFile(pkg.getChildFile("silence.wav"), 10.0, 0, 0,
              [](double t) { return (static_cast<int64_t>(t * kRate) & 1) != 0 ? 1.0 / 8388608.0 : 0.0; });
    writeFile(pkg.getChildFile("room.wav"), 2.0, 0, 0, [&](double t) { return tone(t) * std::exp(-t / 0.5); });
    const auto odf = writeOrgan(root, {
        {"ring.wav", "silence.wav", 8000.0, kToneHz, false, "<Main_Sustaining>Y</Main_Sustaining>"},
        {"pipe.wav", "room.wav", 458.0, kToneHz, false, "<Main_Sustaining>Y</Main_Sustaining>"},
    });

    constexpr double kKey = 0.5;
    constexpr int kWindow = 960;  // 20 ms, longer than a period
    const auto peakOf = [](const Heard& h, double from, int frames) {
      float p = 0.0f;
      const auto first = static_cast<size_t>(std::max(0.0, from * kRate));
      for (size_t i = first; i < std::min(h.out.size(), first + static_cast<size_t>(frames)); ++i)
        p = std::max(p, std::abs(h.out[i]));
      return static_cast<double>(p);
    };
    // The last frame that sounds, and the peak of the two thousandths of a
    // second before it: what a voice cut off in full sound leaves.
    const auto lastPeak = [&](const Heard& h) {
      size_t last = h.out.size();
      while (last > 0 && std::abs(h.out[last - 1]) < 2.0e-6f) --last;
      return peakOf(h, static_cast<double>(last) / kRate - 0.002, 96);
    };
    enum class Cut { None, Length, Tail };
    const auto hear = [&](mp::Id stop, Cut cut, int ms, int curve, int block = kBlock) {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(odf);
      settings.deleteFile();
      if (cut == Cut::Length) proc.setReleaseMaxMs(ms);
      proc.prepareToPlay(kRate, block);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      proc.setReleaseCrossfade(0, curve);
      proc.setReleaseTailMs(cut == Cut::Tail ? ms : 0);
      const Heard h = play(proc, stop, kKey, 10.0, block);
      settings.deleteFile();
      return h;
    };

    for (const int curve : {0, 1, 2}) {
      const Heard whole = hear(901, Cut::None, 0, curve);
      const double full = peakOf(whole, kKey - 0.05, kWindow);
      MP_CHECK(full > 0.01, "the bell is heard");
      for (const Cut cut : {Cut::Length, Cut::Tail}) {
        const Heard h = hear(901, cut, 3000, curve);
        const std::string how = std::string(cut == Cut::Length ? "release length" : "release tail") + " 3 s, curve " +
                                std::to_string(curve) + ": ";
        MP_CHECK(h.end > kKey + 2.8 && h.end < kKey + 3.1,
                 how + "it is over at the length set, not " + fixed(h.end - kKey) + " s");
        double before = full;
        for (double t = 0.0; t < 3.0; t += 0.02) {
          const double now = peakOf(h, kKey + t, kWindow);
          // As the set has it until the last second.
          if (t < 1.9) {
            const double was = peakOf(whole, kKey + t, kWindow);
            MP_CHECK(std::abs(now - was) < 0.02 * full, how + "as with no length at " + fixed(t) + " s (" +
                                                            fixed(now / full) + " of its level, " + fixed(was / full) + ")");
          }
          MP_CHECK(now < before + 0.01 * full && now > before - 0.05 * full,
                   how + "no step at " + fixed(t) + " s (" + fixed(before / full) + " to " + fixed(now / full) + ")");
          before = now;
        }
        MP_CHECK(lastPeak(h) < 0.02 * full, how + "silent when it ends (" + fixed(lastPeak(h) / full) + " of its level)");
      }
    }

    // The last second starts on the same frame at every buffer size. The key
    // goes up between two buffers of each of these; the turn falls inside one.
    for (const auto& [cut, block] : {std::pair{Cut::Length, 480}, std::pair{Cut::Length, 960}, std::pair{Cut::Tail, 480},
                                     std::pair{Cut::Tail, 960}}) {
      const Heard fine = hear(901, cut, 2985, 0, 64), h = hear(901, cut, 2985, 0, block);
      const double level = peakOf(fine, kKey - 0.05, kWindow);
      double worst = 0.0;
      size_t where = 0;
      for (size_t i = 0; i < std::min(h.out.size(), fine.out.size()); ++i)
        if (const double d = std::abs(static_cast<double>(h.out[i]) - static_cast<double>(fine.out[i])); d > worst) {
          worst = d;
          where = i;
        }
      MP_CHECK(worst < 0.002 * level, std::string(cut == Cut::Length ? "release length" : "release tail") + ": a buffer of " +
                                          std::to_string(block) + " frames fades as one of 64 does (off by " +
                                          fixed(100.0 * worst / level) + " % at " +
                                          fixed(static_cast<double>(where) / kRate) + " s)");
    }

    // A length shorter than the fade: the bell's, and an ordinary pipe's.
    for (const mp::Id stop : {901, 902})
      for (const Cut cut : {Cut::Length, Cut::Tail}) {
        const Heard h = hear(stop, cut, 300, 0);
        const double full = peakOf(h, kKey - 0.05, kWindow);
        const std::string how = std::string(stop == 901 ? "the bell" : "a pipe") + ", " +
                                (cut == Cut::Length ? "release length" : "release tail") + " 0.3 s: ";
        MP_CHECK(h.end > kKey + 0.2 && h.end < kKey + 0.4, how + "over in time (" + fixed(h.end - kKey) + " s)");
        MP_CHECK(lastPeak(h) < 0.03 * full, how + "silent when it ends (" + fixed(lastPeak(h) / full) + " of its level)");
      }
    root.deleteRecursively();
  }
};
RingUnderSilentReleaseTest g_ringUnderSilentRelease;

// A cache from before struck stops were known can hold the fade of a bell's
// loop, written into the frames. The bell plays through there now: it comes
// from its file again, and all else from the cache.
class StruckInOlderCacheTest final : public mp::test::Test {
public:
  StruckInOlderCacheTest() : Test("functional.loading.struck-in-older-cache", Category::Functional) {}

  using L = mp::SampleLibrary;
  enum class How { Plain, WhilePlaying, Compressed };

  // Sample 1 is a bell's, the others are pipes'. `knows`: the load gives the
  // bell's loop no fade, as now; the earlier one gave it the fade it has.
  static void load(L& l, const mp::OrganModel& model, const juce::File& root, const juce::File& cache, bool knows,
                   How how = How::Plain) {
    l.setCodeSamples(how == How::Compressed);
    l.setLoopFade([knows](mp::Id id) { return knows && id == 1 ? 0.0 : 80.0; });
    l.setCacheDir(cache.getFullPathName().toStdString());
    l.setCacheMode(L::CacheMode::PerOrgan);
    l.setCacheIdentity("Bells-38", "definition 01|100");
    L::LoadOrder order;
    order.playWhileLoading = how == How::WhilePlaying;
    l.setLoadOrder(order);
    MP_CHECK(l.loadAll(model, root.getFullPathName().toStdString()).loaded == static_cast<int>(model.samples.size()),
             "every sample is in");
    l.finishFill(false);
  }
  static void waitForCache(const L& l) {
    for (int i = 0; i < 1000 && l.cacheWriting(); ++i) juce::Thread::sleep(10);
    MP_CHECK(!l.cacheWriting(), "the cache is written");
  }
  // What the program's log says while this stands.
  struct Log final : juce::Logger {
    Log() : before(juce::Logger::getCurrentLogger()) { juce::Logger::setCurrentLogger(this); }
    ~Log() override { juce::Logger::setCurrentLogger(before); }
    void logMessage(const juce::String& line) override {
      const juce::ScopedLock hold(lock);
      text << line << "\n";
    }
    bool has(const juce::String& words) {
      const juce::ScopedLock hold(lock);
      return text.contains(words);
    }
    juce::Logger* before;
    juce::CriticalSection lock;
    juce::String text;
  };

  void run() override {
    const auto temp = juce::File::getSpecialLocation(juce::File::tempDirectory);
    const auto root = temp.getChildFile("mp-struck-older"), cache = temp.getChildFile("mp-struck-older-cache");
    // Its pitch falls by 50 Hz over the loop: no place near the loop's start is
    // in step with its end, so the fade is written.
    const auto ring = [](double t) {
      return 0.3 * std::sin(2.0 * 3.14159265358979 * (300.0 * t - 50.0 * t * t)) * std::exp(-t / 1.5);
    };
    for (const int samples : {9, 2}) {
      root.deleteRecursively();
      cache.deleteRecursively();
      root.createDirectory();
      cache.createDirectory();
      const std::string organ = std::to_string(samples) + " samples, ";
      mp::OrganModel model;
      std::vector<float> file;
      for (int i = 1; i <= samples; ++i) {
        const std::string name = "s" + std::to_string(i) + ".wav";
        file = writeFile(root.getChildFile(name), 2.0, 48000, 72000, ring);
        mp::SampleRef& ref = model.samples[i];
        ref.sampleId = i;
        ref.fileName = name;
        mp::AttackSample attack;
        attack.sample.sampleId = i;
        mp::PipeLayer layer;
        layer.attacks.push_back(attack);
        layer.sustains = i != 1;
        mp::Pipe pipe;
        pipe.pipeId = i;
        pipe.layers.push_back(layer);
        model.ranks[i].rankId = i;
        model.ranks[i].pipes.push_back(pipe);
      }
      // How far the sample is from its file, and where most.
      const auto off = [&file](const mp::SampleBuffer& b) {
        std::pair<double, double> most{0.0, 0.0};
        for (size_t i = 0; i < file.size(); ++i)
          if (const double d = std::abs(static_cast<double>(b.sample(static_cast<int64_t>(i), 0)) - static_cast<double>(file[i]));
              d > most.first)
            most = {d, static_cast<double>(i) / kRate};
        return most;
      };
      const auto whole = [&](const L& l, const std::string& what) {
        const auto provide = l.provider();
        const mp::SampleBuffer *bell = provide(1), *pipe = provide(2);
        MP_CHECK(bell != nullptr && pipe != nullptr && bell->here() && pipe->here(), organ + what + ": both are in");
        const auto [most, at] = off(*bell);
        MP_CHECK(bell->loopFadeBaked == 0 && bell->numFrames == static_cast<int64_t>(file.size()) && most < 1.0e-6,
                 organ + what + ": the bell is its file, all through (off by " + fixed(1000.0 * most) +
                     " thousandths at " + fixed(at) + " s)");
        MP_CHECK(pipe->loopFadeBaked > 0, organ + what + ": a pipe is as the cache has it");
      };
      const auto cached = [&cache] {
        juce::MemoryBlock bytes;
        const auto files = cache.findChildFiles(juce::File::findFiles, true, "*.mpcache");
        MP_CHECK(files.size() == 1, "one cache");
        if (files.size() == 1) files[0].loadFileAsData(bytes);
        return bytes;
      };
      {
        L before;
        load(before, model, root, cache, false);
        waitForCache(before);
        const auto* bell = before.provider()(1);
        MP_CHECK(bell != nullptr && bell->loopFadeBaked > 0, organ + "the earlier load writes the fade");
        MP_CHECK(off(*bell).first > 0.01, organ + "where the bell plays on it is heard");
      }
      const auto older = cached();
      {
        L now;
        load(now, model, root, cache, true, How::WhilePlaying);
        whole(now, "played while it loads");
        MP_CHECK(now.cacheBytesRead() > 0 && !now.cacheWriting() && cached() == older,
                 organ + "played while it loads: the cache is taken, and stays");
      }
      {
        L now;
        load(now, model, root, cache, true);
        whole(now, "from the cache");
        MP_CHECK(now.cacheBytesRead() > 0, organ + "the cache is taken");
        // One of nine is read again at each load; of two, the cache is written anew.
        waitForCache(now);
        MP_CHECK((cached() == older) == (samples == 9), organ + "the cache is written anew only for many such samples");
      }
      {
        Log log;
        L now;
        load(now, model, root, cache, true, How::Compressed);
        whole(now, "compressed anew");
        MP_CHECK(log.has("compressed anew from the cache"), organ + "compressed anew: the cache is taken");
        waitForCache(now);
      }
      for (const auto& f : root.findChildFiles(juce::File::findFiles, false, "*.wav")) f.deleteFile();
      {
        L now;
        load(now, model, root, cache, true, How::Compressed);
        whole(now, "from the cache written then, its files away");
      }
    }
    root.deleteRecursively();
    cache.deleteRecursively();
  }
};
StruckInOlderCacheTest g_struckInOlderCache;

// Preload at First loop holds an attack to the end of its loop. One that plays
// past its loop, or has none, is in memory whole all the same: held to there,
// a chime broke off and a noise was silent.
class FirstLoopTest final : public mp::test::Test {
public:
  FirstLoopTest() : Test("functional.loading.first-loop", Category::Functional) {}

  static void writeFiles(const juce::File& dir) {
    const auto ring = [](double t) {
      return 0.25 * std::sin(2.0 * 3.14159265358979 * kKeyHz * t) * std::exp(-t / 1.2);
    };
    writeFile(dir.getChildFile("chime.wav"), 3.0, 24000, 48000, ring);
    writeFile(dir.getChildFile("bell.wav"), 3.0, 0, 0, ring);
    writeFile(dir.getChildFile("pipe.wav"), 3.0, 24000, 48000, ring);
    writeFile(dir.getChildFile("room.wav"), 2.0, 0, 0, ring);
  }

  static void check(const mp::MasterpieceProcessor& proc, const std::string& route) {
    std::map<std::string, double> held;  // seconds in memory, by file
    const auto provide = proc.sampleLibrary().provider();
    for (const auto& [id, ref] : proc.organModel().samples)
      if (const auto* b = provide(id))
        held[ref.fileName.substr(ref.fileName.find_last_of("/\\") + 1)] = static_cast<double>(b->numFrames) / kRate;
    const auto about = [&](const char* file, double seconds, const char* what) {
      MP_CHECK(std::abs(held[file] - seconds) < 0.05,
               route + ": " + what + " (" + file + ", " + fixed(held[file]) + " s in memory)");
    };
    about("chime.wav", 3.0, "a struck attack is whole, past its loop");
    about("bell.wav", 3.0, "one with no loop is whole");
    about("pipe.wav", 1.0 + 8192.0 / kRate, "a pipe's ends after its loop");
    about("room.wav", 2.0, "a release in a file of its own is whole");
  }

  void run() override {
    const auto temp = juce::File::getSpecialLocation(juce::File::tempDirectory);
    const auto root = temp.getChildFile("mp-first-loop"), cache = temp.getChildFile("mp-first-loop-cache");
    root.deleteRecursively();
    cache.deleteRecursively();
    const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    pkg.createDirectory();
    writeFiles(pkg);
    const auto odf = writeOrgan(root, {
        {"chime.wav", "", 0.0, kKeyHz, false, "<Main_Sustaining>N</Main_Sustaining>"},
        {"bell.wav", "", 0.0, kKeyHz, false, "<Main_Sustaining>N</Main_Sustaining>"},
        {"pipe.wav", "room.wav", 40.0, kKeyHz, false, "<Main_Sustaining>Y</Main_Sustaining>"},
    });

    enum class Route { Files, Cache, WhileLoading };
    for (const Route by : {Route::Files, Route::Cache, Route::WhileLoading}) {
      const std::string route = by == Route::Files   ? "from the files"
                                : by == Route::Cache ? "from the cache"
                                                     : "opened before its files are read";
      mp::MasterpieceProcessor proc;
      const bool was = proc.playWhileLoading();
      proc.settingsFileFor(odf).deleteFile();
      proc.setCacheDirectory(cache);
      proc.setCacheMode(by == Route::WhileLoading ? mp::SampleLibrary::CacheMode::Off
                                                  : mp::SampleLibrary::CacheMode::PerOrgan);
      proc.setPlayWhileLoading(by == Route::WhileLoading);
      proc.setPreloadHeadFrames(1);
      proc.prepareToPlay(kRate, kBlock);
      const bool ok = proc.loadOrgan(odf, 0, false).ok;
      proc.setPlayWhileLoading(was);
      MP_CHECK(ok, route + ": the organ loads");
      proc.finishLoadingSamples();
      MP_CHECK((proc.sampleLibrary().cacheBytesRead() > 0) == (by == Route::Cache), route + ": it came that way");
      check(proc, route);
      for (const mp::Id stop : {901, 902}) {
        const Heard h = play(proc, stop, 0.1, 5.0);
        MP_CHECK(h.end > 2.95 && h.end < 3.05,
                 route + ": stop " + std::to_string(stop) + " rings to the end of its 3 s, not " + fixed(h.end) + " s");
      }
      for (int i = 0; i < 400 && proc.cacheWriting(); ++i) juce::Thread::sleep(10);
      proc.settingsFileFor(odf).deleteFile();
    }

    // From a package, whose samples are never files on disk.
    root.deleteRecursively();
    root.createDirectory();
    writeFiles(root);
    juce::String stops;
    for (const auto& [n, rows] : {std::pair<int, const char*>{1, "Name=Chime\nPercussive=Y\nPipe001=chime.wav\n"},
                                  {2, "Name=Bell\nPercussive=Y\nPipe001=bell.wav\n"},
                                  {3, "Name=Pipe\nPipe001=pipe.wav\nPipe001LoadRelease=N\nPipe001ReleaseCount=1\n"
                                      "Pipe001Release001=room.wav\n"}})
      stops << "[Stop00" << n << "]\nDisplayed=N\nDefaultToEngaged=N\nNumberOfLogicalPipes=1\nNumberOfAccessiblePipes=1\n"
            << "FirstAccessiblePipeLogicalKeyNumber=1\nFirstAccessiblePipeLogicalPipeNumber=1\nWindchestGroup=1\n" << rows;
    root.getChildFile("loop.organ")
        .replaceWithText("[Organ]\nChurchName=First loop\nHasPedals=N\nNumberOfManuals=1\nNumberOfWindchestGroups=1\n"
                         "NumberOfPanels=0\nAmplitudeLevel=100\n[WindchestGroup001]\nName=Main\n"
                         "[Manual001]\nName=Great\nNumberOfLogicalKeys=1\nFirstAccessibleKeyMIDINoteNumber=36\n"
                         "FirstAccessibleKeyLogicalKeyNumber=1\nNumberOfAccessibleKeys=1\nNumberOfStops=3\nStop001=1\n"
                         "Stop002=2\nStop003=3\n" + stops,
                         false, false, "\n");
    const auto package = cache.getChildFile("loop.orgue");
    cache.createDirectory();
    {
      juce::ZipFile::Builder zip;
      const juce::String index = "[General]\nTitle=First loop\nPackageID=1902\nOrganCount=1\nDependencyCount=0\n"
                                 "[Organ000]\nFilename=loop.organ\nTitle=First loop\n";
      zip.addEntry(new juce::MemoryInputStream(index.toRawUTF8(), index.getNumBytesAsUTF8(), true), 0, "organindex.ini",
                   juce::Time::getCurrentTime());
      for (const auto& f : root.findChildFiles(juce::File::findFiles, false)) zip.addFile(f, 0, f.getFileName());
      juce::FileOutputStream os(package);
      zip.writeToStream(os, nullptr);
    }
    root.deleteRecursively();
    {
      mp::MasterpieceProcessor proc;
      proc.setCacheMode(mp::SampleLibrary::CacheMode::Off);
      proc.setPreloadHeadFrames(1);
      proc.prepareToPlay(kRate, kBlock);
      juce::String error;
      const auto odfs = proc.openPackagedOrgan(package, error);
      MP_CHECK(odfs.size() == 1, "the package opens: " + error.toStdString());
      proc.settingsFileFor(odfs[0]).deleteFile();
      MP_CHECK(proc.loadOrgan(odfs[0], 0, false).ok, "its organ loads");
      check(proc, "from a package");
      proc.settingsFileFor(odfs[0]).deleteFile();
    }
    cache.deleteRecursively();
  }
};
FirstLoopTest g_firstLoop;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
