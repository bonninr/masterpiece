// A GrandOrgue definition can state a sample's loops itself (PipeNNNLoopCount),
// and they take the place of the file's own. The noises of many sets need
// them: a key's click ends with its file, and only a loop over silence holds
// the pipe until the click of letting go; a blower's recording runs on into
// its wind-down.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <cmath>
#include <functional>
#include <string>

namespace {

using mp::test::Category;
constexpr double kPi = 3.14159265358979323846;
constexpr double kRate = 48000.0;
constexpr int kBlock = 256;
constexpr double kLow = 480.0, kHigh = 960.0;  // 100 and 50 frames a period

// A quarter of a second of the first tone, and one of the second; a tone of
// zero is silence. `loop` is the file's own, over the first tone; `cue` its
// release marker.
void writeFile(const juce::File& file, double first, double second, bool loop = false, int cue = 0) {
  constexpr int kHalf = 12000;
  juce::StringPairArray meta;
  if (loop) {
    meta.set("NumSampleLoops", "1");
    meta.set("Loop0Start", "2400");
    meta.set("Loop0End", "9599");
  }
  if (cue > 0) {
    meta.set("NumCuePoints", "1");
    meta.set("Cue0Identifier", "1");
    meta.set("Cue0Offset", juce::String(cue));
  }
  juce::WavAudioFormat fmt;
  std::unique_ptr<juce::FileOutputStream> os(file.createOutputStream());
  std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), kRate, 1, 24, meta, 0));
  juce::AudioBuffer<float> tone(1, 2 * kHalf);
  for (int i = 0; i < 2 * kHalf; ++i)
    tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * kPi * (i < kHalf ? first : second) * i / kRate)));
  w->writeFromAudioSampleBuffer(tone, 0, 2 * kHalf);
}

// The stops play from the first of the manual's two keys. The blower has one
// pipe alone, and so sounds while it is drawn.
constexpr int kBlower = 2;
juce::File writeOrgan(const juce::File& dir) {
  const char* stops[] = {
      // A key-up noise, held by a loop over silence.
      "Name=Key up\nAcceptsRetuning=N\nPipe001=silent.wav\nPipe001LoopCount=1\nPipe001Loop001Start=0\n"
      "Pipe001Loop001End=23999\nPipe001LoadRelease=N\nPipe001ReleaseCount=1\nPipe001Release001=up.wav\n",
      // A blower: it runs until it is let go, and then winds down.
      "Name=Blower\nAcceptsRetuning=N\nPipe001=blower.wav\nPipe001LoopCount=1\nPipe001Loop001Start=2400\n"
      "Pipe001Loop001End=9599\nPipe001LoadRelease=N\nPipe001ReleaseCount=1\nPipe001Release001=blower.wav\n",
      // The blower's file again, with no loop.
      "Name=Once\nPipe001=blower.wav\nPipe001LoadRelease=N\n",
      // A file with a loop of its own, and another stated.
      "Name=Instead\nPipe001=looped.wav\nPipe001LoopCount=1\nPipe001Loop001Start=14400\nPipe001Loop001End=21599\n"
      "Pipe001LoadRelease=N\n",
      // One file as two attacks, each with its loop.
      "Name=Two\nPipe001=blower.wav\nPipe001LoopCount=1\nPipe001Loop001Start=2400\nPipe001Loop001End=9599\n"
      "Pipe001LoadRelease=N\nPipe001AttackCount=1\nPipe001Attack001=blower.wav\nPipe001Attack001AttackVelocity=100\n"
      "Pipe001Attack001LoopCount=1\nPipe001Attack001Loop001Start=14400\nPipe001Attack001Loop001End=21599\n"
      "Pipe001Attack001LoadRelease=N\n",
      // Struck: it plays through its loops, whoever states them.
      "Name=Struck\nPercussive=Y\nPipe001=blower.wav\nPipe001LoopCount=1\nPipe001Loop001Start=2400\n"
      "Pipe001Loop001End=9599\n",
      // Two frames at the end of the file, as sets hold their clicks.
      "Name=Click\nAcceptsRetuning=N\nPipe001=click.wav\nPipe001LoopCount=1\nPipe001Loop001Start=23998\n"
      "Pipe001Loop001End=23999\nPipe001LoadRelease=N\nPipe001ReleaseCount=1\nPipe001Release001=up.wav\n",
  };
  juce::String list, text;
  int n = 0;
  for (const char* rows : stops) {
    const juce::String three = juce::String(++n).paddedLeft('0', 3);
    list << "Stop" << three << "=" << n << "\n";
    const int pipes = n == kBlower ? 1 : 2;
    text << "[Stop" << three << "]\nDisplayed=N\nDefaultToEngaged=N\nNumberOfLogicalPipes=" << pipes
         << "\nNumberOfAccessiblePipes=" << pipes
         << "\nFirstAccessiblePipeLogicalKeyNumber=1\nFirstAccessiblePipeLogicalPipeNumber=1\nWindchestGroup=1\n"
         << (pipes == 2 ? "Pipe002=DUMMY\n" : "") << rows;
  }
  const auto odf = dir.getChildFile("loops.organ");
  odf.replaceWithText("[Organ]\nChurchName=Stated loops\nHasPedals=N\nNumberOfManuals=1\nNumberOfWindchestGroups=1\n"
                      "NumberOfPanels=0\nAmplitudeLevel=100\n[WindchestGroup001]\nName=Main\n"
                      "[Manual001]\nName=Great\nNumberOfLogicalKeys=2\nFirstAccessibleKeyMIDINoteNumber=60\n"
                      "FirstAccessibleKeyLogicalKeyNumber=1\nNumberOfAccessibleKeys=2\nNumberOfStops=" +
                          juce::String(n) + "\n" + list + text,
                      false, false, "\n");
  return odf;
}

class StatedLoopsTest final : public mp::test::Test {
public:
  StatedLoopsTest() : Test("functional.grandorgue.stated-loops", Category::Functional) {}

  static double level(const std::vector<float>& x, double hz) {
    double re = 0.0, im = 0.0;
    for (size_t i = 0; i < x.size(); ++i) {
      re += x[i] * std::cos(2.0 * kPi * hz * static_cast<double>(i) / kRate);
      im += x[i] * std::sin(2.0 * kPi * hz * static_cast<double>(i) / kRate);
    }
    return 2.0 * std::hypot(re, im) / static_cast<double>(std::max<size_t>(1, x.size()));
  }

  static void check(mp::MasterpieceProcessor& proc, const std::string& way) {
    juce::AudioBuffer<float> buffer(2, kBlock);
    // The last tenth of a second of `seconds` of playing.
    const auto run = [&](double seconds, const juce::MidiBuffer& first = {}) {
      std::vector<float> out;
      const int blocks = static_cast<int>(std::ceil(seconds * kRate / kBlock));
      for (int b = 0; b < blocks; ++b) {
        buffer.clear();
        juce::MidiBuffer m;
        if (b == 0) m = first;
        proc.processBlock(buffer, m);
        if (blocks - b <= 4800 / kBlock) out.insert(out.end(), buffer.getReadPointer(0), buffer.getReadPointer(0) + kBlock);
      }
      return out;
    };
    const auto voices = [&] { return proc.voiceStats().activeVoices; };
    // Holds the stop's key for a second, then lets it go for a tenth and for
    // a second more. The levels of both tones, held and let go.
    struct Heard {
      int held, after;
      double low, high, lowGone, highGone;
      std::string text() const {
        return " (" + std::to_string(held) + " voice(s) at " + std::to_string(low) + " and " + std::to_string(high) +
               ", let go " + std::to_string(lowGone) + " and " + std::to_string(highGone) + ", then " +
               std::to_string(after) + " voice(s))";
      }
    };
    const auto play = [&](int stop, float velocity = 0.5f) {
      juce::MidiBuffer on, off;
      if (stop != kBlower) {  // the import gives the first manual channel 2
        on.addEvent(juce::MidiMessage::noteOn(2, 60, velocity), 0);
        off.addEvent(juce::MidiMessage::noteOff(2, 60), 0);
      }
      const int knob = 3000 + stop;
      proc.setSwitchEngaged(knob, true);
      Heard h;
      const auto held = run(1.0, on);
      h.held = voices();
      if (stop == kBlower) proc.setSwitchEngaged(knob, false);
      const auto gone = run(0.12, off);
      run(1.0);
      h.after = voices();
      proc.setSwitchEngaged(knob, false);
      h.low = level(held, kLow);
      h.high = level(held, kHigh);
      h.lowGone = level(gone, kLow);
      h.highGone = level(gone, kHigh);
      std::printf("        %-34s stop %d:%s\n", way.c_str(), stop, h.text().c_str());
      return h;
    };
    constexpr double kHeard = 0.05, kSilent = 0.002;

    Heard h = play(1);
    MP_CHECK(h.held == 1 && h.low < kSilent, way + ": a silent loop holds the key" + h.text());
    MP_CHECK(h.lowGone > kHeard, way + ": letting go sounds the key-up noise" + h.text());
    MP_CHECK(h.after == 0, way + ": which ends" + h.text());

    h = play(2);
    MP_CHECK(h.held == 1 && h.low > kHeard && h.high < kSilent, way + ": the blower runs on" + h.text());
    MP_CHECK(h.highGone > kHeard, way + ": and winds down when let go" + h.text());
    MP_CHECK(h.after == 0, way + ": to its end" + h.text());

    h = play(3);
    MP_CHECK(h.held == 0, way + ": the same file with no loop stated ends" + h.text());

    h = play(4);
    MP_CHECK(h.held == 1 && h.high > kHeard && h.low < kSilent, way + ": the loop stated, not the file's" + h.text());

    h = play(5, 0.5f);
    MP_CHECK(h.held == 1 && h.low > kHeard && h.high < kSilent, way + ": the soft attack's loop" + h.text());
    h = play(5, 1.0f);
    MP_CHECK(h.held == 1 && h.high > kHeard && h.low < kSilent, way + ": the loud attack's loop" + h.text());

    h = play(6);
    MP_CHECK(h.held == 0, way + ": a struck pipe plays once" + h.text());

    h = play(7);
    MP_CHECK(h.held == 1 && h.low < kSilent && h.high < kSilent, way + ": two frames hold a click's key" + h.text());
    MP_CHECK(h.lowGone > kHeard && h.after == 0, way + ": and let it go" + h.text());
  }

  void run() override {
    const auto temp = juce::File::getSpecialLocation(juce::File::tempDirectory);
    const juce::File before = mp::dataFolder();
    const auto data = temp.getChildFile("mp-stated-loops-data"), dir = temp.getChildFile("mp-stated-loops");
    for (const auto& d : {data, dir}) {
      d.deleteRecursively();
      d.createDirectory();
    }
    mp::setDataFolder(data);
    writeFile(dir.getChildFile("silent.wav"), 0.0, 0.0);
    writeFile(dir.getChildFile("up.wav"), kLow, kLow);
    writeFile(dir.getChildFile("click.wav"), kHigh, 0.0);
    writeFile(dir.getChildFile("blower.wav"), kLow, kHigh, false, 12000);
    writeFile(dir.getChildFile("looped.wav"), kLow, kHigh, true);
    const juce::File odf = writeOrgan(dir);

    using Cache = mp::SampleLibrary::CacheMode;
    using Proc = mp::MasterpieceProcessor;
    struct Way {
      const char* name;
      Cache cache;
      bool cached;  // read from it
      std::function<void(Proc&)> set;
    };
    const auto plain = [](Proc&) {};
    for (const Way& way : {
             Way{"from the files", Cache::PerOrgan, false, plain},
             Way{"from the cache", Cache::PerOrgan, true, plain},
             Way{"as recorded", Cache::Off, false, [](Proc& p) { p.setTuneAtLoad(false); }},
             Way{"at 44.1 kHz", Cache::Off, false, [](Proc& p) { p.setLoadSampleRate(44100.0); }},
             Way{"compressed", Cache::Off, false, [](Proc& p) { p.setSampleStorage(mp::SampleStorage::Int24); p.setCodeSamples(true); }},
             Way{"opened before its files are read", Cache::Off, false, [](Proc& p) { p.setPlayWhileLoading(true); }},
         }) {
      const std::string name = way.name;
      Proc proc;
      proc.settingsFileFor(odf).deleteFile();
      const bool was = proc.playWhileLoading();
      proc.setCacheDirectory(data.getChildFile("cache"));
      proc.setCacheMode(way.cache);
      proc.prepareToPlay(kRate, kBlock);
      way.set(proc);
      const bool ok = proc.loadOrgan(odf, 0, false).ok;
      proc.setPlayWhileLoading(was);
      MP_CHECK(ok, name + ": the organ loads");
      proc.finishLoadingSamples();
      MP_CHECK((proc.sampleLibrary().cacheBytesRead() > 0) == way.cached, name + ": it came that way");
      check(proc, name);
      for (int i = 0; i < 400 && proc.cacheWriting(); ++i) juce::Thread::sleep(10);
      proc.releaseResources();
    }

    // The loops are part of what a cache was written for, and the history says
    // why one is passed over.
    const std::string ours = "v1|d|5|w1|l0|g1|s0|pall", stated = "v1|d|5|w1|l0|g2-3-77|s0|pall",
                      others = "v1|d|5|w1|l0|g2-3-78|s0|pall";
    const std::string why = "was written by another version of Masterpiece, which reads the samples' loops differently";
    MP_CHECK(mp::SampleLibrary::cacheDifference(ours, stated) == why, "a cache from before the loops were read");
    MP_CHECK(mp::SampleLibrary::cacheDifference(others, stated) == why, "a cache of other loops");

    mp::setDataFolder(before);
    data.deleteRecursively();
    dir.deleteRecursively();
  }
};
static StatedLoopsTest g_statedLoops;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
