// The frames by two figures (#1795): a button 00 to 99 goes to the frame of
// the hundred shown that ends in them, and -100 and +100 move by a hundred.
// The Combinations window shows as many as the player asks for, ten at a time.
//   MP_SHOTS=<dir> mp_tests --only functional.control.frame-hundreds
// also saves the window's picture.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/CombinationsWindow.h"

#include <cstdlib>
#include <string>

class FrameHundredsTest final : public mp::test::Test {
public:
  FrameHundredsTest() : Test("functional.control.frame-hundreds", mp::test::Category::Functional) {}

  void run() override {
    using K = mp::MidiTargetKind;
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    const juce::File global = mp::dataFolder().getChildFile("settings.mpglobal");
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();
    juce::MessageManager::getInstance();
    {
      mp::MasterpieceProcessor proc;
      const juce::File combos = proc.combinationFileFor(odf);
      const bool hadCombos = combos.existsAsFile();
      juce::MemoryBlock saved;
      if (hadCombos) combos.loadFileAsData(saved);
      combos.deleteFile();
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
      const auto& pc = proc.playerCombinations();

      int note = 40;
      auto bind = [&](K kind, mp::Id id) {
        mp::MidiBinding b;
        b.source.kind = mp::MidiSourceKind::Note;
        b.source.channel = 1;
        b.source.number = note;
        b.targetKind = kind;
        b.targetId = id;
        proc.midiMap().bind(b);
        return note++;
      };
      juce::AudioBuffer<float> buf(2, 256);
      const auto press = [&](int n) {
        for (const auto& msg : {juce::MidiMessage::noteOn(1, n, (juce::uint8)100), juce::MidiMessage::noteOff(1, n)}) {
          juce::MidiBuffer m;
          m.addEvent(msg, 0);
          buf.clear();
          proc.processBlock(buf, m);
        }
      };
      const int b37 = bind(K::StepperHundred, 37), b00 = bind(K::StepperHundred, 0), b99 = bind(K::StepperHundred, 99);
      const int up = bind(K::StepperForward100, 0), down = bind(K::StepperBack100, 0);
      const auto shown = [&] { return mp::PlayerCombinations::shownNumber(pc.frame()); };

      press(b37);
      MP_CHECK(shown() == 37, "37 goes to frame 037: " + std::to_string(shown()));
      press(up);
      MP_CHECK(shown() == 137, "+100 goes to frame 137: " + std::to_string(shown()));
      press(b00);
      MP_CHECK(shown() == 100, "00 stays among the hundred shown: " + std::to_string(shown()));
      MP_CHECK(proc.targetLit({K::StepperHundred, 0}) && !proc.targetLit({K::StepperHundred, 37}), "only its button is lit");
      press(down);
      MP_CHECK(shown() == 0, "-100 goes to frame 000: " + std::to_string(shown()));
      proc.stepperGoto(mp::PlayerCombinations::kMaxFrames);
      press(b99);
      MP_CHECK(shown() == 998, "there is no frame 999 to go to: " + std::to_string(shown()));
      press(up);
      MP_CHECK(shown() == 998, "nor past the last one");

      // With Set on, a button stores into its frame.
      proc.stepperGoto(1);
      proc.setSwitchEngaged(1101, true);
      proc.setCaptureMode(true);
      press(b37);
      proc.setCaptureMode(false);
      MP_CHECK(pc.frameSet(38), "with Set on, 37 stores into frame 037");

      mp::MidiMap copy;
      MP_CHECK(copy.fromText(proc.midiMap().toText()), "the map reads back");
      MP_CHECK(copy.bindingsFor(K::StepperHundred, 37).size() == 1 && copy.bindingsFor(K::StepperForward100, 0).size() == 1 &&
                   copy.bindingsFor(K::StepperBack100, 0).size() == 1 && mp::MidiMap::isConsoleTarget(K::StepperHundred),
               "with the buttons, kept for every organ");

      proc.setSimpleMode(false, false);
      proc.setFrameButtons(0);
      mp::ui::CombinationsPanel panel(proc);
      const auto buttons = [&panel] {
        int n = 0;
        for (auto* c : panel.getChildren())
          if (auto* b = dynamic_cast<juce::TextButton*>(c); b != nullptr && b->isVisible()) {
            const auto t = b->getButtonText();
            n += t.length() == 2 && t.containsOnly("0123456789") && b->getTooltip().contains("hundred");
          }
        return n;
      };
      MP_CHECK(buttons() == 0, "no numbered frames until the player asks");
      const int plain = panel.preferredHeight(panel.getWidth());
      proc.setFrameButtons(100);
      panel.rebuild();
      MP_CHECK(buttons() == 100 && panel.preferredHeight(panel.getWidth()) > plain, "a hundred of them, in their own rows");
      proc.setFrameButtons(30);
      panel.rebuild();
      MP_CHECK(buttons() == 30, "or three rows");
      MP_CHECK(global.loadFileAsString().contains("framebuttons 30"), "the count is saved for every organ");
      if (const char* dir = std::getenv("MP_SHOTS")) {
        const int w = panel.preferredWidth();
        panel.setSize(w, panel.preferredHeight(w));
        const juce::File f = juce::File(juce::String::fromUTF8(dir)).getChildFile("frames-hundred.png");
        f.getParentDirectory().createDirectory();
        f.deleteFile();
        juce::FileOutputStream s(f);
        juce::PNGImageFormat().writeImageToStream(panel.createComponentSnapshot(panel.getLocalBounds(), true, 1.0f), s);
      }
      for (const int id : {37, 0, 99}) proc.midiMap().unbindTarget(K::StepperHundred, id);
      proc.midiMap().unbindTarget(K::StepperForward100, 0);
      proc.midiMap().unbindTarget(K::StepperBack100, 0);
      proc.releaseResources();
      combos.deleteFile();
      if (hadCombos) combos.replaceWithData(saved.getData(), saved.getSize());
    }
    if (had) global.replaceWithText(before);
    else global.deleteFile();
  }
};
static FrameHundredsTest g_frameHundreds;

#endif  // MP_TEST_HAS_AUDIO
