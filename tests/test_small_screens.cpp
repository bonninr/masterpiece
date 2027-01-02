// Every control within reach on a phone and on a small touch screen: a page
// or a pop-up with more on it than its window holds scrolls to the rest.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/ControllersWindow.h"
#include "../src/mp_ui/MidiEventDialog.h"
#include "../src/mp_ui/OrganSettings.h"
#include "../src/mp_ui/ScrollHost.h"
#include "../src/mp_ui/Settings.h"
#include "../src/mp_ui/StyleParts.h"
#include "../src/mp_ui/Styles.h"
#include "../src/mp_ui/TuningPanel.h"

#include <cstdio>
#include <memory>
#include <string>

using mp::test::Category;

namespace {

juce::String describe(juce::Component& c) {
  juce::String text = c.getName();
  if (auto* b = dynamic_cast<juce::Button*>(&c)) text = b->getButtonText();
  if (auto* l = dynamic_cast<juce::Label*>(&c)) text = l->getText();
  const char* kind = dynamic_cast<juce::Button*>(&c) != nullptr       ? "button"
                     : dynamic_cast<juce::Slider*>(&c) != nullptr     ? "slider"
                     : dynamic_cast<juce::ComboBox*>(&c) != nullptr   ? "list"
                     : dynamic_cast<juce::TextEditor*>(&c) != nullptr ? "editor"
                                                                      : "text";
  return juce::String(kind) + " \"" + text.substring(0, 50) + "\"";
}

bool isControl(juce::Component& c) {
  if (auto* l = dynamic_cast<juce::Label*>(&c)) return l->getText().isNotEmpty();
  return dynamic_cast<juce::Button*>(&c) != nullptr || dynamic_cast<juce::Slider*>(&c) != nullptr ||
         dynamic_cast<juce::ComboBox*>(&c) != nullptr || dynamic_cast<juce::TextEditor*>(&c) != nullptr;
}

// Adds each control in `c` with no height or width left, or outside `root`.
// What a view scrolls to is looked for on the whole of its page.
void findHidden(juce::Component& root, juce::Component& c, juce::StringArray& hidden) {
  if (auto* view = dynamic_cast<juce::Viewport*>(&c)) {
    auto* page = view->getViewedComponent();
    if (page == nullptr) return;
    if (page->getHeight() > view->getMaximumVisibleHeight() && !view->isVerticalScrollBarShown())
      hidden.add("a page " + juce::String(page->getHeight()) + " px high in " + juce::String(view->getHeight()) + " without a scroll bar");
    if (page->getWidth() > view->getMaximumVisibleWidth() && !view->isHorizontalScrollBarShown())
      hidden.add("a page " + juce::String(page->getWidth()) + " px wide in " + juce::String(view->getWidth()) + " without a scroll bar");
    findHidden(*page, *page, hidden);
    return;
  }
  for (auto* child : c.getChildren()) {
    if (!child->isVisible()) continue;
    if (isControl(*child)) {
      const auto at = root.getLocalArea(child, child->getLocalBounds());
      if (child->getHeight() < 12 || child->getWidth() < 12 || !root.getLocalBounds().expanded(2).contains(at))
        hidden.add(describe(*child) + " at " + at.toString());
      continue;
    }
    findHidden(root, *child, hidden);
  }
}

// A window on the screen for a while, so what it holds is showing.
struct OnScreen {
  explicit OnScreen(juce::Component& c) : c_(c) {
    c_.setVisible(true);
    c_.addToDesktop(0);
  }
  ~OnScreen() { c_.removeFromDesktop(); }
  juce::Component& c_;
};

juce::ToggleButton* tickNamed(juce::Component& c, const juce::String& text) {
  for (auto* child : c.getChildren()) {
    if (auto* b = dynamic_cast<juce::ToggleButton*>(child); b != nullptr && b->getButtonText() == text) return b;
    if (auto* found = tickNamed(*child, text)) return found;
  }
  return nullptr;
}

bool showsText(juce::Component& c, const juce::String& part) {
  for (auto* child : c.getChildren()) {
    if (auto* l = dynamic_cast<juce::Label*>(child); l != nullptr && l->getText().contains(part)) return true;
    if (showsText(*child, part)) return true;
  }
  return false;
}

}  // namespace

class SmallScreensTest final : public mp::test::Test {
public:
  SmallScreensTest() : Test("functional.ui.small-screens", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    mp::MasterpieceProcessor proc;
    proc.setSimpleMode(false, false);
    proc.remoteStatus = [] { return juce::String("http://127.0.0.1:8080/"); };
    juce::AudioDeviceManager devices;
    juce::StringArray hidden;
    const auto look = [&hidden](juce::Component& window, const juce::String& where) {
      juce::StringArray here;
      findHidden(window, window, here);
      for (const auto& line : here) hidden.add(where + ": " + line);
    };
    // A phone on its side, and a touch screen of 800 by 480 less a title bar.
    for (const auto screen : {juce::Point<int>(780, 340), juce::Point<int>(800, 440)}) {
      const juce::String size = " at " + juce::String(screen.x) + " x " + juce::String(screen.y);
      const auto pagesOf = [&](auto& window, const juce::String& name) {
        window.setSize(screen.x, screen.y);
        for (const auto& page : window.pages()) {
          window.showTab(page);
          look(window, name + " > " + page + size);
        }
      };
      {
        mp::ui::SettingsWindow settings(proc, &devices);
        MP_CHECK(settings.pages().contains("Remote control"), "with the remote control's page");
        pagesOf(settings, "Settings");
      }
      {
        mp::ui::OrganSettingsWindow organ(proc, {}, &devices);
        pagesOf(organ, "Organ settings");
      }
      for (const auto kind : {mp::MidiTargetKind::Switch, mp::MidiTargetKind::PlayerGeneral, mp::MidiTargetKind::ContinuousControl}) {
        auto window = mp::ui::MidiEventDialog::makeContent(proc, kind, 1);
        window->setSize(screen.x, screen.y);
        look(*window, "MIDI window " + juce::String(static_cast<int>(kind)) + size);
      }
      {
        mp::ui::ControllersWindow controllers(proc);
        auto* page = controllers.getContentComponent();
        MP_CHECK(page != nullptr, "the Controllers window has its page");
        page->setSize(screen.x, screen.y);
        look(controllers, "Controllers" + size);
      }
      {
        auto tuning = mp::ui::fitted(std::make_unique<mp::ui::TuningPanel>(proc), {screen.x - 40, screen.y - 40});
        MP_CHECK(tuning->getHeight() == screen.y - 40, "the Tuning window ends at the screen's edge");
        look(*tuning, "Tuning" + size);
      }
    }
    MP_CHECK(hidden.isEmpty(), "out of reach:\n         " + hidden.joinIntoString("\n         ").toStdString());
  }
};
static SmallScreensTest g_smallScreens;

// Where the screen has room a panel stays as it is, and the settings windows
// open without a scroll bar on the pages that had none.
class RoomyScreenTest final : public mp::test::Test {
public:
  RoomyScreenTest() : Test("functional.ui.small-screens-room", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    auto panel = std::make_unique<juce::Component>();
    panel->setSize(580, 452);
    auto* itself = panel.get();
    auto whole = mp::ui::fitted(std::move(panel), {1880, 1000});
    MP_CHECK(whole.get() == itself, "a panel that fits is shown as it is");
    auto narrow = mp::ui::fitted(std::move(whole), {350, 700});
    MP_CHECK(narrow.get() != itself && narrow->getWidth() == 350, "one too wide goes in a view as wide as the screen");
    MP_CHECK(itself->getWidth() == 580 && itself->getHeight() == 452, "and keeps its size there");

    mp::MasterpieceProcessor proc;
    proc.setSimpleMode(false, false);
    const auto scrolls = [](juce::Component& window, const auto& self) -> std::string {
      for (auto* child : window.getChildren()) {
        if (!child->isVisible()) continue;
        if (auto* page = dynamic_cast<mp::ui::ScrollHost*>(child); page != nullptr && page->getVerticalScrollBar().isVisible())
          return std::to_string(page->getViewedComponent()->getHeight()) + " px in " + std::to_string(page->getHeight());
        if (const auto inside = self(*child, self); !inside.empty()) return inside;
      }
      return {};
    };
    mp::ui::SettingsWindow settings(proc, nullptr);
    for (const auto* page : {"EQ for all organs", "Console display"}) {
      settings.showTab(page);
      const auto more = scrolls(settings, scrolls);
      MP_CHECK(more.empty(), std::string(page) + " fits the window as it opens: " + more);
    }
    mp::ui::OrganSettingsWindow organ(proc, {});
    for (const auto* page : {"Organ EQ", "Voicing"}) {
      organ.showTab(page);
      const auto more = scrolls(organ, scrolls);
      MP_CHECK(more.empty(), std::string(page) + " fits the window as it opens: " + more);
    }
  }
};
static RoomyScreenTest g_roomyScreen;

// A page does its work while it is in sight, whatever frames and tabs hold it:
// Diagnostics follows its figures, and the voicing test note ends with the page.
class PageInSightTest final : public mp::test::Test {
public:
  PageInSightTest() : Test("functional.ui.page-in-sight", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    mp::MasterpieceProcessor proc;
    proc.setSimpleMode(false, false);
    {
      mp::ui::SettingsWindow settings(proc, nullptr);
      const OnScreen shown(settings);
      settings.showTab("General");
      MP_CHECK(!showsText(settings, "Disk streaming"), "no figures before the page opens");
      settings.showTab("Diagnostics");
      MP_CHECK(showsText(settings, "Disk streaming") && showsText(settings, "Latency"), "Diagnostics shows its figures");
    }
    mp::ui::OrganSettingsWindow organ(proc, {});
    const OnScreen shown(organ);
    organ.showTab("Voicing");
    auto* test = tickNamed(organ, "Test note");
    MP_CHECK(test != nullptr, "the Voicing page has its test note");
    for (const auto* next : {"Levels", "Realism"}) {
      organ.showTab("Voicing");
      test->setToggleState(true, juce::sendNotificationSync);
      MP_CHECK(test->getToggleState(), "the test note is on");
      organ.showTab(next);
      MP_CHECK(!test->getToggleState(), std::string("on ") + next + " the keys play the organ again");
    }
  }
};
static PageInSightTest g_pageInSight;

// A finger on a fader moves the fader, and beside it the page.
class FingerOnFaderTest final : public mp::test::Test {
public:
  FingerOnFaderTest() : Test("functional.ui.finger-on-fader", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    mp::ui::applyStyle(mp::ui::StyleParts{}, {});
    struct Style {
      ~Style() { mp::ui::releaseStyle(); }
    } style;
    juce::Component page;
    page.setSize(300, 900);
    juce::Slider fader(juce::Slider::LinearVertical, juce::Slider::NoTextBox);
    fader.setRange(0.0, 100.0);
    fader.setSliderSnapsToMousePosition(false);
    fader.setValue(50.0, juce::dontSendNotification);
    fader.setBounds(20, 20, 60, 260);
    page.addAndMakeVisible(fader);
    mp::ui::ScrollHost view(page, 900);
    view.setSize(300, 300);
    view.setOpaque(true);  // as the program's windows: a touch goes through the clear parts of others
    view.setAlwaysOnTop(true);
    const OnScreen shown(view);
    MP_CHECK(fader.getViewportIgnoreDragFlag(), "the page leaves a finger on the fader alone");
    auto* peer = view.getPeer();
    MP_CHECK(peer != nullptr, "the page is on the screen");
    const auto finger = [&](juce::Point<float> at, bool down) {
      peer->handleMouseEvent(juce::MouseInputSource::InputSourceType::touch, at,
                             down ? juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier) : juce::ModifierKeys(), 1.0f,
                             0.0f, juce::Time::currentTimeMillis());
    };
    // Without a screen, or behind another window, no touch comes this far: the
    // check above says it alone then.
    const auto reaches = [&](juce::Point<float> at, const juce::Component& c) {
      finger(at, false);
      for (const auto& source : juce::Desktop::getInstance().getMouseSources())
        if (source.isTouch() && source.getComponentUnderMouse() == &c) return true;
      return false;
    };
    if (!reaches({50.0f, 200.0f}, fader) || !reaches({200.0f, 200.0f}, page)) {
      std::puts("        no touch reaches this window: its drags are left out");
      return;
    }
    // As a touch screen reports it: the finger's place, the press, the way.
    const auto drag = [&](float x) {
      finger({x, 200.0f}, false);
      finger({x, 200.0f}, true);
      for (float y = 190.0f; y >= 100.0f; y -= 10.0f) finger({x, y}, true);
      finger({x, 100.0f}, false);
    };
    drag(50.0f);
    MP_CHECK(fader.getValue() > 75.0, "the fader follows the finger: " + std::to_string(fader.getValue()));
    MP_CHECK(view.getViewPositionY() == 0, "the page stands still: " + std::to_string(view.getViewPositionY()));
    const double set = fader.getValue();
    drag(200.0f);
    MP_CHECK(view.getViewPositionY() > 50, "beside the fader the page moves: " + std::to_string(view.getViewPositionY()));
    MP_CHECK(fader.getValue() == set, "and the fader stands still");
  }
};
static FingerOnFaderTest g_fingerOnFader;

#endif  // MP_TEST_HAS_AUDIO
