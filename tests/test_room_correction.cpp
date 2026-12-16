// Room correction per output pair (#1434, #1433, #1437). The FIR filter on
// its own: a Dirac passes the signal as it was, a delayed and scaled one
// delays and scales it, a stereo file's channels go to the pair's left and
// right, a file at another rate is resampled with its level kept, and the
// sibling for the device's rate is taken. In the processor: a pair with no
// correction is the organ's to the last bit; a Dirac changes nothing; a
// delayed filter delays its pair and the pair fed by it is held back to stay
// in time; the latency is reported; the settings come back from the file,
// and a file from before them loads as it did. The Equalizer APO text: an
// AutoEQ-style correction read into the output EQ, its response against the
// file's own filters at every 1/24 octave; and written back out. And the
// cost of a 65536-tap filter per block.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"

#include <limits>

#include "../src/mp_audio/EqText.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/RoomCorrection.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <chrono>
#include <cmath>
#include <complex>
#include <cstring>
#include <functional>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

namespace {

using mp::test::Category;

constexpr double kPi = 3.14159265358979323846;
constexpr double kRate = 48000.0;
constexpr int kBlock = 256;

juce::File tempDir(const juce::String& name) {
  auto d = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
  d.deleteRecursively();
  d.createDirectory();
  return d;
}

// The global settings file as it was before a test, put back after it: a
// test that writes the file must not leave its settings (sample storage
// among them) to the tests after it.
struct KeepGlobal {
  juce::File file;
  bool existed = false;
  juce::String content;
  KeepGlobal() : file(mp::MasterpieceProcessor().globalSettingsFile()) {
    existed = file.existsAsFile();
    if (existed) content = file.loadFileAsString();
  }
  ~KeepGlobal() {
    if (existed)
      file.replaceWithText(content);
    else
      file.deleteFile();
  }
};

// A filter as a 32-bit float WAV.
void writeWav(const juce::File& f, const juce::AudioBuffer<float>& taps, double rate) {
  f.deleteFile();
  juce::WavAudioFormat fmt;
  std::unique_ptr<juce::FileOutputStream> os(f.createOutputStream());
  std::unique_ptr<juce::AudioFormatWriter> w(
      fmt.createWriterFor(os.release(), rate, static_cast<unsigned>(taps.getNumChannels()), 32, {}, 0));
  w->writeFromAudioSampleBuffer(taps, 0, taps.getNumSamples());
}

// `length` taps, `gain` at `at` on each channel given.
juce::AudioBuffer<float> impulse(int channels, int length, std::vector<std::pair<int, float>> perChannel) {
  juce::AudioBuffer<float> b(channels, length);
  b.clear();
  for (int ch = 0; ch < channels; ++ch) {
    const auto& [at, gain] = perChannel[static_cast<size_t>(std::min<int>(ch, static_cast<int>(perChannel.size()) - 1))];
    b.setSample(ch, at, gain);
  }
  return b;
}

juce::AudioBuffer<float> noise(int channels, int frames, unsigned seed) {
  juce::AudioBuffer<float> b(channels, frames);
  std::mt19937 rng(seed);
  std::uniform_real_distribution<float> u(-0.5f, 0.5f);
  for (int ch = 0; ch < channels; ++ch)
    for (int i = 0; i < frames; ++i) b.setSample(ch, i, u(rng));
  return b;
}

// `in` through `c`, block by block.
juce::AudioBuffer<float> pass(mp::RoomCorrection& c, const juce::AudioBuffer<float>& in, int block = kBlock) {
  juce::AudioBuffer<float> out;
  out.makeCopyOf(in);
  for (int i = 0; i < out.getNumSamples(); i += block) {
    const int n = std::min(block, out.getNumSamples() - i);
    float* ch[2] = {out.getWritePointer(0) + i, out.getWritePointer(std::min(1, out.getNumChannels() - 1)) + i};
    c.process(ch, out.getNumChannels(), n);
  }
  return out;
}

// The largest difference of `out` from `gain` * `in` `delay` frames late.
float worst(const juce::AudioBuffer<float>& in, const juce::AudioBuffer<float>& out, int chIn, int chOut, int delay,
            float gain) {
  float w = 0.0f;
  for (int i = 0; i < out.getNumSamples(); ++i) {
    const float want = i >= delay ? gain * in.getSample(chIn, i - delay) : 0.0f;
    w = std::max(w, std::fabs(out.getSample(chOut, i) - want));
  }
  return w;
}

class DiracTest final : public mp::test::Test {
public:
  DiracTest() : Test("functional.room-correction.dirac", Category::Functional) {}
  void run() override {
    mp::RoomCorrection c;
    MP_CHECK(c.load(impulse(1, 4096, {{0, 1.0f}}), kRate, kBlock), "a Dirac loads");
    MP_CHECK(c.delay() == 0 && c.length() == 4096 && !c.stereo(), "no delay, 4096 taps, mono");
    const auto in = noise(2, 48000, 1);
    const auto out = pass(c, in);
    MP_CHECK(worst(in, out, 0, 0, 0, 1.0f) < 1.0e-5f && worst(in, out, 1, 1, 0, 1.0f) < 1.0e-5f,
             "the output is the input on both sides, to the convolution's rounding: " +
                 std::to_string(worst(in, out, 0, 0, 0, 1.0f)));
  }
};
static DiracTest g_dirac;

class DelayLevelTest final : public mp::test::Test {
public:
  DelayLevelTest() : Test("functional.room-correction.delay-and-level", Category::Functional) {}
  void run() override {
    mp::RoomCorrection c;
    MP_CHECK(c.load(impulse(1, 8192, {{300, 0.5f}}), kRate, kBlock), "a delayed, scaled impulse loads");
    MP_CHECK(c.delay() == 300, "its delay is where its peak is: " + std::to_string(c.delay()));
    const auto in = noise(2, 48000, 2);
    auto out = pass(c, in);
    MP_CHECK(worst(in, out, 0, 0, 300, 0.5f) < 1.0e-5f && worst(in, out, 1, 1, 300, 0.5f) < 1.0e-5f,
             "the output is half the input, 300 frames late");
    // A long tail, past the head: the tail's partitions are in time too.
    mp::RoomCorrection far;
    MP_CHECK(far.load(impulse(1, 65536, {{40000, -0.25f}}), kRate, 64), "a filter with its peak far down loads");
    out = pass(far, in, 64);
    MP_CHECK(worst(in, out, 0, 0, 40000, -0.25f) < 1.0e-5f, "40000 frames late, inverted, a quarter");
    // The trim, on top of the file's level, ramped over one block.
    mp::RoomCorrection trim;
    trim.setLevelDb(-6.0206f);
    MP_CHECK(trim.load(impulse(1, 1024, {{0, 1.0f}}), kRate, kBlock), "loads");
    out = pass(trim, in);
    MP_CHECK(worst(in, out, 0, 0, 0, 0.5f) < 1.0e-5f, "a trim of -6 dB halves it");
    trim.setLevelDb(0.0f);
    out = pass(trim, in);
    float late = 0.0f;
    for (int i = kBlock; i < in.getNumSamples(); ++i)
      late = std::max(late, std::fabs(out.getSample(0, i) - in.getSample(0, i)));
    MP_CHECK(late < 1.0e-5f, "back to 0 dB after one block");
  }
};
static DelayLevelTest g_delayLevel;

class StereoTest final : public mp::test::Test {
public:
  StereoTest() : Test("functional.room-correction.stereo", Category::Functional) {}
  void run() override {
    const auto dir = tempDir("mp-room-correction-stereo");
    const auto file = dir.getChildFile("stereo.wav");
    writeWav(file, impulse(2, 2048, {{0, 1.0f}, {10, 0.25f}}), kRate);
    mp::RoomCorrection::Filter f;
    MP_CHECK(mp::RoomCorrection::read(file, kRate, f), "a two-channel WAV is read");
    mp::RoomCorrection c;
    MP_CHECK(c.load(std::move(f), kRate, kBlock) && c.stereo(), "and loads as a stereo filter");
    const auto in = noise(2, 24000, 3);
    const auto out = pass(c, in);
    MP_CHECK(worst(in, out, 0, 0, 0, 1.0f) < 1.0e-5f, "the file's first channel is the pair's left");
    MP_CHECK(worst(in, out, 1, 1, 10, 0.25f) < 1.0e-5f, "its second the pair's right, from the right only");
    // Three channels or silence: not a filter.
    juce::String why;
    juce::AudioBuffer<float> silent(1, 64);
    silent.clear();
    writeWav(file, silent, kRate);
    MP_CHECK(!mp::RoomCorrection::read(file, kRate, f, &why) && why.isNotEmpty(), "a silent file is refused");
    // A float file with NaN or infinity among its taps would turn every
    // block after it into NaN: refused.
    for (const float bad : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
      auto taps = impulse(1, 256, {{0, 1.0f}});
      taps.setSample(0, 100, bad);
      writeWav(file, taps, kRate);
      why.clear();
      MP_CHECK(!mp::RoomCorrection::read(file, kRate, f, &why) && why.isNotEmpty(),
               "a filter with NaN or infinity is refused");
    }
    MP_CHECK(!mp::RoomCorrection::read(dir.getChildFile("none.wav"), kRate, f, &why), "a missing file is refused");
    dir.deleteRecursively();
  }
};
static StereoTest g_stereo;

class ResampledTest final : public mp::test::Test {
public:
  ResampledTest() : Test("functional.room-correction.resampled", Category::Functional) {}
  void run() override {
    const auto dir = tempDir("mp-room-correction-rate");
    const auto at44 = dir.getChildFile("room.wav");
    writeWav(at44, impulse(1, 2048, {{100, 1.0f}}), 44100.0);
    mp::RoomCorrection::Filter f;
    MP_CHECK(mp::RoomCorrection::read(at44, kRate, f) && f.rate == 44100.0, "a 44.1 kHz filter is read");
    mp::RoomCorrection c;
    MP_CHECK(c.load(std::move(f), kRate, kBlock), "and loads at 48 kHz");
    MP_CHECK(std::abs(c.delay() - 109) <= 1, "its delay in 48 kHz frames: " + std::to_string(c.delay()));
    // A 1 kHz sine keeps its level.
    juce::AudioBuffer<float> sine(1, 48000);
    for (int i = 0; i < 48000; ++i) sine.setSample(0, i, static_cast<float>(0.5 * std::sin(2.0 * kPi * 1000.0 * i / kRate)));
    const auto out = pass(c, sine);
    const double db = 20.0 * std::log10(out.getRMSLevel(0, 8000, 40000) / sine.getRMSLevel(0, 8000, 40000));
    MP_CHECK(std::fabs(db) < 0.1, "its level is kept, " + std::to_string(db) + " dB");
    // A package with a file per rate: the device's is taken.
    const auto a = dir.getChildFile("corr-44100Hz.wav"), b = dir.getChildFile("corr-48000Hz.wav");
    writeWav(a, impulse(1, 64, {{0, 1.0f}}), 44100.0);
    writeWav(b, impulse(1, 64, {{0, 0.5f}}), 48000.0);
    MP_CHECK(mp::RoomCorrection::read(a, kRate, f) && f.rate == kRate && f.file == b, "the 48 kHz sibling is read");
    dir.deleteRecursively();
  }
};
static ResampledTest g_resampled;

// --- in the processor ------------------------------------------------------

// One rank, one pipe at key 36, its sample noise looped.
struct NoiseOrgan {
  juce::File odf, root;
  explicit NoiseOrgan(const juce::String& name) {
    root = tempDir(name);
    const auto defs = root.getChildFile("OrganDefinitions");
    const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    defs.createDirectory();
    pkg.createDirectory();
    {
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile("noise.wav").createOutputStream());
      juce::StringPairArray meta;
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", "1000");
      meta.set("Loop0End", "47000");
      meta.set("MidiUnityNote", "36");
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), kRate, 1, 24, meta, 0));
      const auto wave = noise(1, 48000, 1434);
      w->writeFromAudioSampleBuffer(wave, 0, 48000);
    }
    odf = defs.getChildFile("noise.Organ_Hauptwerk_xml");
    odf.replaceWithText(
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Noise</Identification_Name>"
        "<Identification_UniqueOrganID>1434</Identification_UniqueOrganID></_General></ObjectList>"
        "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
        "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
        "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
        "<SampleFilename>noise.wav</SampleFilename></Sample></ObjectList>"
        "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>R</Name></Rank></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\"><Pipe_SoundEngine01><PipeID>3000</PipeID><RankID>201</RankID>"
        "<NormalMIDINoteNumber>36</NormalMIDINoteNumber></Pipe_SoundEngine01></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\"><Pipe_SoundEngine01_Layer><LayerID>100000</LayerID>"
        "<PipeID>3000</PipeID></Pipe_SoundEngine01_Layer></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\"><Pipe_SoundEngine01_AttackSample>"
        "<UniqueID>200000</UniqueID><LayerID>100000</LayerID><SampleID>101</SampleID>"
        "</Pipe_SoundEngine01_AttackSample></ObjectList>"
        "<ObjectList ObjectType=\"Keyboard\"><Keyboard><KeyboardID>701</KeyboardID><Name>I</Name>"
        "<DefaultInputOutputKeyboardAsgnCode>1</DefaultInputOutputKeyboardAsgnCode>"
        "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey>"
        "</Keyboard></ObjectList>"
        "<ObjectList ObjectType=\"Division\"><Division><DivisionID>801</DivisionID><Name>G</Name></Division></ObjectList>"
        "<ObjectList ObjectType=\"KeyAction\"><KeyAction><SourceKeyboardID>701</SourceKeyboardID>"
        "<DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>801</DestDivisionID>"
        "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode>"
        "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>"
        "</ObjectList><ObjectList ObjectType=\"Stop\"><Stop><StopID>901</StopID><Name>S</Name>"
        "<DivisionID>801</DivisionID><ControllingSwitchID>1101</ControllingSwitchID></Stop></ObjectList>"
        "<ObjectList ObjectType=\"StopRank\"><StopRank><StopID>901</StopID><RankID>201</RankID>"
        "<MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
        "<NumberOfMappedDivisionInputNodes>1</NumberOfMappedDivisionInputNodes></StopRank></ObjectList>"
        "<ObjectList ObjectType=\"Switch\"><Switch><SwitchID>1101</SwitchID><Name>W</Name><Latching>Y</Latching>"
        "</Switch></ObjectList></Hauptwerk>");
  }
  ~NoiseOrgan() { root.deleteRecursively(); }
};

using SetUp = std::function<void(mp::MasterpieceProcessor&)>;
constexpr int kBlocks = 120;

juce::AudioBuffer<float> render(const juce::File& odf, int outputs, const SetUp& setUp, int* latency = nullptr) {
  mp::MasterpieceProcessor proc;
  juce::AudioProcessor::BusesLayout layout;
  layout.outputBuses.add(outputs == 2 ? juce::AudioChannelSet::stereo()
                                      : juce::AudioChannelSet::discreteChannels(outputs));
  MP_CHECK(proc.setBusesLayout(layout), "the processor takes the outputs");
  proc.prepareToPlay(kRate, kBlock);
  MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
  setUp(proc);
  if (latency != nullptr) *latency = proc.getLatencySamples();
  proc.setStopEngaged(901, true);
  juce::AudioBuffer<float> buffer(outputs, kBlock), all(outputs, kBlock * kBlocks);
  juce::MidiBuffer on, none;
  on.addEvent(juce::MidiMessage::noteOn(1, 36, 0.8f), 0);
  for (int block = 0; block < kBlocks; ++block) {
    buffer.clear();
    proc.processBlock(buffer, block == 0 ? on : none);
    for (int ch = 0; ch < outputs; ++ch) all.copyFrom(ch, block * kBlock, buffer, ch, 0, kBlock);
  }
  proc.releaseResources();
  return all;
}

bool sameBits(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b) {
  if (a.getNumChannels() != b.getNumChannels() || a.getNumSamples() != b.getNumSamples()) return false;
  for (int ch = 0; ch < a.getNumChannels(); ++ch)
    if (std::memcmp(a.getReadPointer(ch), b.getReadPointer(ch), sizeof(float) * static_cast<size_t>(a.getNumSamples())) != 0)
      return false;
  return true;
}

class NoCorrectionTest final : public mp::test::Test {
public:
  NoCorrectionTest() : Test("functional.room-correction.none-bit-identical", Category::Functional) {}
  void run() override {
    const NoiseOrgan organ("mp-room-correction-none");
    const auto ir = organ.root.getChildFile("dirac.wav");
    writeWav(ir, impulse(1, 1024, {{0, 1.0f}}), kRate);
    const auto ref = render(organ.odf, 2, [](mp::MasterpieceProcessor&) {});
    MP_CHECK(ref.getMagnitude(0, ref.getNumSamples()) > 0.01f, "the organ sounds");
    const auto cleared = render(organ.odf, 2, [&](mp::MasterpieceProcessor& p) {
      MP_CHECK(p.setRoomCorrection(1, ir), "a correction is set");
      p.clearRoomCorrection(1);
    });
    MP_CHECK(sameBits(ref, cleared), "a correction taken away leaves the output as it was, to the bit");
    int latency = -1;
    const auto off = render(
        organ.odf, 2,
        [&](mp::MasterpieceProcessor& p) {
          MP_CHECK(p.setRoomCorrection(1, ir), "a correction is set");
          p.setRoomCorrectionOn(1, false);
          MP_CHECK(!p.roomCorrectionHeard(1) && p.roomCorrection(1).file == ir.getFullPathName().toStdString(),
                   "off, it is kept and not heard");
        },
        &latency);
    MP_CHECK(sameBits(ref, off), "a correction turned off leaves the output as it was, to the bit");
    MP_CHECK(latency == 0, "and adds no latency");
  }
};
static NoCorrectionTest g_none;

class ProcessorDiracTest final : public mp::test::Test {
public:
  ProcessorDiracTest() : Test("functional.room-correction.processor-dirac", Category::Functional) {}
  void run() override {
    const NoiseOrgan organ("mp-room-correction-dirac");
    const auto ir = organ.root.getChildFile("dirac.wav");
    writeWav(ir, impulse(2, 4096, {{0, 1.0f}}), kRate);
    const auto ref = render(organ.odf, 2, [](mp::MasterpieceProcessor&) {});
    int latency = -1;
    const auto out = render(
        organ.odf, 2,
        [&](mp::MasterpieceProcessor& p) {
          MP_CHECK(p.setRoomCorrection(1, ir) && p.roomCorrectionHeard(1), "a Dirac on the pair is heard");
        },
        &latency);
    MP_CHECK(latency == 0, "a Dirac adds no latency");
    for (int ch = 0; ch < 2; ++ch)
      MP_CHECK(worst(ref, out, ch, ch, 0, 1.0f) < 2.0e-5f,
               "the pair's output is the organ's, to the convolution's rounding: " +
                   std::to_string(worst(ref, out, ch, ch, 0, 1.0f)));
  }
};
static ProcessorDiracTest g_processorDirac;

// Pair 1 corrected by a filter 480 frames late at half level; pair 2, fed
// by pair 1 through a send and with no correction, held back 480 frames to
// stay in time with it.
class AlignedTest final : public mp::test::Test {
public:
  AlignedTest() : Test("functional.room-correction.processor-delay-aligned", Category::Functional) {}
  void run() override {
    const NoiseOrgan organ("mp-room-correction-aligned");
    const auto ir = organ.root.getChildFile("late.wav");
    writeWav(ir, impulse(1, 2048, {{480, 0.5f}}), kRate);
    const auto twoPairs = [](mp::MasterpieceProcessor& p) {
      p.setPairCount(2);
      p.setPairLayout(1, false, {0, 1});
      p.setPairLayout(2, false, {2, 3});
      p.setOutputSends(1, {2});
    };
    const auto ref = render(organ.odf, 4, twoPairs);
    MP_CHECK(ref.getMagnitude(2, 0, ref.getNumSamples()) > 0.01f, "pair 2 sounds through the send");
    int latency = -1;
    const auto out = render(
        organ.odf, 4,
        [&](mp::MasterpieceProcessor& p) {
          twoPairs(p);
          MP_CHECK(p.setRoomCorrection(1, ir), "the correction is set on pair 1");
          MP_CHECK(p.roomCorrectionLatency() == 480, "the corrections' latency is the filter's delay");
        },
        &latency);
    MP_CHECK(latency == 480, "and the host is told: " + std::to_string(latency));
    MP_CHECK(worst(ref, out, 0, 0, 480, 0.5f) < 2.0e-5f && worst(ref, out, 1, 1, 480, 0.5f) < 2.0e-5f,
             "pair 1 is half the organ, 480 frames late");
    MP_CHECK(worst(ref, out, 2, 2, 480, 1.0f) < 1.0e-6f && worst(ref, out, 3, 3, 480, 1.0f) < 1.0e-6f,
             "pair 2 is the organ, held back 480 frames to stay in time");
  }
};
static AlignedTest g_aligned;

class SettingsTest final : public mp::test::Test {
public:
  SettingsTest() : Test("functional.room-correction.settings", Category::Functional) {}
  void run() override {
    KeepGlobal kept;
    const auto dir = tempDir("mp-room-correction settings");
    const auto ir = dir.getChildFile("my room.wav");
    writeWav(ir, impulse(2, 512, {{0, 1.0f}}), kRate);
    {
      mp::MasterpieceProcessor p;
      p.setPairCount(2);
      MP_CHECK(p.setRoomCorrection(2, ir), "set on pair 2");
      p.setRoomCorrectionLevelDb(2, -3.5f);
      p.setRoomCorrectionOn(2, false);
      MP_CHECK(p.saveGlobalDefaults(), "the global file is written");
      const auto text = p.globalSettingsFile().loadFileAsString();
      MP_CHECK(text.contains("buscorr 2 0 -3.50 " + ir.getFullPathName()),
               "kept with the outputs: " + text.toStdString());
    }
    {
      mp::MasterpieceProcessor next;
      next.loadGlobalDefaults();
      const auto c = next.roomCorrection(2);
      MP_CHECK(c.file == ir.getFullPathName().toStdString() && !c.on && c.levelDb == -3.5f,
               "and read back as it was, the path with its space");
      MP_CHECK(next.roomCorrection(1).file.empty(), "pair 1 has none");
      next.clearRoomCorrection(2);
      MP_CHECK(next.saveGlobalDefaults() && !next.globalSettingsFile().loadFileAsString().contains("buscorr"),
               "taken away, it is not written");
    }
    dir.deleteRecursively();
  }
};
static SettingsTest g_settings;

// A global file from before room correction: its outputs as they were.
class OldSettingsTest final : public mp::test::Test {
public:
  OldSettingsTest() : Test("functional.room-correction.old-settings", Category::Functional) {}
  void run() override {
    KeepGlobal kept;
    mp::MasterpieceProcessor probe;
    const auto file = probe.globalSettingsFile();
    file.getParentDirectory().createDirectory();
    const juce::String old = "buses 1:0,1 2:2,3\n"
                             "busname 2 Gallery\n"
                             "buseq 2 1 -2 6 -4 3 -6 0 9 -3 0 5 -8\n"
                             "busfilt 2 80.0 3 0.0 3 1.50 0\n";
    file.replaceWithText(old);
    mp::MasterpieceProcessor p;
    p.loadGlobalDefaults();
    MP_CHECK(p.roomCorrection(1).file.empty() && p.roomCorrection(2).file.empty(), "no pair has a correction");
    MP_CHECK(p.roomCorrectionLatency() == 0, "and no latency");
    MP_CHECK(p.eqProfileNames().empty() && p.busEqProfile(2).empty(), "no EQ profile, and no pair follows one");
    MP_CHECK(p.busEq(2).on && p.busEq(2).gainDb == -2.0 && p.busEq(2).bandsDb[0] == 6.0 && p.busFilters(2).highPassHz == 80.0f,
             "the EQ and the filters are read as before");
    MP_CHECK(p.saveGlobalDefaults(), "written again");
    const auto text = file.loadFileAsString();
    MP_CHECK(text.contains("buseq 2 1 -2 6 -4 3 -6 0 9 -3 0 5 -8") && text.contains("busname 2 Gallery") &&
                 !text.contains("buscorr") && !text.contains("eqprofile") && !text.contains("busprofile"),
             "the same outputs, and no correction line: " + text.toStdString());
  }
};
static OldSettingsTest g_oldSettings;

// --- Equalizer APO text (#1433) --------------------------------------------

// The cookbook's filters as Equalizer APO runs them, worked out here on
// their own: a shelf with a Q, alpha = sin(w0) / 2Q.
double apoDb(const mp::EqTextFilter& f, double hz, double rate = kRate) {
  if (!f.on) return 0.0;
  const double A = std::pow(10.0, f.db / 40.0), w0 = 2.0 * kPi * f.hz / rate;
  const double cw = std::cos(w0), alpha = std::sin(w0) / (2.0 * f.q);
  double b0, b1, b2, a0, a1, a2;
  if (f.type == mp::EqTextFilter::Peak) {
    b0 = 1 + alpha * A, b1 = -2 * cw, b2 = 1 - alpha * A, a0 = 1 + alpha / A, a1 = -2 * cw, a2 = 1 - alpha / A;
  } else {
    const double k = 2.0 * std::sqrt(A) * alpha;
    const bool low = f.type == mp::EqTextFilter::LowShelf;
    const double s = low ? 1.0 : -1.0;
    b0 = A * ((A + 1) - s * (A - 1) * cw + k);
    b1 = s * 2 * A * ((A - 1) - s * (A + 1) * cw);
    b2 = A * ((A + 1) - s * (A - 1) * cw - k);
    a0 = (A + 1) + s * (A - 1) * cw + k;
    a1 = -s * 2 * ((A - 1) + s * (A + 1) * cw);
    a2 = (A + 1) + s * (A - 1) * cw - k;
  }
  const std::complex<double> z = std::polar(1.0, -2.0 * kPi * hz / rate);
  return 20.0 * std::log10(std::abs((b0 + b1 * z + b2 * z * z) / (a0 + a1 * z + a2 * z * z)));
}

// A headphone correction as AutoEQ writes it: a preamp, a low shelf, eight
// peaks, a high shelf; then lines the EQ cannot hold.
const char* const kAutoEq = "Preamp: -6.4 dB\r\n"
                            "Filter 1: ON LSC Fc 105 Hz Gain 5.6 dB Q 0.70\r\n"
                            "Filter 2: ON PK Fc 180 Hz Gain -3.2 dB Q 0.95\r\n"
                            "Filter 3: ON PK Fc 520 Hz Gain 1.8 dB Q 1.40\r\n"
                            "Filter 4: ON PK Fc 1150 Hz Gain -2.6 dB Q 2.10\r\n"
                            "Filter 5: ON PK Fc 2300 Hz Gain 4.1 dB Q 3.00\r\n"
                            "Filter 6: ON PK Fc 3400 Hz Gain -5.2 dB Q 4.20\r\n"
                            "Filter 7: ON PK Fc 5200 Hz Gain 3.3 dB Q 2.80\r\n"
                            "Filter 8: ON PK Fc 6800 Hz Gain -4.4 dB Q 5.00\r\n"
                            "Filter 9: ON PK Fc 8900 Hz Gain 2.2 dB Q 1.20\r\n"
                            "Filter 10: ON HSC Fc 10000 Hz Gain -2.4 dB Q 0.70\r\n";

class ApoImportTest final : public mp::test::Test {
public:
  ApoImportTest() : Test("functional.room-correction.apo-import", Category::Functional) {}
  void run() override {
    const auto text = mp::EqText::parse(kAutoEq);
    MP_CHECK(text.filters.size() == 10 && text.skipped.empty() && text.preampDb == -6.4,
             "ten filters and the preamp are read");
    std::vector<std::string> left;
    const auto eq = text.toEq(left);
    MP_CHECK(left.empty(), "every filter fits the EQ");
    MP_CHECK(eq.count == 10 && eq.type[0] == mp::EqBandType::LowShelf && eq.type[1] == mp::EqBandType::Peak &&
                 eq.type[9] == mp::EqBandType::HighShelf,
             "each filter a band of its own type, in the file's order");
    MP_CHECK(eq.on && eq.gainDb == -6.4, "the preamp is the EQ's gain");
    // Every 1/24 octave from 20 Hz to 20 kHz.
    double worstDb = 0.0, at = 0.0;
    for (double hz = 20.0; hz <= 20000.0; hz *= std::pow(2.0, 1.0 / 24.0)) {
      double want = text.preampDb;
      for (const auto& f : text.filters) want += apoDb(f, hz);
      const double err = std::fabs(mp::VoicingEq::responseDb(eq, hz) - want);
      if (err > worstDb) worstDb = err, at = hz;
    }
    MP_CHECK(worstDb < 0.01, "the EQ's response is the file's within 0.01 dB; worst " + std::to_string(worstDb) +
                                 " dB at " + std::to_string(at) + " Hz");

    // REW's other forms: a shelf with a slope, a peak by bandwidth, an OFF
    // filter, a high-pass and a notch, and a line that is no filter.
    const auto rew = mp::EqText::parse("Filter Settings file\n"
                                       "Filter 1: ON HS 12dB Fc 8000 Hz Gain 2 dB\n"
                                       "Filter 2: ON PK Fc 1000 Hz Gain 2 dB BW Oct 1.0\n"
                                       "Filter 3: OFF PK Fc 300 Hz Gain -4 dB Q 2\n"
                                       "Filter 4: ON HP Fc 30 Hz\n"
                                       "Filter 5: ON NO Fc 50 Hz Q 10\n"
                                       "Filter 6: ON BP Fc 50 Hz\n");
    MP_CHECK(rew.filters.size() == 5 && rew.skipped.size() == 2, "five filters read, two lines skipped");
    std::vector<std::string> named;
    const auto e2 = rew.toEq(named);
    MP_CHECK(e2.count == 5, "five bands");
    MP_CHECK(e2.type[0] == mp::EqBandType::HighShelf && e2.bandsDb[0] == 2.0 &&
                 std::fabs(e2.q[0] - mp::VoicingEqSettings::kDefaultQ) < 1e-9,
             "a 12 dB shelf is the EQ's steepest");
    MP_CHECK(std::fabs(e2.q[1] - std::sqrt(2.0)) < 1e-9 && e2.bandsDb[1] == 2.0, "one octave is Q 1.41");
    MP_CHECK(e2.bandsDb[2] == 0.0 && e2.hz[2] == 300.0 && e2.q[2] == 2.0, "the OFF filter is kept at 0 dB");
    MP_CHECK(e2.type[3] == mp::EqBandType::HighPass && e2.hz[3] == 30.0 && std::fabs(e2.q[3] - 1.0 / std::sqrt(2.0)) < 1e-9,
             "a high-pass, Butterworth");
    MP_CHECK(e2.type[4] == mp::EqBandType::Notch && e2.q[4] == 10.0, "a notch");
    MP_CHECK(named.size() == 3, "the OFF filter and the two skipped lines are named: " + std::to_string(named.size()));

    // More than the EQ's 32 bands: the rest named.
    std::string many;
    for (int i = 0; i < 40; ++i)
      many += "Filter " + std::to_string(i + 1) + ": ON PK Fc " + std::to_string(100 * (i + 1)) + " Hz Gain 1 dB Q 1\n";
    named.clear();
    const auto e3 = mp::EqText::parse(many).toEq(named);
    MP_CHECK(e3.count == 32 && e3.hz[31] == 3200.0 && named.size() == 8, "32 bands taken, eight named");

    // A text of 200,000 filters and lines it cannot read keeps 1,024
    // filters and 256 lines named; one over 8 MB holds no filter.
    std::string endless;
    for (int i = 0; i < 100000; ++i) endless += "Filter: ON PK Fc 100 Hz Gain 1 dB Q 1\nnoise\n";
    const auto big = mp::EqText::parse(endless);
    MP_CHECK(big.filters.size() == 1024 && big.skipped.size() <= 256,
             "an endless text is read in part: " + std::to_string(big.filters.size()) + " filters");
    MP_CHECK(mp::EqText::parse(std::string(9u << 20, '#')).filters.empty(), "a 9 MB text holds no filter");
  }
};
static ApoImportTest g_apoImport;

class ApoExportTest final : public mp::test::Test {
public:
  ApoExportTest() : Test("functional.room-correction.apo-export", Category::Functional) {}
  void run() override {
    std::vector<std::string> left;
    const auto eq = mp::EqText::parse(kAutoEq).toEq(left);
    const auto text = mp::EqText::fromEq(eq);
    MP_CHECK(text.find("Preamp: -6.40 dB") == 0 && text.find("Filter 1: ON LSC Fc 105.00 Hz Gain 5.60 dB Q 0.7") !=
                                                       std::string::npos,
             "written in the same format: " + text);
    const auto back = mp::EqText::parse(text).toEq(left);
    double worstDb = 0.0;
    for (double hz = 20.0; hz <= 20000.0; hz *= std::pow(2.0, 1.0 / 24.0))
      worstDb = std::max(worstDb, std::fabs(mp::VoicingEq::responseDb(eq, hz) - mp::VoicingEq::responseDb(back, hz)));
    MP_CHECK(worstDb < 0.01, "and read back to the same response, within " + std::to_string(worstDb) + " dB");
  }
};
static ApoExportTest g_apoExport;

// --- EQ profiles (#1463) ---------------------------------------------------

class ProfilesTest final : public mp::test::Test {
public:
  ProfilesTest() : Test("functional.room-correction.eq-profiles", Category::Functional) {}
  void run() override {
    KeepGlobal kept;
    mp::VoicingEqSettings bookshelf;
    bookshelf.on = true;
    bookshelf.bandsDb[2] = -3.0;
    bookshelf.addBand();
    bookshelf.type[10] = mp::EqBandType::HighPass;
    bookshelf.hz[10] = 45.0;
    {
      mp::MasterpieceProcessor p;
      p.setPairCount(3);
      MP_CHECK(!p.saveEqProfile("  ", bookshelf), "an empty name is refused");
      MP_CHECK(p.saveEqProfile("Bookshelf | KH 80", bookshelf), "a profile is made");
      MP_CHECK(!p.setBusEqProfile(1, "None such"), "a profile there is not is refused");
      MP_CHECK(p.setBusEqProfile(1, "Bookshelf | KH 80") && p.setBusEqProfile(2, "Bookshelf | KH 80"),
               "pairs 1 and 2 follow it");
      MP_CHECK(p.busEq(2).sameShape(bookshelf) && p.busEq(2).bandsDb == bookshelf.bandsDb, "and take its EQ");
      // A change on one pair changes the profile, and the other pair with it.
      auto louder = bookshelf;
      louder.bandsDb[5] = 4.0;
      p.setBusEq(1, louder);
      mp::VoicingEqSettings kept;
      MP_CHECK(p.eqProfile("Bookshelf | KH 80", kept) && kept.bandsDb[5] == 4.0, "the profile follows the EQ");
      MP_CHECK(p.busEq(2).bandsDb[5] == 4.0, "and so does the other pair");
      MP_CHECK(p.busEq(3).flat(), "pair 3 has none");
      MP_CHECK(p.saveGlobalDefaults(), "the global file is written");
    }
    {
      mp::MasterpieceProcessor next;
      next.loadGlobalDefaults();
      mp::VoicingEqSettings back;
      MP_CHECK(next.eqProfileNames().size() == 1 && next.eqProfile("Bookshelf | KH 80", back),
               "the profile comes back by its name");
      MP_CHECK(back.count == 11 && back.type[10] == mp::EqBandType::HighPass && back.hz[10] == 45.0 &&
                   back.bandsDb[5] == 4.0 && back.on,
               "with its 11 bands");
      MP_CHECK(next.busEqProfile(1) == "Bookshelf | KH 80" && next.busEqProfile(2) == "Bookshelf | KH 80" &&
                   next.busEqProfile(3).empty(),
               "and the pairs that follow it");
      MP_CHECK(next.busEq(2).count == 11 && next.busEq(2).bandsDb[5] == 4.0, "their EQ as it was");
      // Gone: the pairs keep its EQ as their own.
      next.removeEqProfile("Bookshelf | KH 80");
      MP_CHECK(next.eqProfileNames().empty() && next.busEqProfile(1).empty() && next.busEq(1).bandsDb[5] == 4.0,
               "a profile deleted leaves its EQ on the pairs");
      MP_CHECK(next.saveGlobalDefaults(), "written again");
      const auto text = next.globalSettingsFile().loadFileAsString();
      MP_CHECK(!text.contains("eqprofile") && !text.contains("busprofile"), "with no profile lines");
    }
  }
};
static ProfilesTest g_profiles;

class ProfileImportTest final : public mp::test::Test {
public:
  ProfileImportTest() : Test("functional.room-correction.profile-import", Category::Functional) {}
  void run() override {
    mp::MasterpieceProcessor p;
    p.setPairCount(2);
    std::vector<std::string> left;
    MP_CHECK(!p.importEqProfile("Nothing", "Preamp: -3 dB\n", left), "text with no filter makes no profile");
    MP_CHECK(p.eqProfileNames().empty(), "and none is there");
    MP_CHECK(p.importEqProfile("Headphones", kAutoEq, left) && left.empty(), "an AutoEQ file becomes a profile");
    MP_CHECK(p.setBusEqProfile(2, "Headphones"), "pair 2 follows it");
    const auto eq = p.busEq(2);
    MP_CHECK(eq.on && eq.gainDb == -6.4 && eq.count == 10, "the pair's EQ is the file's");
    const auto text = mp::EqText::parse(kAutoEq);
    double worstDb = 0.0;
    for (double hz = 20.0; hz <= 20000.0; hz *= std::pow(2.0, 1.0 / 24.0)) {
      double want = text.preampDb;
      for (const auto& f : text.filters) want += apoDb(f, hz);
      worstDb = std::max(worstDb, std::fabs(mp::VoicingEq::responseDb(eq, hz) - want));
    }
    MP_CHECK(worstDb < 0.01, "its response the file's within 0.01 dB: " + std::to_string(worstDb));
    // Read again: the profile replaced, the pair with it.
    MP_CHECK(p.importEqProfile("Headphones", "Filter 1: ON PK Fc 1000 Hz Gain 3 dB Q 2\n", left), "read again");
    MP_CHECK(p.busEq(2).count == 1 && p.busEq(2).bandsDb[0] == 3.0, "the pair follows the new file");
  }
};
static ProfileImportTest g_profileImport;

// --- cost --------------------------------------------------------------------

class CostTest final : public mp::test::Test {
public:
  CostTest() : Test("perf.room-correction.65536-taps", Category::Perf) {}
  void run() override {
    for (const int block : {64, 256}) {
      // A decaying stereo filter, as a room correction's tail.
      auto taps = noise(2, 65536, 7);
      for (int i = 0; i < 65536; ++i)
        for (int ch = 0; ch < 2; ++ch) taps.setSample(ch, i, taps.getSample(ch, i) * std::exp(-i / 6000.0f));
      mp::RoomCorrection c;
      const auto t0 = std::chrono::steady_clock::now();
      MP_CHECK(c.load(taps, kRate, block), "a 65536-tap filter loads");
      const double loadMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      const int blocks = static_cast<int>(10.0 * kRate) / block;
      const auto in = noise(2, block, 8);
      juce::AudioBuffer<float> work(2, block);
      float* ch[2] = {work.getWritePointer(0), work.getWritePointer(1)};
      const auto timing = mp::test::measure([&] {
        for (int b = 0; b < blocks; ++b) {
          work.makeCopyOf(in, true);
          c.process(ch, 2, block);
        }
      });
      const double perBlockUs = timing.cpuSeconds * 1.0e6 / blocks;
      const double share = timing.cpuSeconds / 10.0;
      std::printf("  room correction, 65536 taps, stereo, block %d: %.1f us a block, %.2f%% of a core, load %.0f ms\n",
                  block, perBlockUs, share * 100.0, loadMs);
      MP_CHECK(share < 0.25, "a 65536-tap stereo filter takes under a quarter of a core");
    }
  }
};
static CostTest g_cost;

} // namespace

#endif
