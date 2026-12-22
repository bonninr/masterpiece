// A program change goes to the sequencer's frame of its number (D#1214):
// learned once, from any program, for an app that keeps its own list of
// registrations.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <string>

using mp::test::Category;
using Kind = mp::MidiTargetKind;

namespace {

class FrameByProgramTest final : public mp::test::Test {
public:
  FrameByProgramTest() : Test("functional.midi.frame-by-program", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-frame-by-program");
    root.deleteRecursively();
    root.createDirectory();
    const juce::File before = mp::dataFolder();
    mp::setDataFolder(root.getChildFile("data"));
    std::string failed;
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      juce::AudioBuffer<float> buf(2, 256);
      const auto send = [&](std::initializer_list<juce::MidiMessage> messages) {
        juce::MidiBuffer m;
        int at = 0;
        for (const auto& msg : messages) m.addEvent(msg, at++);
        buf.clear();
        proc.processBlock(buf, m);
        proc.serviceMidiRequests();
      };
      const auto program = [&](int channel, int bank, int number) {
        send({juce::MidiMessage::controllerEvent(channel, 0, bank >> 7),
              juce::MidiMessage::controllerEvent(channel, 32, bank & 127),
              juce::MidiMessage::programChange(channel, number)});
      };
      // The frame as the readout shows it, from 0.
      const auto shown = [&] { return proc.playerCombinations().frame() - 1; };
      const auto expect = [&](int frame, const std::string& what) {
        if (shown() != frame) failed += what + ": frame " + std::to_string(shown()) + ", not " + std::to_string(frame) + "\n";
      };

      // A note does not teach it; a program does, whichever it is.
      proc.beginLearnAs(Kind::StepperFrame, 0, mp::MidiTrigger::Momentary);
      send({juce::MidiMessage::noteOn(3, 60, 1.0f)});
      if (!proc.midiMap().learning()) failed += "a note ended the learn\n";
      const int start = shown();
      program(3, 0, 40);
      if (proc.midiMap().learning()) failed += "a program did not end the learn\n";
      expect(start, "the program that taught it moves nothing");

      for (const int n : {12, 0, 127, 5}) {
        program(3, 0, n);
        expect(n, "program " + std::to_string(n));
      }
      program(3, 1, 72);
      expect(200, "bank 1, program 72");
      program(3, 7, 102);
      expect(998, "bank 7, program 102, the last frame");
      program(3, 7, 103);
      expect(998, "past the last frame nothing moves");
      program(3, 0, 12);
      expect(12, "back in the first bank");
      program(4, 0, 30);
      expect(12, "another channel is not its own");

      // A program with a control of its own keeps it.
      mp::MidiBinding next;
      next.source.kind = mp::MidiSourceKind::ProgramChange;
      next.source.channel = 3;
      next.source.number = 50;
      next.targetKind = Kind::StepperFrame;
      next.targetId = 8;
      next.trigger = mp::MidiTrigger::Momentary;
      proc.midiMap().bind(next);
      program(3, 0, 50);
      expect(7, "program 50 mapped to one frame");
      program(3, 0, 51);
      expect(51, "the program beside it");

      // Kept in the file, and read back.
      mp::MidiMap copy;
      if (!copy.fromText(proc.midiMap().toText()) || copy.toText() != proc.midiMap().toText())
        failed += "the mapping reads back\n";
      mp::MidiSource s;
      s.kind = mp::MidiSourceKind::ProgramChange;
      s.channel = 3;
      s.number = 200;
      if (copy.actionFor(s, 127).targetId != 201) failed += "program 200 from the file goes to frame 200\n";

      proc.clearObjectMapping(Kind::StepperFrame, 0);
      program(3, 0, 20);
      expect(51, "cleared, a program moves nothing");
    }
    mp::setDataFolder(before);
    root.deleteRecursively();
    MP_CHECK(failed.empty(), failed);
  }
};
FrameByProgramTest g_frameByProgram;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
