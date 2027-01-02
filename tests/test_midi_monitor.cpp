// The MIDI monitor (Discussion #1858): each pedal that moves with its range,
// a sweep on one line, notes in and out, and nothing kept while it is closed.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/MidiMonitorWindow.h"

using mp::test::Category;

class MidiMonitorTest final : public mp::test::Test {
public:
  MidiMonitorTest() : Test("functional.ui.midi-monitor", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    const auto send = [&p](std::initializer_list<juce::MidiMessage> messages) {
      juce::AudioBuffer<float> buf(p.getTotalNumOutputChannels(), 256);
      buf.clear();
      juce::MidiBuffer midi;
      for (const auto& m : messages) midi.addEvent(m, 0);
      p.processBlock(buf, midi);
    };
    const uint32_t before = p.midiWatch().position();
    send({juce::MidiMessage::controllerEvent(1, 7, 1)});
    MP_CHECK(p.midiWatch().position() == before, "closed, it keeps nothing");

    mp::ui::MidiMonitorPanel panel(p);
    p.midiWatch().setOn(true);
    for (int v = 10; v <= 120; v += 10) send({juce::MidiMessage::controllerEvent(2, 11, v)});
    send({juce::MidiMessage::controllerEvent(2, 11, 64)});
    send({juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(87)), juce::MidiMessage::midiClock()});
    send({juce::MidiMessage::pitchWheel(3, 8192)});
    panel.look();
    MP_CHECK(panel.controlCount() == 2, "two controls moved: " + std::to_string(panel.controlCount()));
    MP_CHECK(panel.controlText(0).endsWith("11: 64, 10 - 120"), "the pedal and its range: " + panel.controlText(0).toStdString());
    MP_CHECK(panel.controlText(1).endsWith("8192, 8192 - 8192"), "the wheel: " + panel.controlText(1).toStdString());
    MP_CHECK(panel.lineCount() == 3, "a sweep takes one line, the clock none: " + std::to_string(panel.lineCount()));
    MP_CHECK(panel.lineText(2).endsWith("= 64 x 13"), "the sweep counts its messages: " + panel.lineText(2).toStdString());
    MP_CHECK(panel.lineText(1).contains("(60) = 87"), "the note: " + panel.lineText(1).toStdString());

    // More than it holds between two looks: the newest stay.
    mp::MidiWatch watch;
    watch.setOn(true);
    for (int i = 0; i < 3000; ++i) watch.add(juce::MidiMessage::noteOn(1, i % 128, static_cast<juce::uint8>(1)), 5, true);
    uint32_t from = 0;
    std::vector<mp::MidiWatch::Event> got;
    watch.read(from, got);
    MP_CHECK(got.size() == mp::MidiWatch::kSlots && got.back().data[1] == 2999 % 128 && got.back().device == 5 && got.back().out,
             "the last ones, whole: " + std::to_string(got.size()));
    got.clear();
    watch.read(from, got);
    MP_CHECK(got.empty(), "and each once");

    panel.clear();
    MP_CHECK(panel.controlCount() == 0 && panel.lineCount() == 0, "Clear empties both lists");
  }
};
static MidiMonitorTest g_midiMonitor;

#endif  // MP_TEST_HAS_AUDIO
