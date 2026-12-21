// The rate of a modelled tremulant set by the player (D#1780): heard while it
// is drawn, each tremulant by itself, 1 to 10 Hz, saved with the organ, and
// the definition's own rate back with a reset.
#include "MpTest.h"
#include "../src/mp_dsp/Dsp.h"
#ifdef MP_TEST_HAS_AUDIO
#include "../src/mp_audio/MasterpieceProcessor.h"
#endif

#include <cmath>
#include <string>

namespace {

using mp::test::Category;

// Beats a second over `seconds`, from the phase's turns.
double beats(mp::dsp::TremulantLfo& lfo, const mp::Tremulant& t, bool engaged, double seconds) {
  mp::EngineSwitch full;
  double turns = 0.0, last = lfo.phase01();
  const int block = 256, blocks = static_cast<int>(seconds * 48000.0 / block);
  for (int b = 0; b < blocks; ++b) {
    lfo.advance(t, engaged, full, block);
    const double now = lfo.phase01();
    turns += now >= last ? now - last : now + 1.0 - last;
    last = now;
  }
  return turns / (blocks * block / 48000.0);
}

bool near(double a, double b, double by = 0.02) { return std::abs(a - b) <= by; }

class TremulantRateTest final : public mp::test::Test {
public:
  TremulantRateTest() : Test("functional.dsp.tremulant-player-rate", Category::Functional) {}
  void run() override {
    const mp::Tremulant t{1, "Trem", 6.0, 3.0, 100.0, 100.0, false, 0};
    mp::dsp::TremulantLfo lfo;
    lfo.reset(48000.0);
    beats(lfo, t, true, 2.0);
    MP_CHECK(near(beats(lfo, t, true, 4.0), 6.0), "the definition's 6 Hz at first");
    lfo.setPlayerRate(4.2);
    beats(lfo, t, true, 2.0);
    const double set = beats(lfo, t, true, 4.0);
    MP_CHECK(near(set, 4.2), "4.2 Hz while it stays drawn: " + std::to_string(set));
    MP_CHECK(lfo.currentDepth() == 1.0f, "at its full depth");
    beats(lfo, t, false, 2.0);
    MP_CHECK(near(lfo.currentRateHz(), 2.1), "dying away at its own half: " + std::to_string(lfo.currentRateHz()));
    beats(lfo, t, true, 2.0);
    MP_CHECK(near(beats(lfo, t, true, 4.0), 4.2), "4.2 Hz when drawn again");
    lfo.setPlayerRate(0.0);
    beats(lfo, t, true, 2.0);
    MP_CHECK(near(beats(lfo, t, true, 4.0), 6.0), "6 Hz again after a reset");
  }
};
static TremulantRateTest g_tremulantRate;

#ifdef MP_TEST_HAS_AUDIO
juce::File writeOrgan(const juce::File& root) {
  root.deleteRecursively();
  const auto defs = root.getChildFile("OrganDefinitions");
  const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
  defs.createDirectory();
  pkg.createDirectory();
  {
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile("tone.wav").createOutputStream());
    std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, {}, 0));
    juce::AudioBuffer<float> tone(1, 4800);
    for (int i = 0; i < 4800; ++i)
      tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 261.63 * i / 48000.0)));
    w->writeFromAudioSampleBuffer(tone, 0, 4800);
  }
  std::string pipes, layers, attacks, trems, waves, wavePipes, switches;
  // Three tremulants; the third reaches no pipe.
  for (int n = 1; n <= 3; ++n) {
    const auto k = std::to_string(n);
    pipes += "<Pipe_SoundEngine01><PipeID>30" + k + "</PipeID><RankID>201</RankID><NormalMIDINoteNumber>" + std::to_string(59 + n) +
             "</NormalMIDINoteNumber></Pipe_SoundEngine01>";
    layers += "<Pipe_SoundEngine01_Layer><LayerID>40" + k + "</LayerID><PipeID>30" + k + "</PipeID></Pipe_SoundEngine01_Layer>";
    attacks += "<Pipe_SoundEngine01_AttackSample><UniqueID>50" + k + "</UniqueID><LayerID>40" + k +
               "</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>";
    trems += "<Tremulant><TremulantID>" + k + "</TremulantID><Name>Tremulant " + k + "</Name><ControllingSwitchID>60" + k +
             "</ControllingSwitchID><FrequencyWhenEngagedHz>5.6</FrequencyWhenEngagedHz>"
             "<FrequencyWhenDisengagedHz>5.6</FrequencyWhenDisengagedHz><StartRatePercent>60</StartRatePercent>"
             "<StopRatePercent>60</StopRatePercent></Tremulant>";
    waves += "<TremulantWaveform><TremulantWaveformID>" + k + "</TremulantWaveformID><TremulantID>" + k + "</TremulantID></TremulantWaveform>";
    if (n < 3)
      wavePipes += "<TremulantWaveformPipe><PipeID>30" + k + "</PipeID><TremulantWaveformID>" + k + "</TremulantWaveformID></TremulantWaveformPipe>";
    switches += "<Switch><SwitchID>60" + k + "</SwitchID><Name>Tremulant " + k + "</Name><Latching>Y</Latching></Switch>";
  }
  const auto list = [](const std::string& type, const std::string& rows) {
    return "<ObjectList ObjectType=\"" + type + "\">" + rows + "</ObjectList>";
  };
  const auto odf = defs.getChildFile("trem.Organ_Hauptwerk_xml");
  odf.replaceWithText(juce::String(
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">" +
      list("_General", "<_General><Identification_Name>Tremulants</Identification_Name>"
                       "<Identification_UniqueOrganID>12601</Identification_UniqueOrganID></_General>") +
      list("RequiredInstallationPackage", "<RequiredInstallationPackage><InstallationPackageID>1</InstallationPackageID>"
                                          "<Name>P</Name></RequiredInstallationPackage>") +
      list("Sample", "<Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
                     "<SampleFilename>tone.wav</SampleFilename></Sample>") +
      list("Rank", "<Rank><RankID>201</RankID><Name>Flute</Name></Rank>") + list("Pipe_SoundEngine01", pipes) +
      list("Pipe_SoundEngine01_Layer", layers) + list("Pipe_SoundEngine01_AttackSample", attacks) + list("Switch", switches) +
      list("Tremulant", trems) + list("TremulantWaveform", waves) + list("TremulantWaveformPipe", wavePipes) + "</Hauptwerk>"));
  return odf;
}

class TremulantRateSavedTest final : public mp::test::Test {
public:
  TremulantRateSavedTest() : Test("functional.audio.tremulant-rate-saved", Category::Functional) {}
  void run() override {
    const auto odf = writeOrgan(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-tremulant-rate"));
    {
      mp::MasterpieceProcessor proc;
      proc.settingsFileFor(odf).deleteFile();
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      MP_CHECK((proc.modelledTremulants() == std::vector<mp::Id>{1, 2}), "the two that reach a pipe are offered");
      MP_CHECK(near(proc.tremulantRate(1), 5.6, 1e-9) && !proc.tremulantRateSet(1), "the definition's rate at first");
      proc.setTremulantRate(1, 7.3);
      MP_CHECK(near(proc.tremulantRate(1), 7.3, 1e-9) && near(proc.tremulantRate(2), 5.6, 1e-9), "one set, the other as it was");
      proc.setTremulantRate(2, 25.0);
      MP_CHECK(near(proc.tremulantRate(2), 10.0, 1e-9), "10 Hz at most");
      proc.setTremulantRate(2, 0.2);
      MP_CHECK(near(proc.tremulantRate(2), 1.0, 1e-9), "1 Hz at least");
      proc.saveSettings();
    }
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads again");
      MP_CHECK(near(proc.tremulantRate(1), 7.3, 1e-9) && near(proc.tremulantRate(2), 1.0, 1e-9), "with the rates saved");
      proc.resetTremulantRate(1);
      MP_CHECK(near(proc.tremulantRate(1), 5.6, 1e-9) && near(proc.originalTremulantRate(1), 5.6, 1e-9), "a reset gives the definition's");
      proc.saveSettings();
    }
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads a third time");
      MP_CHECK(!proc.tremulantRateSet(1) && proc.tremulantRateSet(2), "the reset stays, the other rate too");
      proc.settingsFileFor(odf).deleteFile();
    }
    odf.getParentDirectory().getParentDirectory().deleteRecursively();
  }
};
static TremulantRateSavedTest g_tremulantRateSaved;
#endif

}  // namespace
