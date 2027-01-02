// The split keyboard's window: a learn waits no longer than its window stands
// and one at a time, the lock covers what the split listens to, and a split
// point the hands moved is taken where it is drawn. The Controllers window
// closes with its wait for a pad the same way.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/SplitKeyboardHost.h"
#include "../src/mp_ui/ControllersWindow.h"
#include "../src/mp_ui/SplitKeyboardWindow.h"

#include <string>

namespace {

using mp::test::Category;
using mp::test::Hands;
using mp::test::noteOff;
using mp::test::noteOn;
using mp::test::SmallOrgan;
using mp::split::Role;

template <typename Kind, typename Wanted>
Kind* partOf(juce::Component& in, const Wanted& wanted) {
  for (auto* c : in.getChildren()) {
    if (auto* part = dynamic_cast<Kind*>(c); part != nullptr && wanted(*part)) return part;
    if (auto* deeper = partOf<Kind>(*c, wanted)) return deeper;
  }
  return nullptr;
}

juce::Button* buttonOf(juce::Component& in, const juce::String& text) {
  return partOf<juce::Button>(in, [&text](const juce::Button& b) { return b.getButtonText() == text; });
}

int codesAsked() {
  int asked = 0;
  auto& desktop = juce::Desktop::getInstance();
  for (int i = desktop.getNumComponents(); --i >= 0;)
    if (auto* question = dynamic_cast<juce::AlertWindow*>(desktop.getComponent(i))) {
      if (question->getTextEditor("code") != nullptr) ++asked;
      delete question;
    }
  return asked;
}

class SplitWindowTest final : public mp::test::Test {
public:
  SplitWindowTest() : Test("functional.ui.split-window", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-split-window");
    folder.deleteRecursively();
    folder.createDirectory();
    const auto previous = mp::dataFolder();
    mp::setDataFolder(folder);
    {
      const SmallOrgan organ("mp-split-window-organ", 2, 7187);
      Hands h(organ.odf);
      learns(h);
      locked(h);
      handle(h);
    }
    codesAsked();
    mp::setDataFolder(previous);
    folder.deleteRecursively();
  }

private:
  void learns(Hands& h) {
    auto& p = h.proc;
    auto& host = p.splitKeyboard();
    const int console = p.registerMidiDevice("Console");
    // A console plays the manuals it is set up for.
    p.editMidiMap([console](mp::MidiMap& map) {
      mp::MidiMap::KeyboardBinding row;
      row.deviceId = console;
      row.channel = 1;
      row.keyboardId = 701;
      map.addKeyboardBinding(row);
    });
    const auto waits = [&] {
      h.run(1);
      host.service();
      return host.state().learning >= 0;
    };
    const auto plays = [&] {
      h.from(console, {noteOn(1, 40)});
      const bool sounds = h.voices() > 0;
      h.from(console, {noteOff(1, 40)});
      h.silent();
      return sounds;
    };
    MP_CHECK(plays(), "a key of the console plays");

    mp::ui::SplitKeyboardWindow window(p);
    window.setVisible(true);
    auto* learn = buttonOf(window, TRANS("Learn"));
    MP_CHECK(learn != nullptr, "the split's controls are learned in its window");
    if (learn == nullptr) return;
    learn->onClick();
    MP_CHECK(waits(), "one waits for its button");
    window.setVisible(false);
    MP_CHECK(!waits(), "and no longer once the window is closed");
    MP_CHECK(plays(), "the next key plays");

    window.setVisible(true);
    learn->onClick();
    MP_CHECK(waits(), "one waits again");
    p.beginLearn(mp::MidiTargetKind::Switch, 1190, false);
    MP_CHECK(!waits(), "a learn begun elsewhere takes its place");
    learn->onClick();
    MP_CHECK(!p.midiMap().learning(), "and the split's that one's");
    window.setVisible(false);
    h.run(1);
    p.cancelMidiCapture();

    mp::ui::ControllersWindow controllers(p);
    controllers.setVisible(true);
    auto* find = buttonOf(controllers, TRANS("Find on device"));
    MP_CHECK(find != nullptr, "the Controllers window finds a pad by its press");
    if (find == nullptr) return;
    find->onClick();
    controllers.setVisible(false);
    MP_CHECK(plays(), "closed, it takes no key of the next piece");
    p.cancelMidiCapture();
  }

  void locked(Hands& h) {
    auto& p = h.proc;
    auto& host = p.splitKeyboard();
    auto& lock = p.settingsLock();
    host.setKeyboardFor(Role::Lower, 701);
    mp::ui::SplitKeyboardWindow window(p);
    codesAsked();
    MP_CHECK(lock.set("1234"), "the lock is set");
    lock.close();
    if (auto* learn = buttonOf(window, TRANS("Learn"))) {
      learn->onClick();
      h.run(1);
      host.service();
      MP_CHECK(codesAsked() == 1 && host.state().learning < 0, "with the lock closed a control is not learned");
    }
    auto* lower = partOf<juce::ComboBox>(window, [](const juce::ComboBox& b) {
      return b.getNumItems() == 3 && b.getItemText(1) == "M1" && b.getText() == "M1";
    });
    MP_CHECK(lower != nullptr, "a list of the organ's manuals, on the first");
    if (lower != nullptr) {
      lower->setSelectedItemIndex(2, juce::sendNotificationSync);
      MP_CHECK(codesAsked() == 1 && host.keyboardFor(Role::Lower) == 701 && lower->getText() == "M1",
               "a manual is not changed, got " + std::to_string(host.keyboardFor(Role::Lower)));
    }
    lock.open("1234");
    lock.remove();
    codesAsked();
  }

  void handle(Hands& h) {
    auto& p = h.proc;
    auto& host = p.splitKeyboard();
    const int console = p.registerMidiDevice("Console");
    auto layout = mp::split::factoryLayout(2);
    layout.followHands = true;
    host.setEnabled(true);
    host.setLayout(layout);
    mp::ui::SplitKeyboardWindow window(p);
    window.setVisible(true);
    h.from(console, {noteOn(1, 50), noteOn(1, 78)});
    host.service();
    const int at = host.state().firstSplit;
    MP_CHECK(at == 65 && host.layout().splits[0] == 60, "the hands moved the split from 60 to " + std::to_string(at));
    // The page draws what its timer reads, which comes due late with no message
    // loop to answer the others.
    for (int i = 0; i < 20; ++i) {
      juce::Thread::sleep(50);
      juce::Timer::callPendingTimersSynchronously();
    }

    // The keys drawn: the one part of the page that is no control.
    auto* view = dynamic_cast<juce::Viewport*>(window.getContentComponent()->getChildComponent(0));
    auto* page = view != nullptr ? view->getViewedComponent() : nullptr;
    juce::Component* keys = nullptr;
    if (page != nullptr)
      for (auto* c : page->getChildren())
        if (dynamic_cast<juce::Label*>(c) == nullptr && dynamic_cast<juce::Button*>(c) == nullptr &&
            dynamic_cast<juce::ComboBox*>(c) == nullptr && dynamic_cast<juce::Slider*>(c) == nullptr)
          keys = c;
    MP_CHECK(keys != nullptr && keys->getWidth() > 200, "the keyboard is drawn");
    if (keys == nullptr) return;
    // The left edge of a white key: 52 of them from A0 up.
    const auto leftOf = [keys](int note) {
      int white = 0;
      for (int n = 21; n < note; ++n) white += juce::MidiMessage::isMidiNoteBlack(n) ? 0 : 1;
      return static_cast<float>(white * keys->getWidth()) / 52.0f;
    };
    const auto now = juce::Time::getCurrentTime();
    const auto event = [&](int note) {
      return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), {leftOf(note), 40.0f},
                              juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                              keys, keys, now, {leftOf(at), 40.0f}, now, 1, true);
    };
    keys->mouseDown(event(at));
    keys->mouseDrag(event(72));
    keys->mouseUp(event(72));
    MP_CHECK(host.layout().splits[0] == 72,
             "the split point is dragged from where it is drawn, got " + std::to_string(host.layout().splits[0]));
    h.from(console, {noteOff(1, 50), noteOff(1, 78)});
    host.setEnabled(false);
    h.run(1);
  }
};
SplitWindowTest g_splitWindow;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
