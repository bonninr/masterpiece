// Samples retuned at load (BakeResampler.h): resampled once to the pitch the
// pipe plays at, and then played with no interpolation.
#include "MpTest.h"

#include "../src/mp_audio/BakeResampler.h"
#include "../src/mp_sampler/VoiceEngine.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {

using mp::test::Category;
constexpr double kPi = 3.14159265358979323846;

// The resampler against the signal it should give: two tones, one of them
// high in the band, at a temperament's worth of retuning; and the frames a
// loop starts and ends on, which stay the frames the file had there.
class BakeResamplerTest final : public mp::test::Test {
public:
  BakeResamplerTest() : Test("functional.samples.tuned-at-load.resampler", Category::Functional) {}
  void run() override {
    const int n = 48000;
    const auto signal = [](double pos) {
      return 0.5 * std::sin(2.0 * kPi * 1000.0 * pos / 48000.0) +
             0.3 * std::sin(2.0 * kPi * 9000.0 * pos / 48000.0 + 0.7);
    };
    std::vector<float> in(n);
    for (int i = 0; i < n; ++i) in[static_cast<size_t>(i)] = static_cast<float>(signal(i));
    for (const double step : {1.0034, 0.9966, 1.0594}) {
      int64_t outFrames = 0;
      const auto knots = mp::BakeResampler::knots(n, step, {10000, 40000}, outFrames);
      MP_CHECK(std::llabs(outFrames - static_cast<int64_t>(n / step)) <= 2,
               "the output is the source's length over the step");
      const int64_t a = mp::BakeResampler::moved(knots, 10000), b = mp::BakeResampler::moved(knots, 40000);
      MP_CHECK(a > 0 && b > a, "both loop points land on frames");
      MP_CHECK(std::llabs((b - a) - std::llround(30000 / step)) <= 1, "the loop keeps its length to a frame");
      std::vector<float> out(static_cast<size_t>(outFrames));
      mp::BakeResampler(step).process(in.data(), n, knots, out.data());
      // The frames at the loop's ends are the file's.
      MP_CHECK(std::fabs(out[static_cast<size_t>(a)] - in[10000]) < 2.0e-4f &&
                   std::fabs(out[static_cast<size_t>(b)] - in[40000]) < 2.0e-4f,
               "the loop's seam holds the file's frames (step " + std::to_string(step) + ")");
      // Away from the ends, against the signal at each frame's own position.
      double err = 0.0, ref = 0.0;
      for (size_t s = 0; s + 1 < knots.size(); ++s) {
        const double local = (knots[s + 1].in - knots[s].in) / static_cast<double>(knots[s + 1].out - knots[s].out);
        for (int64_t j = knots[s].out; j < knots[s + 1].out; ++j) {
          const double pos = knots[s].in + static_cast<double>(j - knots[s].out) * local;
          if (pos < 100.0 || pos > n - 100.0) continue;
          const double want = signal(pos);
          err += (out[static_cast<size_t>(j)] - want) * (out[static_cast<size_t>(j)] - want);
          ref += want * want;
        }
      }
      const double db = 10.0 * std::log10(err / ref + 1.0e-30);
      std::printf("        step %.4f: error %.1f dB\n", step, db);
      MP_CHECK(db < -85.0, "the retuned signal is within -85 dB of the true one (" + std::to_string(db) + " dB)");
    }
  }
};
static BakeResamplerTest g_bakeResampler;


// A loop's fade written into the frames sounds as the fade a voice renders:
// the same tone through the same loop, one with the fade made while it plays
// and one with it in its frames and none to make.
class BakedLoopFadeTest final : public mp::test::Test {
public:
  BakedLoopFadeTest() : Test("functional.samples.tuned-at-load.loop-fade", Category::Functional) {}

  static std::vector<float> render(const mp::SampleBuffer& buffer, double fadeMs) {
    mp::PipeLayer layer;
    layer.layerId = 1;
    mp::AttackSample a;
    a.id = 11;
    a.sample.sampleId = 1;
    layer.attacks.push_back(a);
    mp::Pipe pipe;
    pipe.pipeId = 100;
    pipe.midiNote = 69;
    pipe.layers.push_back(std::move(layer));
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 8, 2);
    eng.setSampleProvider([&](mp::Id id) -> const mp::SampleBuffer* { return id == 1 ? &buffer : nullptr; });
    mp::VoiceStart st;
    st.pipe = &pipe;
    st.layer = &pipe.layers[0];
    st.ratio = 1.0;
    st.gain = 0.5f;
    st.loopCrossfadeMs = fadeMs;
    eng.startVoice(st, 1);
    std::vector<float> all, l(256), r(256);
    float* out[2] = {l.data(), r.data()};
    for (int b = 0; b < 400; ++b) {
      std::fill(l.begin(), l.end(), 0.0f);
      std::fill(r.begin(), r.end(), 0.0f);
      eng.render(out, 2, 256);
      all.insert(all.end(), l.begin(), l.end());
    }
    return all;
  }

  void run() override {
    // A tone whose loop does not close on a whole period: the fade is what
    // makes the wrap smooth, so a fade lost or made twice shows.
    mp::SampleBuffer plain;
    plain.numChannels = 1;
    plain.sampleRate = 48000.0;
    plain.numFrames = 12000;
    plain.frames.resize(12000);
    for (int i = 0; i < 12000; ++i)
      plain.frames[static_cast<size_t>(i)] = static_cast<float>(std::sin(2.0 * kPi * 441.7 * i / 48000.0));
    plain.loopStart = 4000;
    plain.loopEnd = 11000;
    const double fadeMs = 20.0;
    mp::SampleBuffer baked = plain;
    const int64_t len = baked.loopEnd - baked.loopStart, fade = static_cast<int64_t>(fadeMs * 0.001 * 48000.0);
    for (int64_t i = 0; i < fade; ++i) {
      const int64_t p = baked.loopEnd - fade + i;
      const float left = static_cast<float>(static_cast<double>(fade - i) / static_cast<double>(fade));
      const float own = left * left * (3.0f - 2.0f * left);
      baked.frames[static_cast<size_t>(p)] =
          plain.frames[static_cast<size_t>(p)] * own + plain.frames[static_cast<size_t>(p - len)] * (1.0f - own);
    }
    baked.loopFadeBaked = fade;
    const auto played = render(plain, fadeMs);
    const auto stored = render(baked, fadeMs);
    float worst = 0.0f, peak = 0.0f;
    for (size_t i = 0; i < played.size(); ++i) {
      worst = std::max(worst, std::fabs(played[i] - stored[i]));
      peak = std::max(peak, std::fabs(played[i]));
    }
    std::printf("        fade played against fade stored: worst difference %.2e of a peak of %.2f\n", worst, peak);
    MP_CHECK(peak > 0.2f, "the tone sounds");
    MP_CHECK(worst < 1.0e-4f * peak, "the stored fade sounds as the played one");
  }
};
static BakedLoopFadeTest g_bakedLoopFade;

}  // namespace

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"

namespace {

constexpr double kRate = 48000.0;
constexpr int kBlock = 256;

// Three pipes, keys 60 to 62, each its own looped tone recorded a little off
// its note, as a set tuned to another temperament is.
struct TunedOrgan {
  juce::File odf, root;
  explicit TunedOrgan(const juce::String& name, int bits = 24) {
    root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
    root.deleteRecursively();
    const auto defs = root.getChildFile("OrganDefinitions");
    const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    defs.createDirectory();
    pkg.createDirectory();
    juce::String samples, pipes, layers, attacks;
    for (int k = 0; k < 3; ++k) {
      // 12 cents sharp of the note.
      const double hz = 440.0 * std::pow(2.0, (60 + k - 69) / 12.0) * std::pow(2.0, 12.0 / 1200.0);
      const juce::String file = "t" + juce::String(k) + ".wav";
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile(file).createOutputStream());
      juce::StringPairArray meta;
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", "4000");
      // A hundred periods, a whole number of frames: the loop is seamless in the file.
      const int period = static_cast<int>(std::lround(kRate / hz * 100.0));
      meta.set("Loop0End", juce::String(4000 + period));
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), kRate, 1, bits, meta, 0));
      juce::AudioBuffer<float> tone(1, 48000);
      const double exact = kRate / (period / 100.0);
      for (int i = 0; i < 48000; ++i)
        tone.setSample(0, i, 0.4f * static_cast<float>(std::sin(2.0 * kPi * exact * i / kRate)));
      w->writeFromAudioSampleBuffer(tone, 0, 48000);
      const juce::String id(101 + k), pipe(3000 + k), layer(4000 + k), attack(5000 + k);
      samples << "<Sample><SampleID>" << id << "</SampleID><InstallationPackageID>1</InstallationPackageID>"
              << "<SampleFilename>" << file << "</SampleFilename><Pitch_SpecificationMethodCode>4</Pitch_SpecificationMethodCode>"
              << "<Pitch_ExactSamplePitch>" << juce::String(exact, 6) << "</Pitch_ExactSamplePitch></Sample>";
      pipes << "<Pipe_SoundEngine01><PipeID>" << pipe << "</PipeID><RankID>201</RankID><NormalMIDINoteNumber>"
            << juce::String(60 + k) << "</NormalMIDINoteNumber></Pipe_SoundEngine01>";
      layers << "<Pipe_SoundEngine01_Layer><LayerID>" << layer << "</LayerID><PipeID>" << pipe
             << "</PipeID></Pipe_SoundEngine01_Layer>";
      attacks << "<Pipe_SoundEngine01_AttackSample><UniqueID>" << attack << "</UniqueID><LayerID>" << layer
              << "</LayerID><SampleID>" << id << "</SampleID></Pipe_SoundEngine01_AttackSample>";
    }
    odf = defs.getChildFile("tuned.Organ_Hauptwerk_xml");
    odf.replaceWithText(
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Tuned</Identification_Name>"
        "<Identification_UniqueOrganID>4411</Identification_UniqueOrganID></_General></ObjectList>"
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

// Key 61 held for three seconds, the left channel; how many samples the load
// retuned, and the bytes they take.
std::vector<float> play(const juce::File& odf, bool tuned, size_t& retuned, int64_t* bytes = nullptr) {
  mp::MasterpieceProcessor proc;
  proc.licenceAsker = [](const std::string&, const std::string&) { return true; };
  proc.prepareToPlay(kRate, kBlock);
  proc.setTuneAtLoad(tuned);
  proc.overrideCacheMode(mp::SampleLibrary::CacheMode::Off);
  MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
  retuned = proc.retunedSamples();
  if (bytes != nullptr) *bytes = proc.sampleLibrary().residentBytes();
  proc.setStopEngaged(901, true);
  juce::AudioBuffer<float> buffer(2, kBlock);
  juce::MidiBuffer on, none;
  on.addEvent(juce::MidiMessage::noteOn(1, 61, 0.8f), 0);
  std::vector<float> out;
  for (int block = 0; block < static_cast<int>(3.0 * kRate / kBlock); ++block) {
    buffer.clear();
    proc.processBlock(buffer, block == 0 ? on : none);
    out.insert(out.end(), buffer.getReadPointer(0), buffer.getReadPointer(0) + kBlock);
  }
  proc.releaseResources();
  return out;
}

// The pitch of a steady tone from its upward zero crossings, in Hz.
double pitchOf(const std::vector<float>& x, size_t from, size_t to) {
  double first = -1.0, last = -1.0;
  int count = 0;
  for (size_t i = from + 1; i < to; ++i)
    if (x[i - 1] < 0.0f && x[i] >= 0.0f) {
      const double at = static_cast<double>(i - 1) + x[i - 1] / (x[i - 1] - x[i]);
      if (first < 0.0) first = at;
      else ++count;
      last = at;
    }
  return count > 0 ? kRate * count / (last - first) : 0.0;
}

// An organ loaded with its samples retuned sounds at the pitch it sounds at
// loaded as recorded, at the same level, through its loop.
class TunedAtLoadTest final : public mp::test::Test {
public:
  TunedAtLoadTest() : Test("functional.samples.tuned-at-load.organ", Category::Functional) {}
  void run() override {
    const TunedOrgan organ("mp-tuned-at-load");
    mp::MasterpieceProcessor probe;
    KeepFile global(probe.globalSettingsFile());
    KeepFile organSettings(probe.settingsFileFor(organ.odf));
    global.file.getParentDirectory().createDirectory();

    size_t plainCount = 0, tunedCount = 0;
    const auto plain = play(organ.odf, false, plainCount);
    const auto tuned = play(organ.odf, true, tunedCount);
    MP_CHECK(plainCount == 0, "nothing is retuned with the setting off");
    MP_CHECK(tunedCount == 3, "every sample is retuned with it on (" + std::to_string(tunedCount) + ")");

    const double want = 440.0 * std::pow(2.0, (61 - 69) / 12.0);
    const size_t from = 24000, to = plain.size() - 1000;
    const double hzPlain = pitchOf(plain, from, to), hzTuned = pitchOf(tuned, from, to);
    std::printf("        key 61: %.4f Hz as recorded, %.4f Hz retuned, %.4f Hz wanted\n", hzPlain, hzTuned, want);
    MP_CHECK(std::fabs(hzPlain - want) < 0.02, "the note is in tune as recorded");
    MP_CHECK(std::fabs(hzTuned - want) < 0.02, "and in tune retuned");
    const auto rms = [&](const std::vector<float>& x) {
      double s = 0.0;
      for (size_t i = from; i < to; ++i) s += static_cast<double>(x[i]) * x[i];
      return std::sqrt(s / static_cast<double>(to - from));
    };
    const double db = 20.0 * std::log10(rms(tuned) / rms(plain));
    MP_CHECK(std::fabs(db) < 0.1, "at the same level (" + std::to_string(db) + " dB)");
    // Through the loop without a step: no frame jumps by more than the tone
    // moves in a frame.
    float worst = 0.0f;
    for (size_t i = from + 1; i < to; ++i) worst = std::max(worst, std::fabs(tuned[i] - tuned[i - 1]));
    float worstPlain = 0.0f;
    for (size_t i = from + 1; i < to; ++i) worstPlain = std::max(worstPlain, std::fabs(plain[i] - plain[i - 1]));
    MP_CHECK(worst < worstPlain * 1.05f, "the loop's seam has no step");
    organ.root.deleteRecursively();
  }
};
static TunedAtLoadTest g_tunedAtLoad;

// Fastest retunes nothing while the organ plays: the pipe detune goes
// into the samples retuned at load, and the note sounds at the pitch Fast
// gives it by retuning at the strike.
class FastestBakesDetuneTest final : public mp::test::Test {
public:
  FastestBakesDetuneTest() : Test("functional.samples.tuned-at-load.fastest", Category::Functional) {}
  void run() override {
    const TunedOrgan organ("mp-tuned-fastest");
    mp::MasterpieceProcessor probe;
    KeepFile global(probe.globalSettingsFile());
    KeepFile organSettings(probe.settingsFileFor(organ.odf));
    global.file.getParentDirectory().createDirectory();
    // The organ's settings, as the player leaves them: a strong detune, at
    // each realism in turn.
    const auto settle = [&](int realism) {
      mp::MasterpieceProcessor p;
      p.licenceAsker = [](const std::string&, const std::string&) { return true; };
      p.prepareToPlay(kRate, kBlock);
      p.overrideCacheMode(mp::SampleLibrary::CacheMode::Off);
      MP_CHECK(p.loadOrgan(organ.odf, 0, false).ok, "the organ loads");
      p.setPipeDetuneCents(20.0f);
      p.setWindRealism(realism);
      MP_CHECK(p.saveSettings(), "its settings are kept");
      p.releaseResources();
    };
    size_t count = 0;
    settle(mp::MasterpieceProcessor::kFastRealism);
    const auto fast = play(organ.odf, true, count);
    settle(mp::MasterpieceProcessor::kFastestRealism);
    const auto fastest = play(organ.odf, true, count);
    MP_CHECK(count == 3, "every sample is retuned at Fastest (" + std::to_string(count) + ")");
    const size_t from = 24000, to = fast.size() - 1000;
    const double hzFast = pitchOf(fast, from, to), hzFastest = pitchOf(fastest, from, to);
    const double want = 440.0 * std::pow(2.0, (61 - 69) / 12.0);
    std::printf("        key 61 detuned: %.4f Hz at Fast, %.4f Hz at Fastest, %.4f Hz in tune\n", hzFast, hzFastest,
                want);
    MP_CHECK(std::fabs(hzFast - hzFastest) < 0.02, "Fastest keeps the pipe's detune, baked at load");
    MP_CHECK(std::fabs(hzFast - want) > 0.02, "the detune moves the note");
  }
};
static FastestBakesDetuneTest g_fastestBakesDetune;

// A 16-bit organ retuned at load takes the memory it takes as recorded: two
// bytes a sample.
class TunedAtLoadMemoryTest final : public mp::test::Test {
public:
  TunedAtLoadMemoryTest() : Test("functional.samples.tuned-at-load.memory", Category::Functional) {}
  void run() override {
    const TunedOrgan organ("mp-tuned-at-load-16", 16);
    mp::MasterpieceProcessor probe;
    KeepFile global(probe.globalSettingsFile());
    KeepFile organSettings(probe.settingsFileFor(organ.odf));
    global.file.getParentDirectory().createDirectory();
    size_t plainCount = 0, tunedCount = 0;
    int64_t plainBytes = 0, tunedBytes = 0;
    play(organ.odf, false, plainCount, &plainBytes);
    play(organ.odf, true, tunedCount, &tunedBytes);
    std::printf("        16-bit: %lld bytes as recorded, %lld retuned\n", static_cast<long long>(plainBytes),
                static_cast<long long>(tunedBytes));
    MP_CHECK(tunedCount == 3, "every sample is retuned");
    MP_CHECK(plainBytes > 0 && tunedBytes < plainBytes * 11 / 10,
             "the retuned samples take two bytes a sample, as recorded");
    organ.root.deleteRecursively();
  }
};
static TunedAtLoadMemoryTest g_tunedAtLoadMemory;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
