// A display sent from a sequencer button shows the frame number (#1369): the
// console's display follows the sequencer as it steps. In levels of generals
// it shows "L2 G4", and a two-line display the level and the general on a
// line each.

#include "MpTest.h"

#include "../src/mp_audio/MasterpieceProcessor.h"

#include <string>
#include <vector>

using mp::test::Category;

namespace {

class FrameDisplayTest final : public mp::test::Test {
public:
  FrameDisplayTest() : Test("functional.midi.frame-display", Category::Functional) {}
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    proc.loadOrgan(odf, 0, false);
    proc.prepareToPlay(48000.0, 256);
    std::vector<std::string> texts;  // each display message's text
    proc.outgoingProbe = [&texts](const juce::MidiBuffer& b) {
      for (const auto meta : b) {
        const auto m = meta.getMessage();
        if (!m.isSysEx()) continue;
        std::string t;
        for (int i = 0; i < m.getSysExDataSize(); ++i)
          if (m.getSysExData()[i] >= 0x20 && m.getSysExData()[i] < 0x7f) t += static_cast<char>(m.getSysExData()[i]);
        texts.push_back(t);
      }
    };
    // The MIDI window offers the display: a Send tab on every sequencer button.
    for (const auto k : {mp::MidiTargetKind::StepperNext, mp::MidiTargetKind::StepperPrev,
                         mp::MidiTargetKind::StepperFirst, mp::MidiTargetKind::StepperLast,
                         mp::MidiTargetKind::StepperForward10, mp::MidiTargetKind::StepperBack10,
                         mp::MidiTargetKind::StepperCurrent, mp::MidiTargetKind::StepperOff})
      MP_CHECK(mp::MidiMap::hasSendState(k), "a sequencer button has a Send tab");
    mp::MidiSend send;
    send.kind = mp::MidiSourceKind::SysEx;
    send.display = mp::MidiDisplay::Text;
    send.number = 5;
    send.targetKind = mp::MidiTargetKind::StepperNext;
    proc.midiMap().setSendsFor(mp::MidiTargetKind::StepperNext, 0, {send});

    juce::AudioBuffer<float> buf(2, 256);
    const auto block = [&] {
      juce::MidiBuffer m;
      buf.clear();
      proc.processBlock(buf, m);
    };
    const auto shows = [&texts](const std::string& frame) {
      for (const auto& t : texts)
        if (t.find(frame) != std::string::npos) return true;
      return false;
    };
    for (int i = 0; i < 4; ++i) block();
    MP_CHECK(!texts.empty(), "the display is written");
    MP_CHECK(shows("---"), "with no frame yet: " + (texts.empty() ? std::string() : texts.back()));
    texts.clear();
    proc.stepperGoto(12);
    for (int i = 0; i < 4; ++i) block();
    // By the number the window shows, from 000; in levels of generals, the
    // level and the general.
    MP_CHECK(shows("011") || shows("L2 G2"), "and follows the sequencer: " + (texts.empty() ? std::string("nothing") : texts.back()));
    // Levels of generals on a two-line display (32 characters, 16 to a line).
    const bool wasLevels = proc.stepperLevels();
    proc.setStepperLevels(true);
    send.display = mp::MidiDisplay::Lcd;
    proc.midiMap().setSendsFor(mp::MidiTargetKind::StepperNext, 0, {send});
    texts.clear();
    proc.stepperGoto(12);
    for (int i = 0; i < 4; ++i) block();
    const int step = proc.levelStep();
    const std::string level = "Level " + std::to_string(11 / step + 1), general = "General " + std::to_string(11 % step + 1);
    MP_CHECK(shows(level + std::string(16 - level.size(), ' ') + general),
             "the level on the first line, the general on the second: " +
                 (texts.empty() ? std::string("nothing") : texts.back()));
    proc.setStepperLevels(wasLevels);
    proc.outgoingProbe = nullptr;
    settings.deleteFile();
  }
};

static FrameDisplayTest g_frameDisplay;

}  // namespace
