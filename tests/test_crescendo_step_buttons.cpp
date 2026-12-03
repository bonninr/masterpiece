// MIDI buttons that move the player's crescendo one stage (#1371), as the
// crescendo window's < and > do: learned like any console button.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <string>

using mp::test::Category;

namespace {

class CrescendoStepButtonsTest final : public mp::test::Test {
public:
  CrescendoStepButtonsTest() : Test("functional.midi.crescendo-step-buttons", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-crescendo-step-buttons");
    root.deleteRecursively();
    root.createDirectory();
    const juce::File before = mp::dataFolder();
    mp::setDataFolder(root.getChildFile("data"));
    const juce::File file = root.getChildFile("crescendo.organ");
    file.replaceWithText(
        "[Organ]\r\nChurchName=Crescendo buttons\r\nHasPedals=N\r\nNumberOfManuals=1\r\n"
        "NumberOfWindchestGroups=1\r\n"
        "[WindchestGroup001]\r\nName=Main\r\n"
        "[Manual001]\r\nName=Great\r\nNumberOfLogicalKeys=3\r\nFirstAccessibleKeyMIDINoteNumber=36\r\n"
        "NumberOfAccessibleKeys=3\r\nNumberOfStops=1\r\nStop001=001\r\n"
        "[Stop001]\r\nName=Principal 8\r\nNumberOfLogicalPipes=3\r\nNumberOfAccessiblePipes=3\r\n"
        "FirstAccessiblePipeLogicalKeyNumber=1\r\nWindchestGroup=001\r\nPipe001=P\\036.wav\r\n"
        "Pipe002=P\\037.wav\r\nPipe003=P\\038.wav\r\n");
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      MP_CHECK(proc.playerCrescendoControl() != 0, "the player's crescendo");
      proc.prepareToPlay(48000.0, 256);

      for (const auto& [note, kind] : {std::pair{50, mp::MidiTargetKind::CrescendoUp},
                                       std::pair{51, mp::MidiTargetKind::CrescendoDown}}) {
        mp::MidiBinding b;
        b.source.kind = mp::MidiSourceKind::Note;
        b.source.channel = 16;
        b.source.number = note;
        b.targetKind = kind;
        b.trigger = mp::MidiTrigger::Momentary;
        b.latching = false;
        proc.midiMap().bind(b);
      }
      // Saved by name, and read back.
      {
        mp::MidiMap copy;
        MP_CHECK(copy.fromText(proc.midiMap().toText()) && copy.toText() == proc.midiMap().toText() &&
                     proc.midiMap().toText().find("crescendo-up") != std::string::npos &&
                     proc.midiMap().toText().find("crescendo-down") != std::string::npos,
                 "the two buttons are saved by name: " + proc.midiMap().toText());
      }
      juce::AudioBuffer<float> buf(2, 256);
      const auto press = [&](int note) {
        for (const bool down : {true, false}) {
          juce::MidiBuffer m;
          m.addEvent(down ? juce::MidiMessage::noteOn(16, note, 1.0f) : juce::MidiMessage::noteOff(16, note), 0);
          buf.clear();
          proc.processBlock(buf, m);
          proc.serviceMidiRequests();
        }
      };
      const int s0 = proc.playerCrescendoStep();
      press(50);
      MP_CHECK(proc.playerCrescendoStep() == s0 + 1,
               "Crescendo + moves a stage on: " + std::to_string(proc.playerCrescendoStep()));
      press(50);
      MP_CHECK(proc.playerCrescendoStep() == s0 + 2, "and again");
      press(51);
      MP_CHECK(proc.playerCrescendoStep() == s0 + 1,
               "Crescendo - moves a stage back: " + std::to_string(proc.playerCrescendoStep()));
      press(51);
      press(51);
      MP_CHECK(proc.playerCrescendoStep() == 0, "and stops at the bottom");
    }
    mp::setDataFolder(before);
    root.deleteRecursively();
  }
};

static CrescendoStepButtonsTest g_crescendoStepButtons;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
