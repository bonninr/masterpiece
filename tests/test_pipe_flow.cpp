// Pipe wind flow (D#1616): the air every pipe draws, as a share of the
// definition's figures. At 100% the wind is the definition's; more flow sags
// the chest further under a held note, none leaves it at its pressure. The
// share is saved with the organ, held to 0-500%, and a new organ starts at
// 100%. And wind darkening: how much of its upper harmonics a pipe loses while
// that chest sags, as a share of the definition's.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/TuningPanel.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace {

using mp::test::Category;

// One pipe on a chest fed by a blower at four inches through a narrow
// valve, so the chest sags while the pipe speaks.
juce::File writeOrgan(const juce::File& root) {
  root.deleteRecursively();
  const auto defs = root.getChildFile("OrganDefinitions");
  const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
  defs.createDirectory();
  pkg.createDirectory();
  {
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile("tone.wav").createOutputStream());
    juce::StringPairArray meta;
    meta.set("NumSampleLoops", "1");
    meta.set("Loop0Start", "1000");
    meta.set("Loop0End", "95000");
    std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
    juce::AudioBuffer<float> tone(1, 96000);
    for (int i = 0; i < 96000; ++i)
      tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265358979 * 130.81 * i / 48000.0) +
                                              0.1 * std::sin(2.0 * 3.14159265358979 * 32.0 * 130.81 * i / 48000.0)));
    w->writeFromAudioSampleBuffer(tone, 0, 96000);
  }
  const auto odf = defs.getChildFile("flow.Organ_Hauptwerk_xml");
  odf.replaceWithText(
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
      "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Flow</Identification_Name>"
      "<Identification_UniqueOrganID>1616</Identification_UniqueOrganID></_General></ObjectList>"
      "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
      "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
      "<ObjectList ObjectType=\"WindCompartment\">"
      "<WindCompartment><WindCompartmentID>1</WindCompartmentID><Name>Open air</Name><InfiniteVolume>Y</InfiniteVolume></WindCompartment>"
      "<WindCompartment><WindCompartmentID>2</WindCompartmentID><Name>Blower</Name><InfiniteVolume>Y</InfiniteVolume>"
      "<DefaultAirPressureInches>4</DefaultAirPressureInches></WindCompartment>"
      "<WindCompartment><WindCompartmentID>3</WindCompartmentID><Name>Chest</Name><InfiniteVolume>N</InfiniteVolume>"
      "<StandardVolumeMetresCubed>0.05</StandardVolumeMetresCubed></WindCompartment>"
      "</ObjectList><ObjectList ObjectType=\"WindCompartmentLinkage\">"
      "<WindCompartmentLinkage><FirstWindCompartmentID>2</FirstWindCompartmentID><SecondWindCompartmentID>3</SecondWindCompartmentID>"
      "<Name>Supply</Name><MassFlowRateKilogramsPerSecAtReferencePressureDiff>0.02</MassFlowRateKilogramsPerSecAtReferencePressureDiff>"
      "<ReferencePressureDifferenceInches>1</ReferencePressureDifferenceInches></WindCompartmentLinkage>"
      "</ObjectList>"
      "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
      "<SampleFilename>tone.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
      "<Pitch_ExactSamplePitch>130.81</Pitch_ExactSamplePitch></Sample></ObjectList>"
      "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>A</Name></Rank></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01\">"
      "<Pipe_SoundEngine01><PipeID>301</PipeID><RankID>201</RankID><NormalMIDINoteNumber>36</NormalMIDINoteNumber>"
      "<WindSupply_SourceWindCompartmentID>3</WindSupply_SourceWindCompartmentID>"
      "<WindSupply_OutputWindCompartmentID>1</WindSupply_OutputWindCompartmentID>"
      "<WindSupply_MassFlowRateKilogramsPerSecAtReferencePressureDiff>0.01</WindSupply_MassFlowRateKilogramsPerSecAtReferencePressureDiff>"
      "<WindSupply_ReferencePressureDifferenceInches>4</WindSupply_ReferencePressureDifferenceInches>"
      "</Pipe_SoundEngine01>"
      "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">"
      "<Pipe_SoundEngine01_Layer><LayerID>401</LayerID><PipeID>301</PipeID></Pipe_SoundEngine01_Layer>"
      "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">"
      "<Pipe_SoundEngine01_AttackSample><UniqueID>501</UniqueID><LayerID>401</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>"
      "</ObjectList><ObjectList ObjectType=\"Keyboard\">"
      "<Keyboard><KeyboardID>701</KeyboardID><Name>I</Name><DefaultInputOutputKeyboardAsgnCode>1</DefaultInputOutputKeyboardAsgnCode>"
      "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>"
      "</ObjectList><ObjectList ObjectType=\"Division\"><Division><DivisionID>801</DivisionID><Name>G</Name></Division></ObjectList>"
      "<ObjectList ObjectType=\"KeyAction\">"
      "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>801</DestDivisionID>"
      "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>"
      "</ObjectList><ObjectList ObjectType=\"Stop\">"
      "<Stop><StopID>901</StopID><Name>A</Name><DivisionID>801</DivisionID><ControllingSwitchID>1101</ControllingSwitchID></Stop>"
      "</ObjectList><ObjectList ObjectType=\"StopRank\">"
      "<StopRank><StopID>901</StopID><RankID>201</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
      "<NumberOfMappedDivisionInputNodes>1</NumberOfMappedDivisionInputNodes></StopRank>"
      "</ObjectList><ObjectList ObjectType=\"Switch\">"
      "<Switch><SwitchID>1101</SwitchID><Name>A</Name><Latching>Y</Latching></Switch>"
      "</ObjectList></Hauptwerk>");
  return odf;
}

struct Rig {
  std::unique_ptr<mp::MasterpieceProcessor> proc;
  bool loaded = false;
  explicit Rig(const juce::File& odf) : proc(std::make_unique<mp::MasterpieceProcessor>()) {
    proc->prepareToPlay(48000.0, 256);
    loaded = proc->loadOrgan(odf, 0, false).ok;
    proc->setStopEngaged(901, true);
  }
  // The chest's lowest pressure, in inches, over a held note of `blocks`
  // blocks.
  double holdLowest(int blocks) {
    juce::AudioBuffer<float> buf(2, 256);
    double lowest = 1.0e9;
    for (int b = 0; b < blocks; ++b) {
      juce::MidiBuffer m;
      if (b == 0) m.addEvent(juce::MidiMessage::noteOn(1, 36, 0.8f), 0);
      buf.clear();
      proc->processBlock(buf, m);
      lowest = std::min(lowest, proc->wind().pressureFor(3));
    }
    return lowest;
  }
};

std::string num(double v) {
  char b[32];
  std::snprintf(b, sizeof b, "%.4f", v);
  return b;
}

class PipeFlowTest final : public mp::test::Test {
public:
  PipeFlowTest() : Test("functional.control.pipe-flow", Category::Functional) {}
  void run() override {
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-pipe-flow");
    const juce::File odf = writeOrgan(root);

    Rig none(odf), own(odf), triple(odf);
    MP_CHECK(none.loaded && own.loaded && triple.loaded, "the organ loads");
    MP_CHECK(own.proc->pipeFlow() == 1.0f, "a new organ starts at 100%");
    const double nominal = own.proc->wind().nominalFor(3);
    MP_CHECK(nominal > 1.0, "the chest has wind: " + num(nominal));
    none.proc->setPipeFlow(0.0f);
    triple.proc->setPipeFlow(3.0f);
    const double atNone = none.holdLowest(200), atOwn = own.holdLowest(200), atTriple = triple.holdLowest(200);
    std::printf("    chest %.4f in at rest; lowest under a held note: %.4f at 0%%, %.4f at 100%%, %.4f at 300%%\n",
                nominal, atNone, atOwn, atTriple);
    MP_CHECK(nominal - atOwn > 1.0e-3, "at 100% the pipe sags the chest: " + num(nominal - atOwn));
    MP_CHECK(nominal - atTriple > 2.0 * (nominal - atOwn),
             "at 300% it sags it further: " + num(nominal - atTriple) + " against " + num(nominal - atOwn));
    MP_CHECK(std::fabs(nominal - atNone) < 1.0e-6 * nominal, "at 0% the chest keeps its pressure: " + num(atNone));

    // Held to 0-500%.
    triple.proc->setPipeFlow(9.0f);
    MP_CHECK(triple.proc->pipeFlow() == mp::MasterpieceProcessor::kMaxPipeFlow, "500% at most");
    triple.proc->setPipeFlow(-1.0f);
    MP_CHECK(triple.proc->pipeFlow() == 0.0f, "0% at least");

    // Saved with the organ and read back; back at 100%, nothing is written.
    triple.proc->setPipeFlow(1.5f);
    MP_CHECK(triple.proc->saveSettings(), "saved");
    {
      Rig again(odf);
      MP_CHECK(std::fabs(again.proc->pipeFlow() - 1.5f) < 1.0e-4f,
               "read back with the organ: " + num(again.proc->pipeFlow()));
      again.proc->setPipeFlow(1.0f);
      MP_CHECK(again.proc->saveSettings(), "saved at 100%");
      MP_CHECK(!again.proc->settingsFileFor(odf).loadFileAsString().contains("pipeflow"),
               "at 100% the organ's file names no pipe flow");
    }
    Rig fresh(odf);
    MP_CHECK(fresh.proc->pipeFlow() == 1.0f, "read back at 100%");

    own.proc->settingsFileFor(odf).deleteFile();
    root.deleteRecursively();
  }
};
static PipeFlowTest g_pipeFlow;

// The upper partial of a held note against its fundamental, in decibels, once
// the chest has sagged under it. The key plays the file an octave down, and at
// Most realistic the pitch sags with the wind: each partial is looked for
// from its place to 5% below it.
double brightness(Rig& r) {
  juce::AudioBuffer<float> buf(2, 256);
  constexpr int kBlocks = 200, kFrom = 100;
  std::vector<double> heard;
  for (int b = 0; b < kBlocks; ++b) {
    juce::MidiBuffer m;
    if (b == 0) m.addEvent(juce::MidiMessage::noteOn(1, 36, 0.8f), 0);
    buf.clear();
    r.proc->processBlock(buf, m);
    if (b < kFrom) continue;
    for (int i = 0; i < 256; ++i) heard.push_back(buf.getSample(0, i));
  }
  // A Hann window over the frames heard, so one partial says nothing of the other.
  for (size_t i = 0; i < heard.size(); ++i)
    heard[i] *= 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979 * static_cast<double>(i) / static_cast<double>(heard.size()));
  const auto level = [&](double partial) {
    double most = 0.0;
    for (int step = -10; step <= 500; ++step) {
      const double w = 2.0 * 3.14159265358979 * 65.4064 * partial * (1.0 - 0.0001 * step) / 48000.0, c = 2.0 * std::cos(w);
      double a = 0.0, b = 0.0;  // Goertzel's
      for (const double x : heard) {
        const double now = x + c * a - b;
        b = a;
        a = now;
      }
      most = std::max(most, a * a + b * b - c * a * b);
    }
    return most;
  };
  return 10.0 * std::log10(level(32.0) / level(1.0));
}

class WindDarkeningTest final : public mp::test::Test {
public:
  WindDarkeningTest() : Test("functional.control.wind-darkening", Category::Functional) {}
  void run() override {
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-wind-darkening");
    const juce::File odf = writeOrgan(root);

    Rig none(odf), own(odf), triple(odf), fastest(odf);
    MP_CHECK(none.loaded && own.loaded && triple.loaded && fastest.loaded, "the organ loads");
    MP_CHECK(own.proc->windDarkening() == 1.0f, "a new organ starts at 100%");
    for (Rig* r : {&none, &own, &triple}) r->proc->setWindRealism(3);
    none.proc->setWindDarkening(0.0f);
    triple.proc->setWindDarkening(3.0f);
    fastest.proc->setWindDarkening(3.0f);
    const double atNone = brightness(none), atOwn = brightness(own), atTriple = brightness(triple),
                 atFastest = brightness(fastest);
    std::printf("    upper partial against the fundamental: %.2f dB at 0%%, %.2f at 100%%, %.2f at 300%%; %.2f at Fastest\n",
                atNone, atOwn, atTriple, atFastest);
    const double lost = atNone - atOwn;
    MP_CHECK(lost > 0.2, "at 100% a pipe on sagging wind is darker: " + num(lost) + " dB");
    MP_CHECK(atNone - atTriple > 2.0 * lost, "at 300% it is darker still: " + num(atNone - atTriple) + " dB");
    MP_CHECK(std::fabs(atFastest - atNone) < 0.15, "at Fastest the harmonics stay: " + num(atFastest - atNone) + " dB");

    // Held to 0-500%.
    triple.proc->setWindDarkening(9.0f);
    MP_CHECK(triple.proc->windDarkening() == mp::MasterpieceProcessor::kMaxWindDarkening, "500% at most");
    triple.proc->setWindDarkening(-1.0f);
    MP_CHECK(triple.proc->windDarkening() == 0.0f, "0% at least");

    // Saved with the organ and read back; back at 100%, nothing is written.
    triple.proc->setWindDarkening(2.5f);
    MP_CHECK(triple.proc->saveSettings(), "saved");
    {
      Rig again(odf);
      MP_CHECK(std::fabs(again.proc->windDarkening() - 2.5f) < 1.0e-4f && again.proc->windRealism() == 3,
               "read back with the organ: " + num(again.proc->windDarkening()));
      const double read = brightness(again);
      MP_CHECK(atNone - read > 1.5 * lost, "and heard: " + num(atNone - read) + " dB");
      again.proc->setWindDarkening(1.0f);
      MP_CHECK(again.proc->saveSettings(), "saved at 100%");
      MP_CHECK(!again.proc->settingsFileFor(odf).loadFileAsString().contains("winddarkening"),
               "at 100% the organ's file names no wind darkening");
    }
    own.proc->settingsFileFor(odf).deleteFile();
    root.deleteRecursively();
  }
};
static WindDarkeningTest g_windDarkening;

// The tuning window with the organ's pipe flow at 300%, as a picture in
// MP_SHOTS (a folder) when it is set.
struct PipeFlowShotProbe final : mp::test::Test {
  PipeFlowShotProbe() : Test("probe.shots.pipe-flow", Category::Functional) {}
  void run() override {
    const char* dir = std::getenv("MP_SHOTS");
    if (dir == nullptr) return;
    const juce::File out(juce::String::fromUTF8(dir));
    out.createDirectory();
    juce::MessageManager::getInstance();
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-pipe-flow-shot");
    const juce::File odf = writeOrgan(root);
    {
      Rig rig(odf);
      MP_CHECK(rig.loaded, "the organ loads");
      rig.proc->setPipeFlow(3.0f);
      rig.proc->setWindRealism(3);
      rig.proc->setWindDarkening(2.5f);
      mp::ui::TuningPanel tuning(*rig.proc);
      const juce::Image img = tuning.createComponentSnapshot(tuning.getLocalBounds(), true, 2.0f);
      juce::FileOutputStream s(out.getChildFile("tuning-pipe-flow.png"));
      s.setPosition(0);
      s.truncate();
      juce::PNGImageFormat().writeImageToStream(img, s);
      rig.proc->setPipeFlow(1.0f);
      rig.proc->settingsFileFor(odf).deleteFile();
    }
    root.deleteRecursively();
  }
};
static PipeFlowShotProbe g_pipeFlowShot;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
