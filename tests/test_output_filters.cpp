// An output's EQ and crossover, and a pipe's own shelves (#1188), measured
// from their spectra. The organ is synthetic: one rank whose sample is 36
// sines spread on a log scale from 25 Hz to 16 kHz, each a whole number of
// cycles over the loop. The same note is rendered with and without the
// filter, and the difference of the two spectra, at each sine, is the
// filter's response; it is compared with the response worked out from the
// filter's own formula. With every filter off, or flat, the output is the
// organ's to the last bit: nothing is filtered.
//
// With MP_SPECTRUM_DIR set, each case's two renders are written there as WAV
// files and the measured response as a CSV, for plotting.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/VoicingEq.h"
#include "../src/mp_audio/RankEq.h"
#if __has_include("../src/mp_audio/OutputFilters.h")
#include "../src/mp_audio/OutputFilters.h"
#define MP_OUTPUT_FILTERS 1
#endif

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace {

using mp::test::Category;

constexpr double kPi = 3.14159265358979323846;
constexpr double kRate = 48000.0;
constexpr int kBlock = 256;
constexpr int kLoopStart = 1000, kLoopEnd = 47000;
constexpr int kTones = 36;
constexpr int kFft = 32768;
constexpr int kBlocks = 200;          // 51200 frames
constexpr int kSteadyFrom = 16384;    // the attack is over
constexpr mp::Id kPipe36 = 3000, kPipe37 = 3001;

// The sines' frequencies: whole cycles over the loop, nearest to a log
// spacing from 25 Hz to 16 kHz.
std::vector<double> toneHz() {
  const double step = kRate / (kLoopEnd - kLoopStart);
  std::vector<double> out;
  for (int j = 0; j < kTones; ++j) {
    const double want = 25.0 * std::pow(16000.0 / 25.0, static_cast<double>(j) / (kTones - 1));
    const double hz = std::max(1.0, std::round(want / step)) * step;
    if (out.empty() || hz > out.back()) out.push_back(hz);
  }
  return out;
}

// `ranks` ranks of `keys` pipes from key 36, rank r on stop 901 + r, every
// pipe the same sample, recorded at key 36: that key plays it at a ratio of
// 1, so each sine stays on its frequency.
// Rank r's pipe at key 36 + k is pipe 3000 + 1000 r + k.
struct BroadbandOrgan {
  juce::File odf, root;
  explicit BroadbandOrgan(const juce::String& name, int ranks = 1, int keys = 2) {
    root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
    root.deleteRecursively();
    const auto defs = root.getChildFile("OrganDefinitions");
    const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    defs.createDirectory();
    pkg.createDirectory();
    {
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile("broadband.wav").createOutputStream());
      juce::StringPairArray meta;
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", juce::String(kLoopStart));
      meta.set("Loop0End", juce::String(kLoopEnd));
      // Recorded at key 36, so that key plays it at a ratio of 1. Left out,
      // the file says 60, and key 36 would play it two octaves down.
      meta.set("MidiUnityNote", "36");
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), kRate, 1, 24, meta, 0));
      juce::AudioBuffer<float> wave(1, 48000);
      std::mt19937 rng(1188);
      std::uniform_real_distribution<double> phase(0.0, 2.0 * kPi);
      std::vector<double> phases;
      const auto hz = toneHz();
      for (size_t t = 0; t < hz.size(); ++t) phases.push_back(phase(rng));
      for (int i = 0; i < 48000; ++i) {
        double v = 0.0;
        for (size_t t = 0; t < hz.size(); ++t) v += 0.02 * std::sin(2.0 * kPi * hz[t] * i / kRate + phases[t]);
        wave.setSample(0, i, static_cast<float>(v));
      }
      w->writeFromAudioSampleBuffer(wave, 0, 48000);
    }
    juce::String pipes, layers, attacks, rankRows, stops, stopRanks, switches;
    for (int r = 0; r < ranks; ++r) {
      const juce::String rank(201 + r), stop(901 + r), sw(1101 + r);
      rankRows << "<Rank><RankID>" << rank << "</RankID><Name>R" << rank << "</Name></Rank>";
      stops << "<Stop><StopID>" << stop << "</StopID><Name>S" << stop << "</Name><DivisionID>801</DivisionID>"
            << "<ControllingSwitchID>" << sw << "</ControllingSwitchID></Stop>";
      switches << "<Switch><SwitchID>" << sw << "</SwitchID><Name>W" << sw << "</Name><Latching>Y</Latching></Switch>";
      stopRanks << "<StopRank><StopID>" << stop << "</StopID><RankID>" << rank
                << "</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
                << "<NumberOfMappedDivisionInputNodes>" << keys << "</NumberOfMappedDivisionInputNodes></StopRank>";
      for (int k = 0; k < keys; ++k) {
        const juce::String key(36 + k), pipe(3000 + 1000 * r + k), layer(100000 + 1000 * r + k),
            attack(200000 + 1000 * r + k);
        pipes << "<Pipe_SoundEngine01><PipeID>" << pipe << "</PipeID><RankID>" << rank
              << "</RankID><NormalMIDINoteNumber>" << key << "</NormalMIDINoteNumber></Pipe_SoundEngine01>";
        layers << "<Pipe_SoundEngine01_Layer><LayerID>" << layer << "</LayerID><PipeID>" << pipe
               << "</PipeID></Pipe_SoundEngine01_Layer>";
        attacks << "<Pipe_SoundEngine01_AttackSample><UniqueID>" << attack << "</UniqueID><LayerID>" << layer
                << "</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>";
      }
    }
    odf = defs.getChildFile("broadband.Organ_Hauptwerk_xml");
    odf.replaceWithText(
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Broadband</Identification_Name>"
        "<Identification_UniqueOrganID>1188</Identification_UniqueOrganID></_General></ObjectList>"
        "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
        "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
        "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
        "<SampleFilename>broadband.wav</SampleFilename></Sample></ObjectList>"
        "<ObjectList ObjectType=\"Rank\">" +
        rankRows + "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01\">" + pipes + "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">" + layers +
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">" + attacks +
        "</ObjectList><ObjectList ObjectType=\"Keyboard\">"
        "<Keyboard><KeyboardID>701</KeyboardID><Name>I</Name><DefaultInputOutputKeyboardAsgnCode>1</DefaultInputOutputKeyboardAsgnCode>"
        "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>"
        "</ObjectList><ObjectList ObjectType=\"Division\"><Division><DivisionID>801</DivisionID><Name>G</Name></Division></ObjectList>"
        "<ObjectList ObjectType=\"KeyAction\">"
        "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>801</DestDivisionID>"
        "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>"
        "</ObjectList><ObjectList ObjectType=\"Stop\">" +
        stops + "</ObjectList><ObjectList ObjectType=\"StopRank\">" + stopRanks +
        "</ObjectList><ObjectList ObjectType=\"Switch\">" + switches + "</ObjectList></Hauptwerk>");
  }
};

// A file put back as it was when the test is over.
struct Keep {
  juce::File file;
  bool existed = false;
  juce::String content;
  explicit Keep(juce::File f) : file(std::move(f)) {
    existed = file.existsAsFile();
    if (existed) content = file.loadFileAsString();
  }
  ~Keep() {
    if (existed)
      file.replaceWithText(content);
    else
      file.deleteFile();
  }
};

using Channels = std::vector<std::vector<float>>;
using SetUp = std::function<void(mp::MasterpieceProcessor&)>;

// Key 36 held through `outputs` channels, the mixer and voicing as `setUp`
// makes them; `midway`, when given, runs before block kBlocks / 4.
Channels render(const juce::File& odf, int outputs, const SetUp& setUp, const SetUp& midway = {}, int key = 36) {
  mp::MasterpieceProcessor proc;
  juce::AudioProcessor::BusesLayout layout;
  layout.outputBuses.add(outputs == 2 ? juce::AudioChannelSet::stereo()
                                      : juce::AudioChannelSet::discreteChannels(outputs));
  MP_CHECK(proc.setBusesLayout(layout), "the processor takes " + std::to_string(outputs) + " outputs");
  proc.prepareToPlay(kRate, kBlock);
  MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
  setUp(proc);
  proc.setStopEngaged(901, true);
  juce::AudioBuffer<float> buffer(outputs, kBlock);
  juce::MidiBuffer on, none;
  on.addEvent(juce::MidiMessage::noteOn(1, key, 0.8f), 0);
  Channels out(static_cast<size_t>(outputs));
  for (int block = 0; block < kBlocks; ++block) {
    if (midway && block == kBlocks / 4) midway(proc);
    buffer.clear();
    proc.processBlock(buffer, block == 0 ? on : none);
    for (int ch = 0; ch < outputs; ++ch)
      out[static_cast<size_t>(ch)].insert(out[static_cast<size_t>(ch)].end(), buffer.getReadPointer(ch),
                                          buffer.getReadPointer(ch) + kBlock);
  }
  proc.releaseResources();
  return out;
}

// The magnitude spectrum of kFft frames from `from`, Hann-windowed.
std::vector<double> spectrum(const std::vector<float>& x, size_t from) {
  std::vector<std::complex<double>> a(kFft);
  for (int i = 0; i < kFft; ++i) {
    const double w = 0.5 - 0.5 * std::cos(2.0 * kPi * i / kFft);
    a[static_cast<size_t>(i)] = x[from + static_cast<size_t>(i)] * w;
  }
  for (size_t i = 1, j = 0; i < a.size(); ++i) {
    size_t bit = a.size() >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) std::swap(a[i], a[j]);
  }
  for (size_t len = 2; len <= a.size(); len <<= 1) {
    const std::complex<double> wl = std::polar(1.0, -2.0 * kPi / static_cast<double>(len));
    for (size_t i = 0; i < a.size(); i += len) {
      std::complex<double> w = 1.0;
      for (size_t k = 0; k < len / 2; ++k) {
        const auto u = a[i + k], v = a[i + k + len / 2] * w;
        a[i + k] = u + v;
        a[i + k + len / 2] = u - v;
        w *= wl;
      }
    }
  }
  std::vector<double> mag(kFft / 2);
  for (size_t k = 0; k < mag.size(); ++k) mag[k] = std::abs(a[k]);
  return mag;
}

struct Point {
  double hz, measuredDb, expectedDb;
};

// At each sine: the level of `test` against `ref`, in dB, from the peak bin
// of each and its neighbours, against `expected` at that frequency. A sine
// the reference carries more than 40 dB under its loudest is left out: there
// the window's leakage from a louder neighbour is a fair part of what is
// measured, and the reading says more about the window than the filter.
std::vector<Point> response(const std::vector<float>& ref, const std::vector<float>& test,
                            const std::function<double(double)>& expected) {
  const auto r = spectrum(ref, kSteadyFrom), t = spectrum(test, kSteadyFrom);
  const double binHz = kRate / kFft;
  std::vector<std::pair<double, std::pair<double, double>>> energy;  // hz -> {ref, test}
  double loudest = 0.0;
  for (double hz : toneHz()) {
    const auto k = static_cast<size_t>(std::lround(hz / binHz));
    if (k < 2 || k + 2 >= r.size()) continue;
    double er = 0.0, et = 0.0;
    for (size_t j = k - 2; j <= k + 2; ++j) {
      er += r[j] * r[j];
      et += t[j] * t[j];
    }
    energy.push_back({hz, {er, et}});
    loudest = std::max(loudest, er);
  }
  std::vector<Point> out;
  for (const auto& [hz, e] : energy) {
    if (e.first <= loudest * 1.0e-4) continue;
    out.push_back({hz, 10.0 * std::log10(std::max(e.second, 1e-30) / e.first), expected(hz)});
  }
  return out;
}

// Written for plotting when MP_SPECTRUM_DIR is set.
void keepForPlot(const std::string& name, const std::vector<float>& ref, const std::vector<float>& test,
                 const std::vector<Point>& points) {
  const char* dir = std::getenv("MP_SPECTRUM_DIR");
  if (dir == nullptr || *dir == 0) return;
  const juce::File folder(juce::String::fromUTF8(dir));
  folder.createDirectory();
  const auto wav = [&](const std::string& file, const std::vector<float>& x) {
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::FileOutputStream> os(folder.getChildFile(file).createOutputStream());
    if (os == nullptr) return;
    os->setPosition(0);
    os->truncate();
    std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), kRate, 1, 32, {}, 0));
    juce::AudioBuffer<float> b(1, static_cast<int>(x.size()));
    b.copyFrom(0, 0, x.data(), static_cast<int>(x.size()));
    w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
  };
  wav(name + "-ref.wav", ref);
  wav(name + "-test.wav", test);
  juce::String csv = "hz,measured_db,expected_db\n";
  for (const auto& p : points)
    csv << juce::String(p.hz, 2) << "," << juce::String(p.measuredDb, 3) << "," << juce::String(p.expectedDb, 3) << "\n";
  folder.getChildFile(name + ".csv").replaceWithText(csv);
}

// Every sine within `tolerance` dB of the formula where the formula is above
// `floorDb`; below it, at least as far down as `floorDb` + 6.
void checkResponse(const std::string& what, const std::vector<Point>& points, double tolerance,
                   double floorDb = -40.0, size_t atLeast = 30) {
  MP_CHECK(points.size() >= atLeast, what + ": enough sines measured, " + std::to_string(points.size()));
  double worst = 0.0;
  std::string at;
  for (const auto& p : points) {
    if (p.expectedDb < floorDb) {
      MP_CHECK(p.measuredDb < floorDb + 6.0, what + ": at " + std::to_string(p.hz) + " Hz, " +
                                                 std::to_string(p.measuredDb) + " dB, expected under " +
                                                 std::to_string(floorDb + 6.0));
      continue;
    }
    const double err = std::fabs(p.measuredDb - p.expectedDb);
    if (err > worst) {
      worst = err;
      at = std::to_string(p.hz) + " Hz: measured " + std::to_string(p.measuredDb) + " dB, expected " +
           std::to_string(p.expectedDb);
    }
  }
  MP_CHECK(worst <= tolerance, what + ": the spectrum follows the formula within " + std::to_string(tolerance) +
                                   " dB; worst at " + at);
}

// The cookbook's shelf with a slope of 1, worked out here on its own, at `hz`.
double shelfDb(bool high, double cornerHz, double db, double hz) {
  if (db == 0.0) return 0.0;
  const double A = std::pow(10.0, db / 40.0);
  const double w0 = 2.0 * kPi * cornerHz / kRate;
  const double cw = std::cos(w0), k = 2.0 * std::sqrt(A) * std::sin(w0) / 2.0 * std::sqrt(2.0);
  double b0, b1, b2, a0, a1, a2;
  if (high) {
    b0 = A * ((A + 1) + (A - 1) * cw + k);
    b1 = -2 * A * ((A - 1) + (A + 1) * cw);
    b2 = A * ((A + 1) + (A - 1) * cw - k);
    a0 = (A + 1) - (A - 1) * cw + k;
    a1 = 2 * ((A - 1) - (A + 1) * cw);
    a2 = (A + 1) - (A - 1) * cw - k;
  } else {
    b0 = A * ((A + 1) - (A - 1) * cw + k);
    b1 = 2 * A * ((A - 1) - (A + 1) * cw);
    b2 = A * ((A + 1) - (A - 1) * cw - k);
    a0 = (A + 1) + (A - 1) * cw + k;
    a1 = -2 * ((A - 1) + (A + 1) * cw);
    a2 = (A + 1) + (A - 1) * cw - k;
  }
  const std::complex<double> z = std::polar(1.0, -2.0 * kPi * hz / kRate);
  const auto h = (b0 + b1 * z + b2 * z * z) / (a0 + a1 * z + a2 * z * z);
  return 20.0 * std::log10(std::abs(h));
}

#ifdef MP_OUTPUT_FILTERS
void onePair(mp::MasterpieceProcessor& p) { p.setPairCount(1); }

// An EQ that does something everywhere: shelves at both ends, peaks and
// dips between, and some moved off their own frequency and width.
mp::VoicingEqSettings shapedEq() {
  mp::VoicingEqSettings eq;
  eq.on = true;
  eq.bandsDb = {6.0, -4.0, 3.0, -6.0, 0.0, 9.0, -3.0, 0.0, 5.0, -8.0};
  eq.hz[5] = 1500.0;
  eq.q[5] = 4.0;
  eq.hz[3] = 300.0;
  eq.q[3] = 0.7;
  eq.gainDb = -2.0;
  return eq;
}

// The EQ on an output: the spectrum follows the curve the panel draws, the
// other output is not touched, a fader moved while the note sounds is heard,
// and off, flat or never set, nothing is filtered.
class OutputEqSpectrumTest final : public mp::test::Test {
public:
  OutputEqSpectrumTest() : Test("functional.output.eq-spectrum", Category::Functional) {}
  void run() override {
    const BroadbandOrgan organ("mp-output-eq");
    mp::MasterpieceProcessor probe;
    Keep global(probe.globalSettingsFile());
    Keep organSettings(probe.settingsFileFor(organ.odf));
    global.file.getParentDirectory().createDirectory();

    const auto ref = render(organ.odf, 2, onePair);
    const auto eq = shapedEq();
    const auto shaped = render(organ.odf, 2, [&](mp::MasterpieceProcessor& p) {
      onePair(p);
      p.setBusEq(1, eq);
    });
    const auto points = response(ref[0], shaped[0], [&](double hz) { return mp::VoicingEq::responseDb(eq, hz); });
    keepForPlot("output-eq", ref[0], shaped[0], points);
    checkResponse("the output EQ", points, 0.25);
    MP_CHECK(response(ref[1], shaped[1], [&](double hz) { return mp::VoicingEq::responseDb(eq, hz); }).size() >= 30,
             "the right channel is measured too");
    checkResponse("the output EQ, right",
                  response(ref[1], shaped[1], [&](double hz) { return mp::VoicingEq::responseDb(eq, hz); }), 0.25);

    // Off, flat, or on and taken off again: the organ to the last bit.
    auto offEq = eq;
    offEq.on = false;
    const auto off = render(organ.odf, 2, [&](mp::MasterpieceProcessor& p) {
      onePair(p);
      p.setBusEq(1, offEq);
    });
    MP_CHECK(off == ref, "an EQ turned off filters nothing");
    mp::VoicingEqSettings flat;
    flat.on = true;
    const auto flatOn = render(organ.odf, 2, [&](mp::MasterpieceProcessor& p) {
      onePair(p);
      p.setBusEq(1, flat);
    });
    MP_CHECK(flatOn == ref, "an EQ on and flat filters nothing");
    const auto backOff = render(organ.odf, 2, [&](mp::MasterpieceProcessor& p) {
      onePair(p);
      p.setBusEq(1, eq);
      p.setBusEq(1, offEq);
    });
    MP_CHECK(backOff == ref, "an EQ turned on and off again filters nothing");

    // Two outputs, the rank on the first, the EQ on the second: the first
    // is as it was.
    const auto twoPairs = [](mp::MasterpieceProcessor& p) {
      p.setPairCount(2);
      p.setRankRoutes({{201, mp::BusId{1}}});
    };
    const auto refTwo = render(organ.odf, 4, twoPairs);
    const auto eqOnOther = render(organ.odf, 4, [&](mp::MasterpieceProcessor& p) {
      twoPairs(p);
      p.setBusEq(2, eq);
    });
    MP_CHECK(eqOnOther[0] == refTwo[0] && eqOnOther[1] == refTwo[1], "an EQ on output 2 leaves output 1 alone");
    const auto eqOnFirst = render(organ.odf, 4, [&](mp::MasterpieceProcessor& p) {
      twoPairs(p);
      p.setBusEq(1, eq);
    });
    checkResponse("the EQ on output 1 of two",
                  response(refTwo[0], eqOnFirst[0], [&](double hz) { return mp::VoicingEq::responseDb(eq, hz); }),
                  0.25);

    // A fader moved while the note sounds is heard at once: +9 dB at 1 kHz
    // becomes -9 dB, and the steady state after it is the new curve.
    mp::VoicingEqSettings up;
    up.on = true;
    up.bandsDb[5] = 9.0;
    auto down = up;
    down.bandsDb[5] = -9.0;
    const auto moved = render(
        organ.odf, 2,
        [&](mp::MasterpieceProcessor& p) {
          onePair(p);
          p.setBusEq(1, up);
        },
        [&](mp::MasterpieceProcessor& p) { p.setBusEq(1, down); });
    checkResponse("a fader moved while the note sounds",
                  response(ref[0], moved[0], [&](double hz) { return mp::VoicingEq::responseDb(down, hz); }), 0.25);

    // Kept with the outputs, the machine's, and read back.
    mp::MasterpieceProcessor p;
    p.setPairCount(2);
    p.setBusEq(2, eq);
    MP_CHECK(p.saveGlobalDefaults(), "the global file is written");
    const auto text = global.file.loadFileAsString();
    MP_CHECK(text.contains("buseq 2 1 -2 6 -4 3 -6 0 9 -3 0 5 -8 "), "the EQ is saved with the outputs: " + text.toStdString());
    mp::MasterpieceProcessor next;
    next.loadGlobalDefaults();
    const auto back = next.busEq(2);
    MP_CHECK(back.on && back.bandsDb == eq.bandsDb && back.gainDb == eq.gainDb && back.sameShape(eq),
             "and comes back as it was");
    MP_CHECK(!next.busEq(1).on && next.busEq(1).flat(), "output 1 has none");
    organ.root.deleteRecursively();
  }
};
static OutputEqSpectrumTest g_outputEqSpectrum;

// The crossover on an output: each filter's spectrum follows its own
// figures; outputs fed by one through its sends, with Linkwitz-Riley edges
// that meet, add back up flat in two ways and in three; at 12 dB an octave
// one band inverted, or they cancel at the crossover; the delay is the
// output to the sample, later; the inversion the output turned over; all
// off, nothing is touched. And a subwoofer made with it, as bass management
// used to be: the pair and the subwoofer add back up to the pair.
class CrossoverSpectrumTest final : public mp::test::Test {
public:
  CrossoverSpectrumTest() : Test("functional.output.crossover-spectrum", Category::Functional) {}
  void run() override {
    using F = mp::BusFilters;
    const BroadbandOrgan organ("mp-output-crossover");
    mp::MasterpieceProcessor probe;
    Keep global(probe.globalSettingsFile());
    Keep organSettings(probe.settingsFileFor(organ.odf));
    global.file.getParentDirectory().createDirectory();
    const auto filters = [](float hp, int hpType, float lp, int lpType) {
      F f;
      f.highPassHz = hp;
      f.highPassType = hpType;
      f.lowPassHz = lp;
      f.lowPassType = lpType;
      return f;
    };

    const auto ref = render(organ.odf, 2, onePair);
    struct Case {
      std::string name;
      F f;
    };
    const std::vector<Case> cases = {
        {"high-pass-80-bw12", filters(80.0f, F::Butterworth12, 0.0f, 0)},
        {"high-pass-120-lr24", filters(120.0f, F::LinkwitzRiley24, 0.0f, 0)},
        {"low-pass-2500-lr24", filters(0.0f, 0, 2500.0f, F::LinkwitzRiley24)},
        {"low-pass-300-bw24", filters(0.0f, 0, 300.0f, F::Butterworth24)},
        {"band-200-3000-lr24", filters(200.0f, F::LinkwitzRiley24, 3000.0f, F::LinkwitzRiley24)},
        {"band-500-8000-lr12", filters(500.0f, F::LinkwitzRiley12, 8000.0f, F::LinkwitzRiley12)},
    };
    for (const auto& c : cases) {
      const auto out = render(organ.odf, 2, [&](mp::MasterpieceProcessor& p) {
        onePair(p);
        p.setBusFilters(1, c.f);
      });
      const auto points = response(ref[0], out[0], [&](double hz) { return mp::OutputFilters::responseDb(c.f, hz); });
      keepForPlot(c.name, ref[0], out[0], points);
      checkResponse(c.name, points, 0.25, -40.0);
    }
    MP_CHECK(std::fabs(mp::OutputFilters::responseDb(filters(1000.0f, F::Butterworth12, 0.0f, 0), 1000.0) + 3.0103) < 0.01,
             "Butterworth: -3 dB at its frequency");
    MP_CHECK(std::fabs(mp::OutputFilters::responseDb(filters(1000.0f, F::LinkwitzRiley24, 0.0f, 0), 1000.0) + 6.0206) < 0.01,
             "Linkwitz-Riley: -6 dB at its frequency");

    // All set and then all off: the organ to the last bit.
    const auto off = render(organ.odf, 2, [&](mp::MasterpieceProcessor& p) {
      onePair(p);
      auto f = filters(80.0f, F::LinkwitzRiley24, 3000.0f, F::Butterworth12);
      f.delayMs = 5.0f;
      f.invert = true;
      p.setBusFilters(1, f);
      p.setBusFilters(1, F{});
    });
    MP_CHECK(off == ref, "a crossover set and taken off touches nothing");

    // Delay and polarity: the output to the sample.
    {
      F d;
      d.delayMs = 10.0f;
      const auto delayed = render(organ.odf, 2, [&](mp::MasterpieceProcessor& p) {
        onePair(p);
        p.setBusFilters(1, d);
      });
      const size_t shift = 480;
      bool same = true;
      for (size_t i = 0; i < ref[0].size(); ++i)
        same = same && delayed[0][i] == (i < shift ? 0.0f : ref[0][i - shift]);
      MP_CHECK(same, "10 ms of delay is the output 480 samples later, sample for sample");
      F inv;
      inv.invert = true;
      const auto inverted = render(organ.odf, 2, [&](mp::MasterpieceProcessor& p) {
        onePair(p);
        p.setBusFilters(1, inv);
      });
      bool turned = true;
      for (size_t i = 0; i < ref[0].size(); ++i) turned = turned && inverted[0][i] == -ref[0][i];
      MP_CHECK(turned, "inverted, the output is turned over, sample for sample");
    }

    // A speaker of several ways: output 1 carries the rank and sends it to
    // outputs 2 and 3; each output its band; the bands added together.
    const auto ways = [&](const std::vector<F>& bands) {
      const int n = static_cast<int>(bands.size());
      return render(organ.odf, 2 * n, [&, n](mp::MasterpieceProcessor& p) {
        p.setPairCount(n);
        p.setRankRoutes({{201, mp::BusId{1}}});
        std::vector<int> to;
        for (int k = 2; k <= n; ++k) to.push_back(k);
        if (!to.empty()) p.setOutputSends(1, to);
        for (int k = 0; k < n; ++k) p.setBusFilters(k + 1, bands[static_cast<size_t>(k)]);
      });
    };
    const auto summed = [](const Channels& out) {
      std::vector<float> sum(out[0].size(), 0.0f);
      for (size_t ch = 0; ch < out.size(); ch += 2)
        for (size_t i = 0; i < sum.size(); ++i) sum[i] += out[ch][i];
      return sum;
    };
    const auto refOne = ways({F{}});
    const auto two = ways({filters(0.0f, 0, 1000.0f, F::LinkwitzRiley24), filters(1000.0f, F::LinkwitzRiley24, 0.0f, 0)});
    const auto twoPoints = response(refOne[0], summed(two), [](double) { return 0.0; });
    keepForPlot("sum-two-way-lr24", refOne[0], summed(two), twoPoints);
    checkResponse("two ways, Linkwitz-Riley 24 at 1 kHz, added", twoPoints, 0.1);
    checkResponse("the low way alone",
                  response(refOne[0], two[0], [&](double hz) {
                    return mp::OutputFilters::responseDb(filters(0.0f, 0, 1000.0f, F::LinkwitzRiley24), hz);
                  }),
                  0.25, -40.0);

    const auto three = ways({filters(0.0f, 0, 200.0f, F::LinkwitzRiley24),
                             filters(200.0f, F::LinkwitzRiley24, 3000.0f, F::LinkwitzRiley24),
                             filters(3000.0f, F::LinkwitzRiley24, 0.0f, 0)});
    const auto threePoints = response(refOne[0], summed(three), [](double) { return 0.0; });
    keepForPlot("sum-three-way-lr24", refOne[0], summed(three), threePoints);
    checkResponse("three ways, Linkwitz-Riley 24 at 200 Hz and 3 kHz, added", threePoints, 0.15);

    auto upper12 = filters(1000.0f, F::LinkwitzRiley12, 0.0f, 0);
    upper12.invert = true;
    const auto twelve = ways({filters(0.0f, 0, 1000.0f, F::LinkwitzRiley12), upper12});
    const auto twelvePoints = response(refOne[0], summed(twelve), [](double) { return 0.0; });
    keepForPlot("sum-two-way-lr12-inverted", refOne[0], summed(twelve), twelvePoints);
    checkResponse("two ways, Linkwitz-Riley 12 at 1 kHz, the upper inverted, added", twelvePoints, 0.1);
    upper12.invert = false;
    const auto notch = ways({filters(0.0f, 0, 1000.0f, F::LinkwitzRiley12), upper12});
    double deepest = 0.0, at = 0.0;
    for (const auto& pt : response(refOne[0], summed(notch), [](double) { return 0.0; }))
      if (pt.measuredDb < deepest) {
        deepest = pt.measuredDb;
        at = pt.hz;
      }
    MP_CHECK(deepest < -20.0 && at > 800.0 && at < 1250.0,
             "and not inverted, they cancel at the crossover: " + std::to_string(deepest) + " dB at " +
                 std::to_string(at) + " Hz");

    // A subwoofer: output 1 the stereo pair on channels 1-2, high-passed at
    // 80 Hz; output 2 mono on channel 3, fed by output 1 at +6 dB (a mono
    // output takes half of each side), low-passed at 80 Hz. In the room the
    // two speakers and the subwoofer add up to what the pair carried alone.
    {
      const auto plain = render(organ.odf, 3, [&](mp::MasterpieceProcessor& p) {
        p.setPairCount(1);
        p.setRankRoutes({{201, mp::BusId{1}}});
      });
      const auto withSub = render(organ.odf, 3, [&](mp::MasterpieceProcessor& p) {
        p.setPairCount(2);
        p.setPairLayout(2, true, {2});
        p.setRankRoutes({{201, mp::BusId{1}}});
        p.setOutputSends(1, {2});
        p.setOutputSendLevel(1, 2, 6.0f);
        p.setBusFilters(1, filters(80.0f, F::LinkwitzRiley24, 0.0f, 0));
        p.setBusFilters(2, filters(0.0f, 0, 80.0f, F::LinkwitzRiley24));
      });
      std::vector<float> room(plain[0].size()), alone(plain[0].size());
      for (size_t i = 0; i < room.size(); ++i) {
        room[i] = withSub[0][i] + withSub[1][i] + withSub[2][i];
        alone[i] = plain[0][i] + plain[1][i];
      }
      const auto points = response(alone, room, [](double) { return 0.0; });
      keepForPlot("subwoofer-80-lr24", alone, room, points);
      // The send at +6.0 dB is 1.995, not 2: 0.02 dB under, everywhere.
      checkResponse("a subwoofer at 80 Hz: the pair and the subwoofer added", points, 0.1);
      checkResponse("the subwoofer's channel",
                    response(alone, withSub[2], [&](double hz) {
                      return mp::OutputFilters::responseDb(filters(0.0f, 0, 80.0f, F::LinkwitzRiley24), hz);
                    }),
                    0.25, -40.0, 8);
    }

    // Kept with the outputs, the machine's, and read back; values out of
    // range brought in.
    mp::MasterpieceProcessor p;
    p.setPairCount(2);
    auto kept = filters(200.0f, F::LinkwitzRiley24, 3000.0f, F::Butterworth12);
    kept.delayMs = 1.25f;
    kept.invert = true;
    p.setBusFilters(2, kept);
    p.setBusFilters(1, filters(5.0f, 9, 50000.0f, F::Butterworth24));
    MP_CHECK(p.busFilters(1).highPassHz == 0.0f && p.busFilters(1).lowPassHz == 20000.0f &&
                 p.busFilters(1).highPassType == F::LinkwitzRiley24,
             "under 20 Hz is off, over 20 kHz is 20 kHz, an unknown type is Linkwitz-Riley 24");
    MP_CHECK(p.saveGlobalDefaults(), "the global file is written");
    const auto text = global.file.loadFileAsString();
    MP_CHECK(text.contains("busfilt 2 200.0 3 3000.0 0 1.25 1") && text.contains("busfilt 1 0.0 3 20000.0 1 0.00 0"),
             "the crossovers are saved with the outputs: " + text.toStdString());
    mp::MasterpieceProcessor next;
    next.loadGlobalDefaults();
    MP_CHECK(next.busFilters(2) == kept, "and come back as they were");
    organ.root.deleteRecursively();
  }
};
static CrossoverSpectrumTest g_crossoverSpectrum;

// A pipe's own bass and treble shelves (#1188): heard on that pipe, by the
// cookbook's shelves at 200 Hz and 3 kHz, the same as a rank's; a pipe
// without them, beside one with them, is not filtered at all.
class PipeShelvesSpectrumTest final : public mp::test::Test {
public:
  PipeShelvesSpectrumTest() : Test("functional.voicing.pipe-shelves-spectrum", Category::Functional) {}
  void run() override {
    const BroadbandOrgan organ("mp-pipe-shelves");
    mp::MasterpieceProcessor probe;
    Keep global(probe.globalSettingsFile());
    Keep organSettings(probe.settingsFileFor(organ.odf));
    global.file.getParentDirectory().createDirectory();

    const auto ref = render(organ.odf, 2, [](mp::MasterpieceProcessor&) {});
    const auto shelves = [](float bass, float bright) {
      mp::PipeVoicing pv;
      pv.bassDb = bass;
      pv.brightnessDb = bright;
      return pv;
    };
    const auto pipeShelved = render(organ.odf, 2, [&](mp::MasterpieceProcessor& p) {
      p.voicing().live().setPipe(kPipe36, shelves(9.0f, -9.0f));
      p.voicingChanged();
    });
    const auto expected = [](double hz) {
      return shelfDb(false, 200.0, 9.0, hz) + shelfDb(true, 3000.0, -9.0, hz);
    };
    const auto points = response(ref[0], pipeShelved[0], expected);
    keepForPlot("pipe-shelves", ref[0], pipeShelved[0], points);
    checkResponse("a pipe's own shelves", points, 0.25);

    // The same shelves on the rank: the same spectrum.
    const auto rankShelved = render(organ.odf, 2, [&](mp::MasterpieceProcessor& p) {
      p.voicing().live().setRank(201, shelves(9.0f, -9.0f));
      p.applyVoicingEq();
    });
    const auto rankPoints = response(ref[0], rankShelved[0], expected);
    checkResponse("the rank's shelves", rankPoints, 0.25);
    double worst = 0.0;
    for (size_t i = 0; i < points.size() && i < rankPoints.size(); ++i)
      worst = std::max(worst, std::fabs(points[i].measuredDb - rankPoints[i].measuredDb));
    MP_CHECK(worst < 0.1, "a pipe's shelves sound as its rank's: " + std::to_string(worst) + " dB apart at most");

    // Key 37's pipe has shelves; key 36's has none and plays as recorded.
    const auto other = render(organ.odf, 2, [&](mp::MasterpieceProcessor& p) {
      p.voicing().live().setPipe(kPipe37, shelves(9.0f, -9.0f));
      p.voicingChanged();
    });
    MP_CHECK(other == ref, "a pipe without shelves is not filtered");
    // A level of its own and no shelves: only the level.
    mp::PipeVoicing level;
    level.gainDb = -6.0f;
    const auto quieter = render(organ.odf, 2, [&](mp::MasterpieceProcessor& p) {
      p.voicing().live().setPipe(kPipe36, level);
      p.voicingChanged();
    });
    checkResponse("a pipe's level with no shelves", response(ref[0], quieter[0], [](double) { return -6.0; }), 0.05);
    organ.root.deleteRecursively();
  }
};
static PipeShelvesSpectrumTest g_pipeShelvesSpectrum;

#endif  // MP_OUTPUT_FILTERS

// What the filters cost (#1188): eight ranks, a chord of twenty keys on each,
// 160 pipes sounding, rendered for ten seconds of audio, the best of three.
// Plain is the organ with nothing set; it builds against the code before the
// filters too, to compare the two. Off is every filter set and then turned
// off or to 0 dB, and must cost what plain does; then each filter on.
class OutputFiltersPerfTest final : public mp::test::Test {
public:
  OutputFiltersPerfTest() : Test("perf.output.filters", Category::Perf) {}
  void run() override {
    const BroadbandOrgan organ("mp-output-filters-perf", 8, 61);
    mp::MasterpieceProcessor probe;
    Keep global(probe.globalSettingsFile());
    Keep organSettings(probe.settingsFileFor(organ.odf));
    global.file.getParentDirectory().createDirectory();
    const double plain = best(organ, [](mp::MasterpieceProcessor& p) { p.setPairCount(1); });
    report("plain", plain, plain);
#ifdef MP_OUTPUT_FILTERS
    const auto eq = shapedEq();
    const double off = best(organ, [&](mp::MasterpieceProcessor& p) {
      p.setPairCount(1);
      auto o = eq;
      o.on = false;
      p.setBusEq(1, o);
      mp::BusFilters crossover;
      crossover.highPassHz = 80.0f;
      crossover.delayMs = 2.0f;
      p.setBusFilters(1, crossover);
      p.setBusFilters(1, mp::BusFilters{});
      mp::PipeVoicing level;  // a voicing, but no shelves
      level.gainDb = -1.0f;
      for (int r = 0; r < 8; ++r)
        for (int k = 0; k < 61; ++k) p.voicing().live().setPipe(static_cast<mp::Id>(3000 + 1000 * r + k), level);
    });
    report("filters off", off, plain);
    const double eqOn = best(organ, [&](mp::MasterpieceProcessor& p) {
      p.setPairCount(1);
      p.setBusEq(1, eq);
    });
    report("output EQ on", eqOn, plain);
    const double crossoverOn = best(organ, [&](mp::MasterpieceProcessor& p) {
      p.setPairCount(1);
      mp::BusFilters band;
      band.highPassHz = 200.0f;
      band.lowPassHz = 3000.0f;
      band.delayMs = 2.0f;
      p.setBusFilters(1, band);
    });
    report("crossover band on", crossoverOn, plain);
    const double shelvesOn = best(organ, [&](mp::MasterpieceProcessor& p) {
      p.setPairCount(1);
      mp::PipeVoicing pv;
      pv.bassDb = 4.0f;
      pv.brightnessDb = -4.0f;
      for (int r = 0; r < 8; ++r)
        for (int k = 0; k < 61; ++k) p.voicing().live().setPipe(static_cast<mp::Id>(3000 + 1000 * r + k), pv);
    });
    report("every pipe shelved", shelvesOn, plain);
#ifdef NDEBUG
    // Runs of the same build on a shared machine differ by about 10 %: the
    // floor catches an output filtered while it is off, not the noise.
    MP_CHECK(off < plain * 1.25, "filters off cost what nothing set does");
#endif
#endif
    organ.root.deleteRecursively();
  }

public:  // the EQ bands' test (#1439) times with them too
  static constexpr int kPerfBlocks = 1875;  // 10 s at 48 kHz in 256-frame blocks

  // Seconds of CPU per second of audio, the best of three.
  static double best(const BroadbandOrgan& organ, const SetUp& setUp) {
    double bestLoad = 1.0e9;
    for (int round = 0; round < 3; ++round) {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(kRate, kBlock);
      MP_CHECK(proc.loadOrgan(organ.odf, 0, false).ok, "the organ loads");
      setUp(proc);
      for (int r = 0; r < 8; ++r) proc.setStopEngaged(static_cast<mp::Id>(901 + r), true);
      juce::AudioBuffer<float> buffer(2, kBlock);
      juce::MidiBuffer chord, none;
      for (int k = 0; k < 20; ++k) chord.addEvent(juce::MidiMessage::noteOn(1, 40 + k, 0.8f), 0);
      buffer.clear();
      proc.processBlock(buffer, chord);
      for (int b = 0; b < 50; ++b) proc.processBlock(buffer, none);  // past the attacks
      const auto t0 = std::clock();
      for (int b = 0; b < kPerfBlocks; ++b) {
        buffer.clear();
        proc.processBlock(buffer, none);
      }
      const double cpu = static_cast<double>(std::clock() - t0) / CLOCKS_PER_SEC;
      bestLoad = std::min(bestLoad, cpu / (kPerfBlocks * kBlock / kRate));
      proc.releaseResources();
    }
    return bestLoad;
  }
  static void report(const char* what, double load, double plain) {
    std::printf("        %-20s %6.2f%% of one core  (%+.1f%% against plain)\n", what, load * 100.0,
                (load / plain - 1.0) * 100.0);
  }
};
static OutputFiltersPerfTest g_outputFiltersPerf;

#ifdef MP_OUTPUT_FILTERS
// 32 bands of the organ EQ (#1439): the render on one core within the time of
// today's ten.
class EqBandsPerfTest final : public mp::test::Test {
public:
  EqBandsPerfTest() : Test("perf.eq.32-bands", Category::Perf) {}
  void run() override {
    const BroadbandOrgan organ("mp-eq-bands-perf", 8, 61);
    mp::MasterpieceProcessor probe;
    Keep global(probe.globalSettingsFile());
    Keep organSettings(probe.settingsFileFor(organ.odf));
    global.file.getParentDirectory().createDirectory();
    auto ten = shapedEq();
    for (auto& b : ten.bandsDb)
      if (b == 0.0) b = 1.0;  // every one of the ten heard
    const double plain = OutputFiltersPerfTest::best(organ, [](mp::MasterpieceProcessor&) {});
    const double tenOn = OutputFiltersPerfTest::best(organ, [&](mp::MasterpieceProcessor& p) { p.setVoicingEq(ten); });
    mp::VoicingEqSettings many;
    many.on = true;
    many.gainDb = -2.0;
    while (many.addBand()) {
    }
    for (int b = 0; b < mp::VoicingEqSettings::kMaxBands; ++b) {
      const auto i = static_cast<size_t>(b);
      many.hz[i] = 25.0 * std::pow(700.0, b / 31.0);
      many.bandsDb[i] = b % 2 == 0 ? 3.0 : -3.0;
      many.q[i] = 4.0;
    }
    many.type[0] = mp::EqBandType::HighPass;
    many.type[31] = mp::EqBandType::LowPass;
    many.type[15] = mp::EqBandType::Notch;
    const double manyOn = OutputFiltersPerfTest::best(organ, [&](mp::MasterpieceProcessor& p) { p.setVoicingEq(many); });
    OutputFiltersPerfTest::report("no EQ", plain, plain);
    OutputFiltersPerfTest::report("10 bands", tenOn, plain);
    OutputFiltersPerfTest::report("32 bands", manyOn, plain);
    // The same 32 bands with 28 of them at 0 dB: those are passed over.
    mp::VoicingEqSettings mostlyFlat = many;
    for (size_t b = 0; b < mostlyFlat.bandsDb.size(); ++b)
      if (b % 8 != 3) mostlyFlat.bandsDb[b] = 0.0;
    mostlyFlat.type[0] = mp::EqBandType::Peak;
    mostlyFlat.type[31] = mp::EqBandType::Peak;
    mostlyFlat.type[15] = mp::EqBandType::Peak;
    const double flatOn = OutputFiltersPerfTest::best(organ, [&](mp::MasterpieceProcessor& p) { p.setVoicingEq(mostlyFlat); });
    OutputFiltersPerfTest::report("32 bands, 28 at 0 dB", flatOn, plain);
#ifdef NDEBUG
    // The noise of a shared machine is about 10 %.
    MP_CHECK(manyOn < tenOn * 1.25, "32 bands render within the time of ten");
#endif
    organ.root.deleteRecursively();
  }
};
static EqBandsPerfTest g_eqBandsPerf;
#endif  // MP_OUTPUT_FILTERS

// A pipe's own parametric EQ (#1453): only that pipe sounds otherwise, an EQ
// taken away leaves the render as it was, and the bands come back after a
// save and a reload.
class PipeEqTest final : public mp::test::Test {
public:
  PipeEqTest() : Test("functional.voicing.pipe-eq", Category::Functional) {}
  void run() override {
    const BroadbandOrgan organ("mp-pipe-eq", 1, 2);
    mp::MasterpieceProcessor probe;
    Keep global(probe.globalSettingsFile());
    Keep organSettings(probe.settingsFileFor(organ.odf));
    global.file.getParentDirectory().createDirectory();
    organSettings.file.deleteFile();
    auto eq = mp::VoicingSet::pipeEqAsComes();
    eq.on = true;
    eq.bandsDb[0] = 12.0;
    eq.q[0] = 2.0;
    eq.type[1] = mp::EqBandType::LowPass;
    eq.hz[1] = 3000.0;
    const auto none = [](mp::MasterpieceProcessor&) {};
    const auto withEq = [&](mp::MasterpieceProcessor& p) {
      p.voicing().live().setPipeEq(3000, eq);
      p.applyVoicingEq();
    };
    const auto setAndTaken = [&](mp::MasterpieceProcessor& p) {
      withEq(p);
      p.voicing().live().setPipeEq(3000, mp::VoicingEqSettings{});
      p.applyVoicingEq();
    };
    const auto plain36 = render(organ.odf, 2, none, {}, 36)[0];
    const auto plain37 = render(organ.odf, 2, none, {}, 37)[0];
    const auto eq36 = render(organ.odf, 2, withEq, {}, 36)[0];
    const auto eq37 = render(organ.odf, 2, withEq, {}, 37)[0];
    const auto taken36 = render(organ.odf, 2, setAndTaken, {}, 36)[0];
    MP_CHECK(eq37 == plain37, "another pipe's EQ leaves this pipe's sound as it was, sample for sample");
    MP_CHECK(taken36 == plain36, "an EQ taken away leaves the render as it was, sample for sample");
    // The pipe with the EQ: its 1 kHz lifted, its top cut.
    const size_t from = plain36.size() - kFft;
    const auto a = spectrum(plain36, from), b = spectrum(eq36, from);
    // The power of the tones between two frequencies.
    auto band = [&](const std::vector<double>& m, double lo, double hi) {
      double p = 0.0;
      for (size_t i = static_cast<size_t>(lo * kFft / kRate); i <= static_cast<size_t>(hi * kFft / kRate); ++i)
        p += m[i] * m[i];
      return 10.0 * std::log10(p + 1e-24);
    };
    const double lift = band(b, 450.0, 560.0) - band(a, 450.0, 560.0),
                 cut = band(b, 10000.0, 14000.0) - band(a, 10000.0, 14000.0);
    std::printf("        pipe EQ: %+.1f dB at 500 Hz, %+.1f dB at 12 kHz\n", lift, cut);
    MP_CHECK(lift > 8.0, "the pipe's peak lifts its 500 Hz");
    MP_CHECK(cut < -15.0, "the pipe's low pass cuts its top");
    // Saved with the organ's voicing, and back after a reload.
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(kRate, kBlock);
      MP_CHECK(proc.loadOrgan(organ.odf, 0, false).ok, "the organ loads");
      withEq(proc);
      MP_CHECK(proc.saveSettings(), "the organ's settings saved");
    }
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(kRate, kBlock);
      MP_CHECK(proc.loadOrgan(organ.odf, 0, false).ok, "the organ loads again");
      const auto back = proc.voicing().live().pipeEq(3000);
      MP_CHECK(back.on && back.count == 2 && back.sameShape(eq) && back.bandsDb == eq.bandsDb,
               "the pipe's bands back after a reload: " + back.toLine());
      MP_CHECK(proc.voicing().live().pipeEqs().size() == 1, "no other pipe given an EQ");
    }
    organ.root.deleteRecursively();
  }
};
static PipeEqTest g_pipeEq;

#ifdef MP_OUTPUT_FILTERS
// No pipe with an EQ costs what it did; a sounding pipe with one costs its
// group, not its voices (#1453).
class PipeEqPerfTest final : public mp::test::Test {
public:
  PipeEqPerfTest() : Test("perf.voicing.pipe-eq", Category::Perf) {}
  void run() override {
    const BroadbandOrgan organ("mp-pipe-eq-perf", 8, 61);
    mp::MasterpieceProcessor probe;
    Keep global(probe.globalSettingsFile());
    Keep organSettings(probe.settingsFileFor(organ.odf));
    global.file.getParentDirectory().createDirectory();
    const double plain = OutputFiltersPerfTest::best(organ, [](mp::MasterpieceProcessor&) {});
    // Pipes voiced, none with an EQ: the voicing's lookups only.
    const double voiced = OutputFiltersPerfTest::best(organ, [](mp::MasterpieceProcessor& p) {
      mp::PipeVoicing level;
      level.gainDb = -1.0f;
      for (int r = 0; r < 8; ++r)
        for (int k = 0; k < 61; ++k) p.voicing().live().setPipe(static_cast<mp::Id>(3000 + 1000 * r + k), level);
      p.applyVoicingEq();
    });
    auto eq = mp::VoicingSet::pipeEqAsComes();
    eq.on = true;
    eq.bandsDb[0] = 6.0;
    eq.bandsDb[1] = -6.0;
    const double some = OutputFiltersPerfTest::best(organ, [&](mp::MasterpieceProcessor& p) {
      for (int r = 0; r < 8; ++r) p.voicing().live().setPipeEq(static_cast<mp::Id>(3000 + 1000 * r + 4), eq);
      p.applyVoicingEq();
    });
    OutputFiltersPerfTest::report("no pipe EQ", voiced, plain);
    OutputFiltersPerfTest::report("8 pipes with EQ", some, plain);
#ifdef NDEBUG
    MP_CHECK(voiced < plain * 1.25, "no pipe EQ costs what nothing set does");
    MP_CHECK(some < plain * 1.5, "8 sounding pipes with EQ cost their groups");
#endif
    organ.root.deleteRecursively();
  }
};
static PipeEqPerfTest g_pipeEqPerf;
#endif  // MP_OUTPUT_FILTERS


#ifdef MP_OUTPUT_FILTERS
// Sound and silence in turn, in blocks of 128 frames for two channels:
// silence, a burst, a long silence for the filters to ring out, a short
// burst, silence. `loud` marks the blocks that carry sound.
struct SkipSequence {
  static constexpr int kFrames = 128;
  std::vector<std::vector<float>> left, right;
  std::vector<bool> loud;
  explicit SkipSequence(bool alwaysLoud = false) {
    std::mt19937 rng(1209);
    std::uniform_real_distribution<float> noise(-0.3f, 0.3f);
    struct Part {
      int blocks;
      bool sound;
    };
    const std::vector<Part> plan = alwaysLoud ? std::vector<Part>{{700, true}}
                                              : std::vector<Part>{{6, false}, {12, true}, {1500, false}, {4, true}, {3000, false}};
    for (const Part& p : plan)
      for (int b = 0; b < p.blocks; ++b) {
        std::vector<float> l(kFrames, 0.0f), r(kFrames, 0.0f);
        if (p.sound)
          for (int i = 0; i < kFrames; ++i) {
            l[static_cast<size_t>(i)] = noise(rng);
            r[static_cast<size_t>(i)] = noise(rng);
          }
        left.push_back(std::move(l));
        right.push_back(std::move(r));
        loud.push_back(p.sound);
      }
  }
};

using SkipRunner = std::function<void(float* left, float* right, int frames, int block)>;

std::vector<float> runSequence(const SkipSequence& in, const SkipRunner& run) {
  std::vector<float> out;
  for (size_t b = 0; b < in.left.size(); ++b) {
    auto l = in.left[b], r = in.right[b];
    run(l.data(), r.data(), SkipSequence::kFrames, static_cast<int>(b));
    out.insert(out.end(), l.begin(), l.end());
    out.insert(out.end(), r.begin(), r.end());
  }
  return out;
}

bool sameBits(const std::vector<float>& a, const std::vector<float>& b) {
  return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

void setAllSkips(bool on) {
  mp::RankEq::setSkipsForTest(on);
  mp::VoicingEq::setSkipsForTest(on);
  mp::OutputFilters::setSkipsForTest(on);
}

// The same sequence through the same filter with the skips on and with them
// off: every sample the same to the bit.
void compareSkips(const char* what, const SkipSequence& in, const std::function<SkipRunner()>& make) {
  juce::ScopedNoDenormals noDenormals;  // as the audio thread runs: the tails reach zero
  setAllSkips(true);
  const auto on = runSequence(in, make());
  setAllSkips(false);
  const auto off = runSequence(in, make());
  setAllSkips(true);
  MP_CHECK(sameBits(on, off), std::string(what) + ": output the same to the bit with the skips on and off");
}

mp::VoicingEqSettings fewActiveOf32(bool all32) {
  mp::VoicingEqSettings s;
  s.on = true;
  s.gainDb = -2.0;
  while (s.addBand()) {
  }
  const int active[] = {2, 9, 17, 30};
  for (int b = 0; b < mp::VoicingEqSettings::kMaxBands; ++b) {
    const auto i = static_cast<size_t>(b);
    s.hz[i] = 25.0 * std::pow(700.0, b / 31.0);
    s.q[i] = 2.0;
    s.bandsDb[i] = 0.0;
  }
  s.type[0] = mp::EqBandType::LowShelf;
  s.type[31] = mp::EqBandType::HighShelf;
  s.bandsDb[2] = 5.0;
  s.bandsDb[9] = -4.0;
  s.bandsDb[17] = 3.0;
  s.bandsDb[30] = -6.0;
  if (all32) return s;
  mp::VoicingEqSettings four = s;
  four.count = 4;
  for (size_t k = 0; k < 4; ++k) {
    const auto from = static_cast<size_t>(active[k]);
    four.type[k] = s.type[from];
    four.hz[k] = s.hz[from];
    four.q[k] = s.q[from];
    four.bandsDb[k] = s.bandsDb[from];
  }
  return four;
}

// Bands at 0 dB are passed over (VoicingEq, RankEq): the output is the one of
// a list that never had them, to the bit, and a band swept to 0 dB and back
// is heard again.
class EqSkipIdentityTest final : public mp::test::Test {
public:
  EqSkipIdentityTest() : Test("functional.eq.skip-identity", Category::Functional) {}
  void run() override {
    const SkipSequence in(true);
    const auto through = [&](const mp::VoicingEqSettings& s) {
      auto eq = std::make_shared<mp::VoicingEq>(2);
      eq->configure(s, kRate);
      return runSequence(in, [eq](float* l, float* r, int n, int) {
        float* p[2] = {l, r};
        eq->process(p, 2, n);
      });
    };
    const auto all = through(fewActiveOf32(true));
    const auto four = through(fewActiveOf32(false));
    MP_CHECK(sameBits(all, four), "32 bands with 28 at 0 dB sound as the 4 bands alone, to the bit");
    // The same 32 bands with the peak at band 9 swept to 0 dB and back: while
    // it stands at 0 dB the band is passed over, and it is heard before and after.
    const auto swept = [&](bool sweep) {
      auto eq = std::make_shared<mp::VoicingEq>(2);
      auto s = fewActiveOf32(true);
      eq->configure(s, kRate);
      return runSequence(in, [eq, s, sweep](float* l, float* r, int n, int block) mutable {
        if (sweep && (block == 200 || block == 400)) {
          s.bandsDb[9] = block == 200 ? 0.0 : -4.0;
          eq->configure(s, kRate);
        }
        float* p[2] = {l, r};
        eq->process(p, 2, n);
      });
    };
    const auto steady = swept(false), moved = swept(true);
    const size_t at200 = 200u * SkipSequence::kFrames * 2, at400 = 400u * SkipSequence::kFrames * 2;
    MP_CHECK(std::memcmp(steady.data(), moved.data(), at200 * sizeof(float)) == 0,
             "before the sweep the output is the steady one");
    MP_CHECK(std::memcmp(steady.data() + at200, moved.data() + at200, (at400 - at200) * sizeof(float)) != 0,
             "with the band at 0 dB the output differs: the band is gone");
    MP_CHECK(moved != steady, "the band is heard again after the sweep");
    // A 0 dB shelf of a rank leaves the other shelf as it is.
    const auto rank = [&](float bass) {
      auto eq = std::make_shared<mp::RankEq>();
      eq->configure({-1}, 0, 1, kRate);
      eq->setPairs(1);
      eq->setParams({mp::ShelfEq::tone(bass, 4.0f, 0.0f, 1.0f)}, {});
      eq->busFor(0, 0);
      return runSequence(in, [eq](float* l, float* r, int n, int) {
        float* p[2] = {l, r};
        eq->process(0, 0, p, 2, n);
      });
    };
    MP_CHECK(rank(0.0f) != rank(3.0f), "a bass shelf at 0 dB is passed over and one at 3 dB is heard");
  }
};
static EqSkipIdentityTest g_eqSkipIdentity;

// A bus of silence through filters holding nothing is passed over: with the
// skips on and off, every sample is the same to the bit, in sequences of
// silence, sound and silence.
class BusSkipSilentTest final : public mp::test::Test {
public:
  BusSkipSilentTest() : Test("functional.bus.skip-silent", Category::Functional) {}
  void run() override {
    const SkipSequence in;
    compareSkips("rank EQ shelves, pan and width", in, [] {
      auto eq = std::make_shared<mp::RankEq>();
      eq->configure({-1}, 0, 1, kRate);
      eq->setPairs(1);
      eq->setParams({mp::ShelfEq::tone(4.0f, -3.0f, 0.3f, 1.4f)}, {});
      eq->busFor(0, 0);
      return SkipRunner([eq](float* l, float* r, int n, int) {
        float* p[2] = {l, r};
        eq->process(0, 0, p, 2, n);
      });
    });
    compareSkips("pipe EQ group", in, [] {
      auto eq = std::make_shared<mp::RankEq>();
      eq->configure({-1}, 0, 1, kRate);
      eq->setPairs(1);
      eq->setParams({}, {});
      mp::VoicingEqSettings pipe = fewActiveOf32(true);
      eq->setPipeEqs({pipe});
      eq->busFor(0, 0, 0);
      return SkipRunner([eq](float* l, float* r, int n, int) {
        float* p[2] = {l, r};
        eq->process(0, 0, p, 2, n);
      });
    });
    compareSkips("organ EQ, 32 bands", in, [] {
      auto eq = std::make_shared<mp::VoicingEq>(2);
      eq->configure(fewActiveOf32(true), kRate);
      return SkipRunner([eq](float* l, float* r, int n, int) {
        float* p[2] = {l, r};
        eq->process(p, 2, n);
      });
    });
    for (int variant = 0; variant < 3; ++variant)
      compareSkips(variant == 0 ? "output band-pass" : variant == 1 ? "output band-pass with delay" : "output high-pass inverted",
                   in, [variant] {
                     mp::BusFilters s;
                     s.highPassHz = variant == 2 ? 30.0f : 80.0f;
                     if (variant < 2) s.lowPassHz = 3000.0f;
                     s.lowPassType = mp::BusFilters::Butterworth24;
                     s.delayMs = variant == 1 ? 2.0f : 0.0f;
                     s.invert = variant == 2;
                     auto f = std::make_shared<mp::OutputFilters>();
                     f->prepare(s, kRate);
                     return SkipRunner([f](float* l, float* r, int n, int) {
                       float* p[2] = {l, r};
                       f->process(p, 2, n);
                     });
                   });
  }
};
static BusSkipSilentTest g_busSkipSilent;

// A swell box worked out once for figures that stay: a shoe held still, then
// moved, then a box of other figures, gives the same output to the bit as the
// box worked out every block.
class EqCoefficientCacheTest final : public mp::test::Test {
public:
  EqCoefficientCacheTest() : Test("functional.eq.coefficient-cache", Category::Functional) {}
  void run() override {
    const SkipSequence in(true);
    compareSkips("swell box held, moved and changed", in, [] {
      auto f = std::make_shared<mp::dsp::EnclosureFilter>();
      f->prepare({kRate, 512u, 2u});
      mp::Enclosure e;
      const mp::EngineSwitch sw{};
      return SkipRunner([f, e, sw](float* l, float* r, int n, int block) mutable {
        // Held at 0.6 for a long time, a slow move, held at 0.2; the box's
        // own shelf changes once the shoe has settled.
        const double shutter = block < 300 ? 0.6 : block < 360 ? 0.6 - 0.4 * (block - 300) / 60.0 : 0.2;
        if (block == 500) e.closedShelfDb = 12.0;
        if (block == 600) e.closedMaxHz = 300.0;
        float* p[2] = {l, r};
        f->processBlock(juce::dsp::AudioBlock<float>(p, 2, static_cast<size_t>(n)), e, shutter, sw);
      });
    });
  }
};
static EqCoefficientCacheTest g_eqCoefficientCache;
#endif  // MP_OUTPUT_FILTERS

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
