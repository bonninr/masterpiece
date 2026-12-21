// One general of a level on its own console button (#1408): a player with
// sixteen buttons maps general 6 of level 2 to the sixteenth. That button
// calls frame 16 whatever level is shown, and the digits of level 1 still
// call level 1.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"

class GeneralOfLevelTest final : public mp::test::Test {
public:
  GeneralOfLevelTest() : Test("functional.control.general-of-level", mp::test::Category::Functional) {}

  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    const juce::File combos = proc.combinationFileFor(odf);
    const bool hadCombos = combos.existsAsFile();
    juce::MemoryBlock saved;
    if (hadCombos) combos.loadFileAsData(saved);
    combos.deleteFile();
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
    const auto& pc = proc.playerCombinations();

    MP_CHECK(mp::MidiMap::isConsoleTarget(mp::MidiTargetKind::StepperFrame), "a general of a level is kept for every organ");
    auto bind = [&](mp::MidiTargetKind kind, mp::Id id, int note) {
      mp::MidiBinding b;
      b.source.kind = mp::MidiSourceKind::Note;
      b.source.channel = 1;
      b.source.number = note;
      b.targetKind = kind;
      b.targetId = id;
      proc.midiMap().bind(b);
    };
    bind(mp::MidiTargetKind::StepperFrame, 16, 70);  // the sixteenth button
    bind(mp::MidiTargetKind::StepperDigit, 2, 62);   // general 3 of the level shown
    juce::AudioBuffer<float> buf(2, 256);
    const auto press = [&](int note) {
      for (const auto& msg : {juce::MidiMessage::noteOn(1, note, (juce::uint8)100), juce::MidiMessage::noteOff(1, note)}) {
        juce::MidiBuffer m;
        m.addEvent(msg, 0);
        buf.clear();
        proc.processBlock(buf, m);
      }
    };

    proc.stepperGoto(3);
    press(70);
    MP_CHECK(pc.frame() == 16, "from level 1 the button calls general 6 of level 2: frame " + std::to_string(pc.frame()));
    proc.stepperGoto(2);
    press(62);
    MP_CHECK(pc.frame() == 3, "and the digits of level 1 call level 1: frame " + std::to_string(pc.frame()));
    press(70);
    MP_CHECK(pc.frame() == 16, "the button again from level 1");

    mp::MidiMap copy;
    MP_CHECK(copy.fromText(proc.midiMap().toText()), "the map reads back");
    MP_CHECK(copy.bindingsFor(mp::MidiTargetKind::StepperFrame, 16).size() == 1, "with the general kept as frame 16");
    proc.midiMap().unbindTarget(mp::MidiTargetKind::StepperFrame, 16);
    proc.midiMap().unbindTarget(mp::MidiTargetKind::StepperDigit, 2);
    combos.deleteFile();
    if (hadCombos) combos.replaceWithData(saved.getData(), saved.getSize());
  }
};
static GeneralOfLevelTest g_generalOfLevel;

#endif  // MP_TEST_HAS_AUDIO
