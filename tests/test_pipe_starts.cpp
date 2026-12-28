// A chord of a full registration starts its pipes quickly and the same way
// (#1676): what a start reads of a pipe is found once, at the load, and
// fetched ahead; and a key played on the manual itself wakes the render
// threads, as one from a console does.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {
using mp::test::Category;

void setFeature(const char* value, const char* name = "MP_FEAT_PIPE_STARTS") {
#ifdef _WIN32
  _putenv_s(name, value);
#else
  if (*value == '\0') unsetenv(name);
  else setenv(name, value, 1);
#endif
}

std::string list(const char* type, const std::string& rows) {
  return std::string("<ObjectList ObjectType=\"") + type + "\">" + rows + "</ObjectList>";
}

std::string tag(const char* name, const std::string& value) {
  return std::string("<") + name + ">" + value + "</" + name + ">";
}
std::string tag(const char* name, int value) { return tag(name, std::to_string(value)); }

constexpr int kFirstKey = 36, kKeys = 61, kKeyboard = 1;

int pipeId(int rank, int key) { return 10000 + rank * kKeys + key; }

// One manual on one division, a stop a rank: the first third of the ranks in
// one swell box, the next in another, the rest in none; every other rank on a
// tremulant that is on. A sample a pipe, so a start finds each on its own.
// `rich`: a layer more on some ranks, a release for a short hold and one for a
// long one on most, a file that is not there for some pipes.
std::string organ(int ranks, bool rich = false) {
  std::string rankRows, pipes, layers, attacks, releases, stops, stopRanks, switches, samples, boxes, trems;
  if (rich)
    for (int t = 1; t <= 2; ++t)
      samples += "<Sample>" + tag("SampleID", t) + tag("InstallationPackageID", 1) +
                 tag("SampleFilename", "tail" + std::to_string(t) + ".wav") + tag("Pitch_SpecificationMethodCode", 1) +
                 tag("Pitch_ExactSamplePitch", "261.63") + "</Sample>";
  for (int r = 0; r < ranks; ++r) {
    rankRows += "<Rank>" + tag("RankID", 100 + r) + tag("Name", "Rank " + std::to_string(r)) + "</Rank>";
    switches += "<Switch>" + tag("SwitchID", 1000 + r) + tag("Name", "Stop " + std::to_string(r)) +
                tag("Latching", "Y") + tag("DefaultToEngaged", "Y") + "</Switch>";
    stops += "<Stop>" + tag("StopID", 3000 + r) + tag("Name", "Stop " + std::to_string(r)) + tag("DivisionID", 2) +
             tag("ControllingSwitchID", 1000 + r) + "</Stop>";
    stopRanks += "<StopRank>" + tag("StopID", 3000 + r) + tag("RankID", 100 + r) +
                 tag("MIDINoteNumOfFirstMappedDivisionInputNode", kFirstKey) +
                 tag("NumberOfMappedDivisionInputNodes", kKeys) + "</StopRank>";
    for (int k = 0; k < kKeys; ++k) {
      const int id = pipeId(r, k);
      pipes += "<Pipe_SoundEngine01>" + tag("PipeID", id) + tag("RankID", 100 + r) +
               tag("NormalMIDINoteNumber", kFirstKey + k) + "</Pipe_SoundEngine01>";
      for (int layer = id; layer <= id + (rich && r % 5 == 2 ? 100000 : 0); layer += 100000) {
        layers +=
            "<Pipe_SoundEngine01_Layer>" + tag("LayerID", layer) + tag("PipeID", id) + "</Pipe_SoundEngine01_Layer>";
        attacks += "<Pipe_SoundEngine01_AttackSample>" + tag("UniqueID", layer) + tag("LayerID", layer) +
                   tag("SampleID", id) + "</Pipe_SoundEngine01_AttackSample>";
        for (int t = 1; rich && r % 4 != 3 && t <= 2; ++t)
          releases += "<Pipe_SoundEngine01_ReleaseSample>" + tag("UniqueID", layer * 10 + t) + tag("LayerID", layer) +
                      tag("SampleID", t) + tag("ReleaseSelCriteria_LatestKeyReleaseTimeMs", t == 1 ? 60 : 99999) +
                      "</Pipe_SoundEngine01_ReleaseSample>";
      }
      samples += "<Sample>" + tag("SampleID", id) + tag("InstallationPackageID", 1) +
                 tag("SampleFilename", rich && r == 4 && k % 3 == 0 ? "gone.wav" : "tone.wav") +
                 tag("Pitch_SpecificationMethodCode", 1) + tag("Pitch_ExactSamplePitch", "261.63") + "</Sample>";
      if (r % 3 != 2)
        boxes += "<EnclosurePipe>" + tag("EnclosureID", 400 + r % 3) + tag("PipeID", id) + "</EnclosurePipe>";
      if (r % 2 == 0)
        trems += "<TremulantWaveformPipe>" + tag("PipeID", id) + tag("TremulantWaveformID", 601) +
                 tag("AmplitudeModDepthAdjustDecibels", std::to_string(1 + r % 4)) +
                 tag("PitchModDepthAdjustPercent", std::to_string(50 + r)) + "</TremulantWaveformPipe>";
    }
  }
  switches += "<Switch>" + tag("SwitchID", 900) + tag("Name", "Tremulant") + tag("Latching", "Y") +
              tag("DefaultToEngaged", "Y") + "</Switch>";
  return "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">" +
         list("_General", "<_General>" + tag("Identification_Name", "Pipe starts") +
                              tag("Identification_UniqueOrganID", 991) + "</_General>") +
         list("RequiredInstallationPackage", "<RequiredInstallationPackage>" + tag("InstallationPackageID", 1) +
                                                 tag("Name", "P") + "</RequiredInstallationPackage>") +
         list("Keyboard", "<Keyboard>" + tag("KeyboardID", kKeyboard) + tag("Name", "Great") +
                              tag("DefaultInputOutputKeyboardAsgnCode", 2) + tag("KeyGen_NumberOfKeys", kKeys) +
                              tag("KeyGen_MIDINoteNumberOfFirstKey", kFirstKey) + "</Keyboard>") +
         list("Division", "<Division>" + tag("DivisionID", 2) + tag("Name", "Great") + "</Division>") +
         list("KeyAction", "<KeyAction>" + tag("SourceKeyboardID", kKeyboard) + tag("DestIsKeyboardNotDivision", "N") +
                               tag("DestDivisionID", 2) + tag("ActionTypeCode", 1) + tag("ActionEffectCode", 1) +
                               tag("MIDINoteNumOfFirstSourceKey", kFirstKey) + tag("NumberOfKeys", kKeys) +
                               "</KeyAction>") +
         list("Switch", switches) + list("Rank", rankRows) + list("Pipe_SoundEngine01", pipes) +
         list("Pipe_SoundEngine01_Layer", layers) + list("Pipe_SoundEngine01_AttackSample", attacks) +
         list("Pipe_SoundEngine01_ReleaseSample", releases) +
         list("Sample", samples) + list("Stop", stops) + list("StopRank", stopRanks) +
         list("Enclosure", "<Enclosure>" + tag("EnclosureID", 400) + tag("Name", "Swell") + "</Enclosure><Enclosure>" +
                               tag("EnclosureID", 401) + tag("Name", "Choir") + "</Enclosure>") +
         list("EnclosurePipe", boxes) +
         list("Tremulant", "<Tremulant>" + tag("TremulantID", 600) + tag("Name", "Tremulant") +
                               tag("ControllingSwitchID", 900) + "</Tremulant>") +
         list("TremulantWaveform", "<TremulantWaveform>" + tag("TremulantWaveformID", 601) + tag("Name", "W") +
                                       tag("TremulantID", 600) + "</TremulantWaveform>") +
         list("TremulantWaveformPipe", trems) + "</Hauptwerk>";
}

// A sine with a loop, or without one and dying away over its frames.
void writeTone(const juce::File& to, int frames, bool loops) {
  juce::WavAudioFormat fmt;
  std::unique_ptr<juce::FileOutputStream> os(to.createOutputStream());
  juce::StringPairArray meta;
  if (loops) {
    meta.set("NumSampleLoops", "1");
    meta.set("Loop0Start", "400");
    meta.set("Loop0End", "2300");
  }
  std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
  juce::AudioBuffer<float> tone(1, frames);
  for (int i = 0; i < frames; ++i)
    tone.setSample(0, i,
                   static_cast<float>((loops ? 0.2 : 0.2 * (1.0 - static_cast<double>(i) / frames)) *
                                      std::sin(2.0 * 3.14159265 * 261.63 * i / 48000.0)));
  w->writeFromAudioSampleBuffer(tone, 0, frames);
}

juce::File writeOrgan(const juce::File& root, int ranks, bool rich = false) {
  root.deleteRecursively();
  const auto defs = root.getChildFile("OrganDefinitions");
  const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
  defs.createDirectory();
  pkg.createDirectory();
  writeTone(pkg.getChildFile("tone.wav"), 2400, true);
  if (rich) {
    writeTone(pkg.getChildFile("tail1.wav"), 1800, false);
    writeTone(pkg.getChildFile("tail2.wav"), 9000, false);
  }
  const auto odf = defs.getChildFile("starts.Organ_Hauptwerk_xml");
  odf.replaceWithText(organ(ranks, rich));
  return odf;
}

juce::File folder(const char* name) {
  return juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
}

void press(mp::MasterpieceProcessor& p, const std::vector<int>& keys, bool on) {
  for (const int k : keys) p.pressKeyDirect(kKeyboard, kFirstKey + k, on);
}

// Two chords and their releases, every frame of them.
std::vector<float> play(const juce::File& odf, const char* feature, int& started) {
  setFeature(feature);
  mp::MasterpieceProcessor proc;
  proc.setRateAndBufferSizeDetails(48000.0, 256);
  proc.prepareToPlay(48000.0, 256);
  const auto loaded = proc.loadOrgan(odf, 0, false);
  MP_CHECK(loaded.ok, "the organ loads: " + loaded.error);
  // One render thread: with more, two plays of one take can differ in the last
  // digit of a sample.
  proc.setRenderThreadsChosen(1);
  std::vector<float> out;
  juce::AudioBuffer<float> buffer(proc.getTotalNumOutputChannels(), 256);
  started = 0;
  for (int b = 0; b < 60; ++b) {
    if (b == 2) press(proc, {0, 7, 12, 24}, true);
    if (b == 20) press(proc, {31, 40, 60}, true);
    if (b == 35) press(proc, {0, 7, 12, 24}, false);
    if (b == 45) press(proc, {31, 40, 60}, false);
    juce::MidiBuffer midi;
    proc.processBlock(buffer, midi);
    started = std::max(started, proc.voiceEngine().stats().activeVoices);
    for (int c = 0; c < buffer.getNumChannels(); ++c)
      out.insert(out.end(), buffer.getReadPointer(c), buffer.getReadPointer(c) + 256);
  }
  proc.settingsFileFor(odf).deleteFile();
  setFeature("");
  return out;
}

class PipeStartsSameTest final : public mp::test::Test {
public:
  PipeStartsSameTest() : Test("functional.voice.pipe-starts-same", Category::Functional) {}
  void run() override {
    const auto root = folder("mp-pipe-starts");
    const auto odf = writeOrgan(root, 12);
    int voicesTables = 0, voicesList = 0;
    const auto tables = play(odf, "0", voicesTables);
    const auto listed = play(odf, "1", voicesList);
    MP_CHECK(voicesTables >= 7 * 12, "the chords speak, " + std::to_string(voicesTables) + " voices");
    MP_CHECK(voicesList == voicesTables, "the same voices start either way");
    float peak = 0.0f;
    for (const float x : tables) peak = std::max(peak, std::fabs(x));
    MP_CHECK(peak > 0.001f, "and are heard");
    MP_CHECK(listed == tables, "every sample is the same with the pipes' places found once");
    root.deleteRecursively();
  }
};
PipeStartsSameTest g_pipeStartsSame;

// Chords struck, let go and struck again over their tails, stops drawn and put
// in under them, some keys on the manual itself and some over MIDI in the
// middle of a block. The same playing every time.
struct Take {
  std::vector<float> out;
  int voices = 0;
  bool glances = true;
};
Take playMuch(const juce::File& odf, const char* together, int threads, int polyphony, int keysAtOnce, int blocks) {
  setFeature(together, "MP_FEAT_CHORDS_TOGETHER");
  mp::MasterpieceProcessor proc;
  proc.setRateAndBufferSizeDetails(48000.0, 256);
  proc.prepareToPlay(48000.0, 256);
  const auto loaded = proc.loadOrgan(odf, 0, false);
  MP_CHECK(loaded.ok, "the organ loads: " + loaded.error);
  proc.setRenderThreadsChosen(threads);
  if (polyphony > 0) proc.setPolyphonyLimit(polyphony);
  Take t;
  juce::AudioBuffer<float> buffer(proc.getTotalNumOutputChannels(), 256);
  uint32_t dice = 12345;
  const auto roll = [&](int faces) {
    dice = dice * 1664525u + 1013904223u;
    return static_cast<int>((dice >> 16) % static_cast<uint32_t>(faces));
  };
  std::vector<char> down(kKeys, 0);
  for (int b = 0; b < blocks; ++b) {
    juce::MidiBuffer midi;
    if (b % 5 == 1) {
      const bool console = roll(3) == 0;
      const int offset = console ? roll(256) : 0;
      for (int k = 0; k < kKeys; ++k) {
        if (roll(kKeys) >= keysAtOnce) continue;
        down[static_cast<size_t>(k)] ^= 1;
        const bool on = down[static_cast<size_t>(k)] != 0;
        if (console)
          midi.addEvent(on ? juce::MidiMessage::noteOn(1, kFirstKey + k, 0.8f)
                           : juce::MidiMessage::noteOff(1, kFirstKey + k),
                        offset);
        else
          press(proc, {k}, on);
      }
    }
    if (b % 7 == 3) proc.setStopEngaged(3000 + roll(8), roll(2) == 0);
    proc.processBlock(buffer, midi);
    t.voices = std::max(t.voices, proc.voiceEngine().stats().activeVoices);
    t.glances = t.glances && proc.voiceEngine().glancesTrue();
    for (int c = 0; c < buffer.getNumChannels(); ++c)
      t.out.insert(t.out.end(), buffer.getReadPointer(c), buffer.getReadPointer(c) + 256);
  }
  if (polyphony > 0) proc.setPolyphonyLimit(0);  // a setting of the program's, kept for the next test
  proc.settingsFileFor(odf).deleteFile();
  setFeature("", "MP_FEAT_CHORDS_TOGETHER");
  return t;
}

class ChordsTogetherTest final : public mp::test::Test {
public:
  ChordsTogetherTest() : Test("functional.voice.chords-together", Category::Functional) {}
  void run() override {
    const auto root = folder("mp-chords-together");
    const auto odf = writeOrgan(root, 12, true);
    // The pool with room for everything, full of tails, and smaller than one
    // of the chords.
    for (const int polyphony : {0, 400, 90}) {
      const std::string label = polyphony == 0 ? "every voice" : std::to_string(polyphony) + " voices";
      const Take one = playMuch(odf, "0", 1, polyphony, 14, 160);
      const Take all = playMuch(odf, "1", 1, polyphony, 14, 160);
      const Take shared = playMuch(odf, "1", 6, polyphony, 14, 160);
      float peak = 0.0f, off = 0.0f;
      for (const float x : one.out) peak = std::max(peak, std::fabs(x));
      MP_CHECK(shared.out.size() == one.out.size(), label + ": as many frames");
      for (size_t i = 0; i < one.out.size(); ++i) off = std::max(off, std::fabs(shared.out[i] - one.out[i]));
      std::printf("        %s: up to %d at once, peak %.3f, several threads within %.2g\n", label.c_str(), one.voices,
                  static_cast<double>(peak), static_cast<double>(off));
      MP_CHECK(peak > 0.01f, label + ": the chords are heard");
      MP_CHECK(all.voices == one.voices && shared.voices == one.voices, label + ": as many voices either way");
      MP_CHECK(all.out == one.out, label + ": a chord's pipes together sound as one by one, to the bit");
      MP_CHECK(off <= 1.0e-5f * std::max(1.0f, peak), label + ": and the same shared out among the render threads");
      MP_CHECK(one.glances && all.glances && shared.glances, label + ": the slots' summaries hold");
    }
    root.deleteRecursively();
  }
};
ChordsTogetherTest g_chordsTogether;

// More pipes in one block than are shared out at a time: every key at once.
class HugeChordTest final : public mp::test::Test {
public:
  HugeChordTest() : Test("functional.voice.huge-chord", Category::Functional) {}
  void run() override {
    const auto root = folder("mp-huge-chord");
    const auto odf = writeOrgan(root, 40, true);
    const Take one = playMuch(odf, "0", 1, 0, kKeys, 12);
    const Take all = playMuch(odf, "1", 1, 0, kKeys, 12);
    const Take shared = playMuch(odf, "1", 4, 0, kKeys, 12);
    float off = 0.0f, peak = 0.0f;
    for (size_t i = 0; i < std::min(one.out.size(), shared.out.size()); ++i) {
      off = std::max(off, std::fabs(shared.out[i] - one.out[i]));
      peak = std::max(peak, std::fabs(one.out[i]));
    }
    MP_CHECK(one.voices > 2300, "every key of forty stops speaks, " + std::to_string(one.voices) + " voices");
    MP_CHECK(all.out == one.out && all.voices == one.voices, "together as one by one, to the bit");
    MP_CHECK(shared.voices == one.voices && off <= 1.0e-5f * std::max(1.0f, peak), "and shared out");
    MP_CHECK(one.glances && all.glances && shared.glances, "the slots' summaries hold");
    root.deleteRecursively();
  }
};
HugeChordTest g_hugeChord;

class DirectKeyWakesTest final : public mp::test::Test {
public:
  DirectKeyWakesTest() : Test("functional.voice.direct-key-wakes", Category::Functional) {}
  void run() override {
    const auto root = folder("mp-direct-wakes");
    const auto odf = writeOrgan(root, 2);
    mp::MasterpieceProcessor proc;
    proc.setRateAndBufferSizeDetails(48000.0, 256);
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
    proc.setRenderThreadsChosen(4);
    juce::AudioBuffer<float> buffer(proc.getTotalNumOutputChannels(), 256);
    const auto block = [&] {
      juce::MidiBuffer midi;
      proc.processBlock(buffer, midi);
      return proc.voiceEngine().startWakes();
    };
    for (int i = 0; i < 4; ++i) block();
    const auto quiet = block();
    if (proc.voiceEngine().renderThreads() > 1) {
      press(proc, {0, 4, 7}, true);
      MP_CHECK(block() == quiet + 1, "a chord on the manual itself wakes the render threads, once");
      MP_CHECK(block() == quiet + 1, "a held chord does not");
      press(proc, {0, 4, 7}, false);
      MP_CHECK(block() == quiet + 1, "nor does letting it go");
    }
    proc.settingsFileFor(odf).deleteFile();
    root.deleteRecursively();
  }
};
DirectKeyWakesTest g_directKeyWakes;

// The audio thread's time to start a full registration's chord, with the
// caches full of something else, as a block that renders thousands of voices
// leaves them. A block of 16 frames: nearly all of it is the starts.
class PipeStartsPerfTest final : public mp::test::Test {
public:
  PipeStartsPerfTest() : Test("perf.voice.pipe-starts", Category::Perf) {}
  void run() override {
    constexpr int kRanks = 120, kRounds = 40;
    const std::vector<int> chords[2] = {{0, 4, 7, 12, 16, 19, 24, 28, 31, 36, 40, 43, 48, 52, 55},
                                        {1, 5, 8, 13, 17, 20, 25, 29, 32, 37, 41, 44, 49, 53, 56}};
    const auto root = folder("mp-pipe-starts-perf");
    const auto odf = writeOrgan(root, kRanks);
    std::vector<uint64_t> other(size_t{96} << 17, 1);  // 96 MB
    for (const char* feature : {"0", "1", "0", "1"}) {
      setFeature(feature);
      mp::MasterpieceProcessor proc;
      proc.setRateAndBufferSizeDetails(96000.0, 512);
      proc.prepareToPlay(96000.0, 512);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      proc.setRenderThreadsChosen(1);
      juce::AudioBuffer<float> wide(proc.getTotalNumOutputChannels(), 512), small(wide.getNumChannels(), 16);
      juce::MidiBuffer midi;
      std::vector<double> us;
      int started = 0;
      uint64_t sum = 0;
      for (int round = 0; round < kRounds; ++round) {
        const auto& chord = chords[round % 2];
        press(proc, chord, true);
        for (size_t i = 0; i < other.size(); i += 8) sum += other[i]++;
        const int before = proc.voiceEngine().stats().activeVoices;
        const auto t0 = std::chrono::steady_clock::now();
        proc.processBlock(small, midi);
        const auto t1 = std::chrono::steady_clock::now();
        us.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
        started = std::max(started, proc.voiceEngine().stats().activeVoices - before);
        press(proc, chord, false);
        for (int i = 0; i < 400 && (i == 0 || proc.voiceEngine().stats().activeVoices > 0); ++i)
          proc.processBlock(wide, midi);
      }
      std::sort(us.begin(), us.end());
      std::printf("        %s: %d pipes in one block, median %.0f us, best %.0f us (%.2f us a pipe)%s\n",
                  *feature == '1' ? "found once, fetched ahead" : "from the tables          ", started,
                  us[us.size() / 2], us.front(), us[us.size() / 2] / std::max(1, started), sum == 0 ? " " : "");
      proc.settingsFileFor(odf).deleteFile();
    }
    setFeature("");
    root.deleteRecursively();
  }
};
PipeStartsPerfTest g_pipeStartsPerf;

}  // namespace
#endif
