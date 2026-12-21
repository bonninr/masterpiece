// A Launchpad Mini MK3 in software (#1763): pads given in the Controllers
// window to a stop, generals, Set, General cancel and a sequencer step work
// them, and light as the device reads the program's messages. A pad learned
// in another window shows there, and Undo puts the pads back.
//   MP_SHOTS=<dir> mp_tests --only functional.controllers.launchpad-sim
// also saves the device's picture and the window's.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "DeviceSim.h"
#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_ui/ControllersWindow.h"

#include <cstdlib>
#include <string>

namespace {

using mp::test::Category;
using K = mp::MidiTargetKind;

void savePng(const juce::Image& img, const juce::File& f) {
  f.deleteFile();
  juce::FileOutputStream s(f);
  juce::PNGImageFormat().writeImageToStream(img, s);
}

class LaunchpadSimTest final : public mp::test::Test {
public:
  LaunchpadSimTest() : Test("functional.controllers.launchpad-sim", Category::Functional) {}

  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    const juce::File global = mp::dataFolder().getChildFile("settings.mpglobal");
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();
    juce::MessageManager::getInstance();
    {
      mp::MasterpieceProcessor proc;
      const auto loaded = proc.loadOrgan(odf, 0, false);
      MP_CHECK(loaded.ok, "the organ loads: " + loaded.error);
      if (!loaded.ok) return;
      proc.prepareToPlay(48000.0, 256);
      proc.setMidiFeedbackEnabled(true);

      const auto profiles = mp::ui::ControllersPanel::loadProfiles();
      int chosen = -1;
      for (size_t i = 0; i < profiles.size(); ++i)
        if (profiles[i].name == "Launchpad Mini MK3") chosen = static_cast<int>(i);
      MP_CHECK(chosen >= 0, "the Launchpad Mini MK3 has a device file");
      if (chosen < 0) return;
      const mp::DeviceProfile& lp = profiles[static_cast<size_t>(chosen)];
      mp::test::DeviceSim sim(proc, lp);

      // The window sets the device up: the program owns its lights.
      proc.setUpDevice(lp, "");
      sim.block();
      MP_CHECK(sim.programmer(), "the setup message puts the device in programmer mode");

      mp::ui::ControllersPanel panel(proc);
      panel.chooseProfile(chosen);
      const auto indexOf = [&lp](int row, int col) {
        for (size_t i = 0; i < lp.pads.size(); ++i)
          if (lp.pads[i].row == row && lp.pads[i].col == col) return i;
        return lp.pads.size();
      };
      // The bottom-left pads of the grid, row 1 under the round buttons.
      const int r = 1;
      const auto give = [&](int col, mp::PadTarget t) {
        panel.selectPads({indexOf(r, col)});
        panel.assignSelected(t);
      };
      MP_CHECK(!panel.canUndo(), "nothing to undo at first");

      // The picker offers the program's buttons beside the organ's.
      panel.selectPads({indexOf(r, 1)});
      if (auto picker = panel.makePicker()) {
        int generals = 0, set = 0, cancel = 0, steps = 0;
        for (const auto& it : picker->items()) {
          generals += it.kind == K::PlayerGeneral;
          set += it.kind == K::Setter;
          cancel += it.kind == K::PlayerGeneralCancel;
          steps += it.kind == K::StepperNext;
        }
        MP_CHECK(generals == proc.playerCombinations().generalCount() && set == 1 && cancel == 1 && steps == 1,
                 "the picker lists the generals, Set, General cancel and the sequencer: " +
                     std::to_string(generals) + " generals");
      } else {
        MP_CHECK(false, "a selected pad opens the picker");
      }

      give(0, {K::Switch, 1101});
      give(1, {K::PlayerGeneral, 1});
      give(2, {K::PlayerGeneral, 2});
      give(3, {K::Setter, mp::kSetterTarget});
      give(4, {K::PlayerGeneralCancel, 0});
      give(5, {K::StepperNext, 0});
      MP_CHECK(panel.canUndo(), "a change can be undone");
      sim.block();

      // The stop: one press draws it and lights the pad, the next puts both out.
      sim.tap(r, 0);
      MP_CHECK(proc.switchEngaged(1101) && sim.lamp(r, 0).value > 0, "the pad draws the stop and lights");
      sim.tap(r, 0);
      MP_CHECK(!proc.switchEngaged(1101) && sim.lamp(r, 0).value == 0, "and pushes it in, dark");

      // Set on, general 1 stores the stop, Set off.
      sim.tap(r, 0);
      sim.tap(r, 3);
      MP_CHECK(proc.captureMode() && sim.lamp(r, 3).value == 5, "Set turns on and lights red: " +
                                                                    std::to_string(sim.lamp(r, 3).value));
      sim.tap(r, 1);
      sim.tap(r, 3);
      MP_CHECK(!proc.captureMode() && sim.lamp(r, 3).value == 0, "Set turns off");

      // General cancel pushes the stop in; general 1 brings it back.
      sim.tap(r, 4);
      MP_CHECK(!proc.switchEngaged(1101), "General cancel pushes the stop in");
      sim.tap(r, 1);
      sim.block();
      MP_CHECK(proc.switchEngaged(1101), "general 1 draws what it stored");
      MP_CHECK(sim.lamp(r, 1).value == 13 && sim.lamp(r, 2).value == 0,
               "general 1's pad lights yellow, general 2's stays dark: " + std::to_string(sim.lamp(r, 1).value));
      sim.tap(r, 2);
      sim.block();
      MP_CHECK(sim.lamp(r, 1).value == 0 && sim.lamp(r, 2).value == 13, "the lamp moves to general 2");
      sim.tap(r, 5);
      MP_CHECK(lp.targetOf(proc.midiMap(), *lp.padAt(r, 5)).kind == K::StepperNext, "a pad works the sequencer");

      // A general learned in the combinations window, from the device's own
      // input, shows on its pad here.
      const mp::DevicePad& learnedPad = *lp.padAt(2, 0);
      proc.editMidiMapKeepingSent([&](mp::MidiMap& m) {
        mp::MidiBinding b;
        b.source = {learnedPad.kind, learnedPad.channel, learnedPad.number, m.devices().idFor("LPMiniMK3 MIDI")};
        b.targetKind = K::PlayerGeneral;
        b.targetId = 4;
        b.trigger = mp::MidiTrigger::Momentary;
        b.latching = false;
        m.bind(b);
      });
      MP_CHECK(lp.targetOf(proc.midiMap(), learnedPad) == (mp::PadTarget{K::PlayerGeneral, 4}),
               "a general learned in another window shows on its pad");

      if (const char* dir = std::getenv("MP_SHOTS")) {
        const juce::File out(juce::String::fromUTF8(dir));
        out.createDirectory();
        const auto label = [&proc, &lp](const mp::DevicePad& p) {
          const mp::PadTarget t = lp.targetOf(proc.midiMap(), p);
          switch (t.kind) {
            case K::Switch: return juce::String("Stop");
            case K::PlayerGeneral: return "General " + juce::String(t.id);
            case K::Setter: return juce::String("Set");
            case K::PlayerGeneralCancel: return juce::String("GC");
            case K::StepperNext: return juce::String("Next");
            default: return juce::String();
          }
        };
        savePng(sim.picture(56, label), out.getChildFile("launchpad-sim.png"));
        panel.setSize(1180, 720);
        panel.selectPads({indexOf(r, 1)});
        savePng(panel.createComponentSnapshot(panel.getLocalBounds(), true, 1.0f),
                out.getChildFile("controllers-generals.png"));
        if (auto picker = panel.makePicker()) {
          picker->setBounds(0, 0, 460, 460);
          for (auto* c : picker->getChildren())
            if (auto* b = dynamic_cast<juce::TextButton*>(c); b != nullptr && b->getButtonText() == "Combinations") {
              b->setToggleState(true, juce::dontSendNotification);
              if (b->onClick) b->onClick();
            }
          savePng(picker->createComponentSnapshot(picker->getLocalBounds(), true, 1.0f),
                  out.getChildFile("picker-combinations.png"));
        }
      }

      // Undo puts every pad back as the window found it.
      panel.undo();
      MP_CHECK(!panel.canUndo(), "Undo is spent");
      MP_CHECK(!lp.targetOf(proc.midiMap(), *lp.padAt(r, 1)).valid() &&
                   !lp.targetOf(proc.midiMap(), *lp.padAt(r, 0)).valid(),
               "the pads are free again");
      proc.setMidiFeedbackEnabled(false);
      proc.releaseResources();
    }
    if (had)
      global.replaceWithText(before);
    else
      global.deleteFile();
  }
};

LaunchpadSimTest g_launchpadSim;

}  // namespace

#endif
