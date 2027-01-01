// A console drawn key by key holds two keyboards for one manual: the one that
// plays, and a picture it moves, with no pipes or couplers of its own. The
// picture lies on top, so a right-click on the keys taught MIDI to it: the
// keyboard was learned and the manual stayed silent, while the pedal, drawn
// once, played. A picture's MIDI is its manual's: learned on it, and in a
// mapping saved before.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/ManualDialog.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>

namespace {

using mp::test::Category;

// A build box has no screen: on Linux, with no X or Wayland server, a window
// put on the desktop crashes the program.
bool screenToShowOn() {
#if JUCE_LINUX || JUCE_BSD
  if (juce::SystemStats::getEnvironmentVariable("DISPLAY", {}).isEmpty() &&
      juce::SystemStats::getEnvironmentVariable("WAYLAND_DISPLAY", {}).isEmpty())
    return false;
#endif
  return juce::Desktop::getInstance().getDisplays().getPrimaryDisplay() != nullptr;
}

// Manual 701 plays division 801 and moves its picture 711; the pedal 702 plays
// 802. A coupler, switch 31, brings the manual's keys to the pedal's division.
// Manual 703 is the other way about: its picture 713 plays it.
juce::File writeOrgan(const juce::File& root) {
  const auto defs = root.getChildFile("OrganDefinitions");
  const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
  defs.createDirectory();
  pkg.createDirectory();
  {
    juce::AudioBuffer<float> tone(1, 48000);
    for (int i = 0; i < 48000; ++i)
      tone.setSample(0, i, static_cast<float>(0.2 * std::sin(2.0 * 3.14159265 * 240.0 * i / 48000.0)));
    juce::StringPairArray meta;
    meta.set("NumSampleLoops", "1");
    meta.set("Loop0Start", "4800");
    meta.set("Loop0End", "43199");
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile("a.wav").createOutputStream());
    std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
    w->writeFromAudioSampleBuffer(tone, 0, 48000);
  }
  std::string ranks, pipes, layers, attacks, stops, stopRanks, switches, divisions, keys;
  for (const std::string n : {"1", "2", "3"}) {
    ranks += "<Rank><RankID>20" + n + "</RankID><Name>R" + n + "</Name></Rank>";
    pipes += "<Pipe_SoundEngine01><PipeID>30" + n + "</PipeID><RankID>20" + n +
             "</RankID><NormalMIDINoteNumber>60</NormalMIDINoteNumber></Pipe_SoundEngine01>";
    layers += "<Pipe_SoundEngine01_Layer><LayerID>40" + n + "</LayerID><PipeID>30" + n +
              "</PipeID></Pipe_SoundEngine01_Layer>";
    attacks += "<Pipe_SoundEngine01_AttackSample><UniqueID>50" + n + "</UniqueID><LayerID>40" + n +
               "</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>";
    stops += "<Stop><StopID>90" + n + "</StopID><Name>S" + n + "</Name><DivisionID>80" + n +
             "</DivisionID><ControllingSwitchID>2" + n + "</ControllingSwitchID></Stop>";
    stopRanks += "<StopRank><StopID>90" + n + "</StopID><RankID>20" + n +
                 "</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
                 "<NumberOfMappedDivisionInputNodes>61</NumberOfMappedDivisionInputNodes></StopRank>";
    switches += "<Switch><SwitchID>2" + n + "</SwitchID><Name>S" + n + "</Name><Latching>Y</Latching></Switch>";
    divisions += "<Division><DivisionID>80" + n + "</DivisionID><Name>D" + n + "</Name></Division>";
  }
  switches += "<Switch><SwitchID>31</SwitchID><Name>Coupler</Name><Latching>Y</Latching></Switch>"
              "<Switch><SwitchID>1160</SwitchID><Name>Key 60</Name></Switch>"
              "<Switch><SwitchID>2160</SwitchID><Name>Picture of key 60</Name></Switch>";
  const auto keyboard = [&](const std::string& id, const std::string& name, const std::string& rest) {
    keys += "<Keyboard><KeyboardID>" + id + "</KeyboardID><Name>" + name + "</Name>" + rest +
            "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys>"
            "<KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>";
  };
  const auto plays = [](int code) {
    return "<DefaultInputOutputKeyboardAsgnCode>" + std::to_string(code) + "</DefaultInputOutputKeyboardAsgnCode>";
  };
  const std::string shows = "<AccessibleForInput>N</AccessibleForInput><AccessibleForOutput>N</AccessibleForOutput>";
  keyboard("701", "I", plays(2));
  keyboard("702", "Pedal", plays(1));
  keyboard("703", "II", plays(3));
  keyboard("711", "I drawn", shows);
  keyboard("713", "II drawn", shows);
  const auto action = [](const std::string& from, const std::string& keyboardTo, const std::string& divisionTo,
                         const std::string& condition) {
    return "<KeyAction><SourceKeyboardID>" + from + "</SourceKeyboardID>" +
           (keyboardTo.empty() ? "<DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>" + divisionTo +
                                     "</DestDivisionID>"
                               : "<DestIsKeyboardNotDivision>Y</DestIsKeyboardNotDivision><DestKeyboardID>" + keyboardTo +
                                     "</DestKeyboardID>") +
           (condition.empty() ? "" : "<ConditionSwitchID>" + condition + "</ConditionSwitchID>") +
           "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode>"
           "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>";
  };
  const auto list = [](const char* type, const std::string& rows) {
    return "<ObjectList ObjectType=\"" + std::string(type) + "\">" + rows + "</ObjectList>";
  };
  const auto odf = defs.getChildFile("drawn.Organ_Hauptwerk_xml");
  odf.replaceWithText(juce::String(
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">" +
      list("_General", "<_General><Identification_Name>Drawn manuals</Identification_Name>"
                       "<Identification_UniqueOrganID>918273677</Identification_UniqueOrganID></_General>") +
      list("RequiredInstallationPackage", "<RequiredInstallationPackage><InstallationPackageID>1</InstallationPackageID>"
                                          "<Name>P</Name></RequiredInstallationPackage>") +
      list("Sample", "<Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
                     "<SampleFilename>a.wav</SampleFilename></Sample>") +
      list("Rank", ranks) + list("Pipe_SoundEngine01", pipes) + list("Pipe_SoundEngine01_Layer", layers) +
      list("Pipe_SoundEngine01_AttackSample", attacks) + list("Keyboard", keys) +
      list("KeyboardKey", "<KeyboardKey><KeyboardID>701</KeyboardID><SwitchID>1160</SwitchID>"
                          "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></KeyboardKey>"
                          "<KeyboardKey><KeyboardID>711</KeyboardID><SwitchID>2160</SwitchID>"
                          "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></KeyboardKey>") +
      list("Division", divisions) +
      list("KeyAction", action("701", "711", "", "") + action("701", "", "801", "") + action("702", "", "802", "") +
                            action("701", "", "802", "31") + action("713", "703", "", "") + action("703", "", "803", "")) +
      list("Stop", stops) + list("StopRank", stopRanks) + list("Switch", switches) + "</Hauptwerk>"));
  return odf;
}

// What a key from a MIDI device sounds, in voices, and what it leaves once up.
struct Player {
  mp::MasterpieceProcessor& proc;
  int device;
  juce::AudioBuffer<float> buf{2, 256};
  void run(int blocks) {
    for (int i = 0; i < blocks; ++i) {
      juce::MidiBuffer none;
      buf.clear();
      proc.processBlock(buf, none);
    }
  }
  void key(int channel, int note, bool on) {
    proc.pushMidi(device, on ? juce::MidiMessage::noteOn(channel, note, 0.8f) : juce::MidiMessage::noteOff(channel, note));
    run(4);
  }
  int sounds(int channel) {
    key(channel, 60, true);
    const int voices = proc.voiceStats().activeVoices;
    key(channel, 60, false);
    for (int i = 0; i < 400 && proc.voiceStats().activeVoices > 0; ++i) run(1);
    return voices;
  }
};

class DrawnManualMidiTest final : public mp::test::Test {
public:
  DrawnManualMidiTest() : Test("functional.midi.drawn-manual-plays-its-manual", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-drawn-manual");
    root.deleteRecursively();
    const juce::File odf = writeOrgan(root);
    for (const auto kind : {mp::OrganNetwork::Kind::Event, mp::OrganNetwork::Kind::Legacy}) {
      const std::string net = kind == mp::OrganNetwork::Kind::Event ? "event: " : "legacy: ";
      const auto open = [&](mp::MasterpieceProcessor& proc) {
        proc.setNetworkOverride(kind);
        proc.setRateAndBufferSizeDetails(48000.0, 256);
        proc.prepareToPlay(48000.0, 256);
        MP_CHECK(proc.loadOrgan(odf, 0, false).ok, net + "the organ loads");
        for (const mp::Id stop : {901, 902, 903}) proc.setStopEngaged(stop, true);
      };
      const auto rows = [](const mp::MasterpieceProcessor& proc) {
        std::string text;
        for (const auto& b : proc.channelAssignments())
          text += " " + std::to_string(b.keyboardId) + "/" + std::to_string(b.channel);
        return text;
      };

      // Taught on the picture, lowest key and highest, as its window does.
      juce::File saved;
      {
        mp::MasterpieceProcessor proc;
        saved = proc.midiMapFileFor(odf);
        saved.deleteFile();
        proc.settingsFileFor(odf).deleteFile();
        open(proc);
        MP_CHECK(proc.midiKeyboardFor(711) == 701, net + "the picture's MIDI is its manual's");
        MP_CHECK(proc.midiKeyboardFor(701) == 701 && proc.midiKeyboardFor(702) == 702,
                 net + "a keyboard that plays keeps its own");
        MP_CHECK(proc.midiKeyboardFor(713) == 713, net + "and so does a drawn one that plays its manual");
        Player hands{proc, proc.midiMap().devices().idFor("Drawn manual keys")};
        hands.run(8);
        proc.beginKeyboardLearn(711, -1);
        MP_CHECK(proc.keyboardLearning() == 701, net + "the manual is what waits for its keys");
        for (const int note : {36, 96}) {
          hands.key(5, note, true);
          hands.key(5, note, false);
        }
        proc.serviceMidiRequests();
        MP_CHECK(rows(proc) == " 701/5", net + "the manual has the keys taught on its picture:" + rows(proc));
        MP_CHECK(hands.sounds(5) == 1, net + "and they play it");
        proc.setSwitchEngaged(31, true);
        hands.run(8);
        MP_CHECK(hands.sounds(5) == 2, net + "its coupler with it");

        // The console's right-click on the picture opens the manual's window,
        // where there is a screen to open it on.
        if (screenToShowOn()) {
          mp::ui::ManualDialog::show(proc, 711);
          juce::Component::SafePointer<juce::TopLevelWindow> window;
          for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i)
            if (auto* w = juce::TopLevelWindow::getTopLevelWindow(i); w != nullptr && w->getName().endsWith(" - MIDI"))
              window = w;
          MP_CHECK(window != nullptr && window->getName() == juce::String(proc.keyboardName(701)) + " - MIDI",
                   net + "a right-click on the picture opens the manual's window");
          delete window.getComponent();
        }
      }

      // A mapping saved with the picture's number: the keys, what the manual
      // sends and the button that brings it to a keyboard.
      {
        mp::MidiMap map;
        mp::MidiMap::KeyboardBinding b;
        b.deviceId = map.devices().idFor("Drawn manual keys");
        for (const auto& [keyboard, channel] : {std::pair<mp::Id, int>{711, 5}, {702, 6}, {713, 7}}) {
          b.keyboardId = keyboard;
          b.channel = channel;
          map.addKeyboardBinding(b);
        }
        // Taught on the manual as well, with fewer keys: one key still sounds once.
        b.keyboardId = 701;
        b.channel = 5;
        b.lowKey = 40;
        b.highKey = 90;
        map.addKeyboardBinding(b);
        mp::MidiSend send;
        send.channel = 9;
        map.setSendsFor(mp::MidiTargetKind::Keyboard, 711, {send});
        mp::MidiBinding button;
        button.source.kind = mp::MidiSourceKind::ControlChange;
        button.source.channel = 5;
        button.source.number = 80;
        map.setBindingsFor(mp::MidiTargetKind::RouteKeyboard, mp::routeKeyboardTarget(711, 5), {button});
        saved.getParentDirectory().createDirectory();
        MP_CHECK(saved.replaceWithText(juce::String(map.toText())), net + "the mapping is written");
      }
      mp::MasterpieceProcessor proc;
      open(proc);
      MP_CHECK(rows(proc) == " 701/5 702/6 713/7 701/5", net + "saved rows of a picture are its manual's:" + rows(proc));
      MP_CHECK(proc.midiMap().sendsFor(mp::MidiTargetKind::Keyboard, 701).size() == 1 &&
                   proc.midiMap().sendsFor(mp::MidiTargetKind::Keyboard, 711).empty(),
               net + "what it sends as well");
      MP_CHECK(proc.midiMap().bindingsFor(mp::MidiTargetKind::RouteKeyboard, mp::routeKeyboardTarget(701, 5)).size() == 1,
               net + "and its button");
      Player hands{proc, proc.midiMap().devices().idFor("Drawn manual keys")};
      hands.run(8);
      for (const int channel : {5, 6, 7})
        MP_CHECK(hands.sounds(channel) == 1, net + "channel " + std::to_string(channel) + " plays its manual");
      const auto said = proc.keyboardRouting();
      MP_CHECK(std::any_of(said.begin(), said.end(),
                           [](const std::string& l) { return l.find("Keyboard 701") == 0 && l.find("1 stop;") != std::string::npos; }),
               net + "the log counts the manual's stops");
      proc.settingsFileFor(odf).deleteFile();
      proc.midiMapFileFor(odf).deleteFile();
    }
    root.deleteRecursively();
  }
};
DrawnManualMidiTest g_drawnManualMidi;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
