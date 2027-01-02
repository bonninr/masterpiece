// What a load changes, no block touches meanwhile: the drawn stops and
// switches the window reads a copy of, and the voices the statistics count.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <atomic>
#include <cmath>
#include <string>
#include <thread>

namespace {

using mp::test::Category;

// One keyboard, one division and `count` stops, each drawn by a switch of its
// own: the first `drawn` of every ten start engaged. With `pipes`, two pipes on
// the sixth stop, the sample of one of them encrypted.
juce::File writeManySwitches(const juce::File& root, const juce::String& name, int count, int drawn, bool pipes) {
  juce::String switches, stops, sounds;
  for (int i = 0; i < count; ++i) {
    const juce::String sw(1000 + i), stop(100000 + i);
    switches << "<Switch><SwitchID>" << sw << "</SwitchID><Name>S" << i << "</Name><Latching>Y</Latching><DefaultToEngaged>"
             << (i % 10 < drawn ? "Y" : "N") << "</DefaultToEngaged></Switch>";
    stops << "<Stop><StopID>" << stop << "</StopID><Name>S" << i << "</Name><DivisionID>801</DivisionID>"
          << "<ControllingSwitchID>" << sw << "</ControllingSwitchID></Stop>";
  }
  if (pipes) {
    const auto package = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    package.createDirectory();
    package.getChildFile("locked.hbw").replaceWithText("locked");
    package.getChildFile("tone.wav").deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::FileOutputStream> os(package.getChildFile("tone.wav").createOutputStream());
    std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os.release(), 48000.0, 1, 16, {}, 0));
    juce::AudioBuffer<float> tone(1, 4800);
    for (int i = 0; i < 4800; ++i)
      tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 261.6 * i / 48000.0)));
    w->writeFromAudioSampleBuffer(tone, 0, 4800);
    sounds << "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
              "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
              "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>A</Name></Rank></ObjectList>"
              "<ObjectList ObjectType=\"StopRank\"><StopRank><StopID>100005</StopID><RankID>201</RankID>"
              "<MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
              "<NumberOfMappedDivisionInputNodes>61</NumberOfMappedDivisionInputNodes></StopRank></ObjectList>";
    juce::String samples, places, layers, attacks;
    for (int i = 0; i < 2; ++i) {
      const juce::String n(i);
      samples << "<Sample><SampleID>10" << n << "</SampleID><InstallationPackageID>1</InstallationPackageID><SampleFilename>"
              << (i == 0 ? "tone.wav" : "locked.hbw") << "</SampleFilename></Sample>";
      places << "<Pipe_SoundEngine01><PipeID>30" << n << "</PipeID><RankID>201</RankID><NormalMIDINoteNumber>" << 60 + i
             << "</NormalMIDINoteNumber></Pipe_SoundEngine01>";
      layers << "<Pipe_SoundEngine01_Layer><LayerID>40" << n << "</LayerID><PipeID>30" << n << "</PipeID></Pipe_SoundEngine01_Layer>";
      attacks << "<Pipe_SoundEngine01_AttackSample><UniqueID>50" << n << "</UniqueID><LayerID>40" << n << "</LayerID><SampleID>10"
              << n << "</SampleID></Pipe_SoundEngine01_AttackSample>";
    }
    sounds << "<ObjectList ObjectType=\"Sample\">" << samples << "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01\">"
           << places << "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">" << layers
           << "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">" << attacks << "</ObjectList>";
  }
  const auto file = root.getChildFile("OrganDefinitions").getChildFile(name + ".Organ_Hauptwerk_xml");
  file.getParentDirectory().createDirectory();
  file.replaceWithText(
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
      "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>" + name + "</Identification_Name>"
      "<Identification_UniqueOrganID>1831</Identification_UniqueOrganID></_General></ObjectList>" + sounds +
      "<ObjectList ObjectType=\"Keyboard\"><Keyboard><KeyboardID>701</KeyboardID><Name>I</Name>"
      "<DefaultInputOutputKeyboardAsgnCode>1</DefaultInputOutputKeyboardAsgnCode><KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys>"
      "<KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard></ObjectList>"
      "<ObjectList ObjectType=\"Division\"><Division><DivisionID>801</DivisionID><Name>I</Name></Division></ObjectList>"
      "<ObjectList ObjectType=\"KeyAction\"><KeyAction><SourceKeyboardID>701</SourceKeyboardID>"
      "<DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>801</DestDivisionID>"
      "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode>"
      "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction></ObjectList>"
      "<ObjectList ObjectType=\"Stop\">" + stops + "</ObjectList>"
      "<ObjectList ObjectType=\"Switch\">" + switches + "</ObjectList></Hauptwerk>");
  return file;
}

class LoadLeavesBlocksOutTest final : public mp::test::Test {
public:
  LoadLeavesBlocksOutTest() : Test("functional.load.blocks-stand-aside", Category::Functional) {}

  void run() override {
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_load_blocks_test");
    root.deleteRecursively();
    root.getChildFile("data").createDirectory();
    const auto previous = mp::dataFolder();
    mp::setDataFolder(root.getChildFile("data"));
    constexpr int kStops = 3000;
    const juce::File organs[] = {writeManySwitches(root, "few", kStops, 2, false),
                                 writeManySwitches(root, "many", kStops, 9, false)};
    // A block in the middle of a load, from the question about encrypted
    // samples: the new organ has its stops drawn by then, and the window goes
    // on with the ones it had.
    {
      const auto locked = writeManySwitches(root, "locked", 20, 9, true);
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 64);
      MP_CHECK(proc.loadOrgan(organs[0], 0, true).ok, "the first organ loads");
      const mp::Id five = 100005;
      MP_CHECK(!proc.shownStopEngaged(five), "its sixth stop is off");
      bool asked = false, shown = true, drawn = false;
      proc.encryptedAsker = [&](const std::string&, int, int, const std::vector<std::string>&) {
        juce::AudioBuffer<float> out(2, 64);
        juce::MidiBuffer midi;
        for (int i = 0; i < 3; ++i) proc.processBlock(out, midi);
        asked = true;
        drawn = proc.stopEngaged(five);
        shown = proc.shownStopEngaged(five);
        return true;
      };
      MP_CHECK(proc.loadOrgan(locked, 0, false).ok, "the second organ loads");
      MP_CHECK(asked && drawn, "in the middle of the load its sixth stop is drawn");
      MP_CHECK(!shown, "and a block played then leaves the window's copy alone");
      MP_CHECK(proc.shownStopEngaged(five) && proc.shownSwitchEngaged(1005), "the window has it as the load returns");
    }
    {
      mp::MasterpieceProcessor proc;
      proc.setPlayConfigDetails(0, 2, 48000.0, 16);
      proc.prepareToPlay(48000.0, 16);
      proc.setLiveStats(true);
      std::atomic<bool> stop{false};
      // The audio device: blocks without a pause, each a chance to copy or
      // count what the load is rebuilding.
      std::thread audio([&] {
        juce::AudioBuffer<float> out(2, 16);
        juce::MidiBuffer midi;
        while (!stop.load()) proc.processBlock(out, midi);
      });
      // The window.
      std::atomic<int> seen{0};
      std::thread window([&] {
        while (!stop.load())
          for (int i = 0; i < kStops && !stop.load(); i += 97)
            if (proc.shownStopEngaged(100000 + i) || proc.shownSwitchEngaged(1000 + i)) seen.fetch_add(1);
      });
      bool loaded = true, right = true;
      for (int round = 0; round < 12; ++round) {
        const int drawn = round % 2 == 0 ? 2 : 9;
        loaded = proc.loadOrgan(organs[round % 2], 0, true).ok && loaded;
        // The window has the new organ's stops as the load returns.
        for (int i = 0; i < 40; ++i)
          right = right && proc.shownStopEngaged(100000 + i) == (i % 10 < drawn) &&
                  proc.shownSwitchEngaged(1000 + i) == (i % 10 < drawn);
      }
      stop.store(true);
      audio.join();
      window.join();
      MP_CHECK(loaded, "twelve loads with the audio thread running throughout");
      MP_CHECK(right, "the window has what each organ draws as soon as its load returns");
      MP_CHECK(proc.blocksSkippedForLoad() > 0 && seen.load() > 0, "blocks and the window ran through the loads");
    }
    mp::setDataFolder(previous);
    root.deleteRecursively();
  }
};
static LoadLeavesBlocksOutTest g_loadLeavesBlocksOut;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
