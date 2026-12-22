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

void setFeature(const char* value) {
#ifdef _WIN32
  _putenv_s("MP_FEAT_PIPE_STARTS", value);
#else
  if (*value == '\0') unsetenv("MP_FEAT_PIPE_STARTS");
  else setenv("MP_FEAT_PIPE_STARTS", value, 1);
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
std::string organ(int ranks) {
  std::string rankRows, pipes, layers, attacks, stops, stopRanks, switches, samples, boxes, trems;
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
      layers += "<Pipe_SoundEngine01_Layer>" + tag("LayerID", id) + tag("PipeID", id) + "</Pipe_SoundEngine01_Layer>";
      attacks += "<Pipe_SoundEngine01_AttackSample>" + tag("UniqueID", id) + tag("LayerID", id) + tag("SampleID", id) +
                 "</Pipe_SoundEngine01_AttackSample>";
      samples += "<Sample>" + tag("SampleID", id) + tag("InstallationPackageID", 1) + tag("SampleFilename", "tone.wav") +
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

juce::File writeOrgan(const juce::File& root, int ranks) {
  root.deleteRecursively();
  const auto defs = root.getChildFile("OrganDefinitions");
  const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
  defs.createDirectory();
  pkg.createDirectory();
  constexpr int kFrames = 2400;
  juce::WavAudioFormat fmt;
  std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile("tone.wav").createOutputStream());
  juce::StringPairArray meta;
  meta.set("NumSampleLoops", "1");
  meta.set("Loop0Start", "400");
  meta.set("Loop0End", "2300");
  std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
  juce::AudioBuffer<float> tone(1, kFrames);
  for (int i = 0; i < kFrames; ++i)
    tone.setSample(0, i, static_cast<float>(0.2 * std::sin(2.0 * 3.14159265 * 261.63 * i / 48000.0)));
  w->writeFromAudioSampleBuffer(tone, 0, kFrames);
  w.reset();
  const auto odf = defs.getChildFile("starts.Organ_Hauptwerk_xml");
  odf.replaceWithText(organ(ranks));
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
