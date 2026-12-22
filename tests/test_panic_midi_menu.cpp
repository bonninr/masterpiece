// The Panic button's right-click opens its MIDI menu and no longer presses
// the button (#1776); Panic learned from a piston releases every key.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_ui/Icons.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

namespace {

using mp::test::Category;

juce::MouseEvent pressAt(juce::Component& c, bool right) {
  const auto now = juce::Time::getCurrentTime();
  const juce::Point<float> p(8.0f, 8.0f);
  return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p,
                          right ? juce::ModifierKeys::rightButtonModifier : juce::ModifierKeys::leftButtonModifier,
                          juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f, &c, &c, now, p, now, 1,
                          false);
}

class PanicMidiMenuTest final : public mp::test::Test {
public:
  PanicMidiMenuTest() : Test("functional.ui.panic-midi-menu", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    {
      mp::ui::IconButton button(mp::ui::Icon::Panic, "Panic", "Panic");
      button.setSize(40, 30);
      int clicks = 0, menus = 0;
      button.onClick = [&clicks] { ++clicks; };
      button.onRightClick = [&menus] { ++menus; };
      button.mouseDown(pressAt(button, true));
      button.mouseUp(pressAt(button, true));
      MP_CHECK(menus == 1 && clicks == 0, "a right-click opens the menu and does not press the button: " +
                                              std::to_string(menus) + " menus, " + std::to_string(clicks) + " clicks");
    }
    {
      // The target the menu learns: a piston's note bound to Panic.
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      proc.beginLearn(mp::MidiTargetKind::Panic, 0, false);
      MP_CHECK(std::as_const(proc).midiMap().learning(), "Learn waits for a piston");
      proc.cancelLearn();
      MP_CHECK(!std::as_const(proc).midiMap().learning(), "and a second right-click ends the wait");
      MP_CHECK(std::as_const(proc).midiMap().bindingsFor(mp::MidiTargetKind::Panic, 0).empty(),
               "Panic starts with no mapping");
      proc.releaseResources();
    }
  }
};
static PanicMidiMenuTest g_panicMidiMenu;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
