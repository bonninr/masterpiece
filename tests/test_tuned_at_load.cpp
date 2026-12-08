// Samples retuned at load (BakeResampler.h): resampled once to the pitch the
// pipe plays at, and then played with no interpolation.
#include "MpTest.h"

#include "../src/mp_audio/BakeResampler.h"

#include <cmath>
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
  explicit TunedOrgan(const juce::String& name) {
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
      // A whole number of periods, so the loop is seamless in the file.
      const int period = static_cast<int>(std::lround(kRate / hz * 100.0));
      meta.set("Loop0End", juce::String(4000 + period * 3));
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), kRate, 1, 24, meta, 0));
      juce::AudioBuffer<float> tone(1, 48000);
      const double exact = kRate / (period / 100.0);
      for (int i = 0; i < 48000; ++i)
        tone.setSample(0, i, 0.4f * static_cast<float>(std::sin(2.0 * kPi * exact * i / kRate)));
      w->writeFromAudioSampleBuffer(tone, 0, 48000);
      const juce::String id(101 + k), pipe(3000 + k), layer(4000 + k), attack(5000 + k);
      samples << "<Sample><SampleID>" << id << "</SampleID><InstallationPackageID>1</InstallationPackageID>"
              << "<SampleFilename>" << file << "</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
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

// Key 61 held for three seconds, the left channel; and how many samples the
// load retuned.
std::vector<float> play(const juce::File& odf, bool tuned, size_t& retuned) {
  mp::MasterpieceProcessor proc;
  proc.licenceAsker = [](const std::string&, const std::string&) { return true; };
  proc.prepareToPlay(kRate, kBlock);
  proc.setTuneAtLoad(tuned);
  proc.overrideCacheMode(mp::SampleLibrary::CacheMode::Off);
  MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
  retuned = proc.retunedSamples();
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

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
