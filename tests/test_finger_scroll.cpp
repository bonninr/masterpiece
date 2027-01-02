// A finger that scrolls a page presses nothing on it: no button, no stop of a
// panel or of the stop list, no tick of the stops to load, no organ of the
// Open window. A tap still does, also one that slides a little. Held still, a
// finger takes an organ of the list along.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_ui/Mobile.h"
#include "../src/mp_ui/OpenWindow.h"
#include "../src/mp_ui/OrganSettings.h"
#include "../src/mp_ui/Panels.h"
#include "../src/mp_ui/ScrollHost.h"
#include "../src/mp_ui/Ui.h"

#include <cstdio>
#include <string>

namespace {

using mp::test::Category;
using mp::test::Hands;
using mp::test::SmallOrgan;

// One finger on a window, as a touch screen reports it.
class Finger {
public:
  explicit Finger(juce::Component& window) : window_(window) {
    window.setOpaque(true);  // a touch goes through the clear parts of a window
    window.setAlwaysOnTop(true);
    window.setVisible(true);
    window.addToDesktop(0);
  }
  ~Finger() { window_.removeFromDesktop(); }
  // Whether it arrives at `c`: not without a screen, nor behind another window.
  bool reaches(juce::Component& c) {
    send(middleOf(c), false);
    for (const auto& s : juce::Desktop::getInstance().getMouseSources())
      for (auto* at = s.isTouch() ? s.getComponentUnderMouse() : nullptr; at != nullptr; at = at->getParentComponent())
        if (at == &c) return true;
    std::puts("        no touch reaches this window: the rest is left out");
    return false;
  }
  void press(juce::Component& c) {
    from_ = at_ = middleOf(c);
    send(at_, false);
    send(at_, true);
  }
  void move(juce::Point<int> by) {
    at_ = from_ + by;
    send(at_, true);
  }
  void lift() { send(at_, false); }
  // Down on the middle of `c`, as far as `by` in so many steps, and up.
  void swipe(juce::Component& c, juce::Point<int> by, int steps = 10) {
    press(c);
    for (int i = 1; i <= steps; ++i) move({by.x * i / steps, by.y * i / steps});
    lift();
  }
  void tap(juce::Component& c) {
    press(c);
    lift();
  }

private:
  juce::Point<int> middleOf(juce::Component& c) const {
    return window_.getLocalPoint(&c, c.getLocalBounds().getCentre());
  }
  void send(juce::Point<int> at, bool down) {
    if (auto* peer = window_.getPeer())
      peer->handleMouseEvent(juce::MouseInputSource::InputSourceType::touch, at.toFloat(),
                             down ? juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier) : juce::ModifierKeys(),
                             1.0f, 0.0f, juce::Time::currentTimeMillis());
  }
  juce::Component& window_;
  juce::Point<int> from_, at_;
};

template <class T>
T* find(juce::Component& in, const juce::String& text) {
  for (auto* child : in.getChildren()) {
    if (auto* t = dynamic_cast<T*>(child))
      if constexpr (std::is_same_v<T, juce::Label>) {
        if (t->getText().startsWith(text)) return t;
      } else if (t->getButtonText() == text) {
        return t;
      }
    if (auto* t = find<T>(*child, text)) return t;
  }
  return nullptr;
}

class ScrollButtonsTest final : public mp::test::Test {
public:
  ScrollButtonsTest() : Test("functional.ui.finger-scroll.buttons", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    mp::MasterpieceProcessor proc;
    mp::ui::MasterpieceEditor editor(proc);  // what it says of a finger holds in every window
    juce::Component page;
    juce::ToggleButton tick("a tick");
    juce::TextButton button("a button");
    int clicks = 0;
    button.onClick = [&clicks] { ++clicks; };
    tick.setBounds(20, 240, 200, 40);
    button.setBounds(20, 300, 200, 40);
    page.addAndMakeVisible(tick);
    page.addAndMakeVisible(button);
    page.setSize(300, 800);
    mp::ui::ScrollHost view(page, 800);
    view.setSize(300, 400);
    Finger finger(view);
    if (!finger.reaches(tick)) return;
    const auto scrolled = [&view] {
      const bool moved = view.getViewPositionY() > 50;
      view.setViewPosition(0, 0);
      return moved;
    };

    finger.swipe(tick, {0, -150});
    MP_CHECK(scrolled() && !tick.getToggleState(), "the page follows the finger, and the tick under it stays as it was");
    finger.swipe(button, {0, -150}, 1);
    MP_CHECK(scrolled() && clicks == 0, "a flick presses no button");
    finger.press(button);
    finger.move({0, -150});
    finger.move({0, -2});
    finger.lift();
    view.setViewPosition(0, 0);
    MP_CHECK(clicks == 0, "nor does a finger that comes back to it");

    finger.tap(tick);
    finger.tap(button);
    MP_CHECK(tick.getToggleState() && clicks == 1, "a tap presses them");
    finger.swipe(button, {30, 4});
    MP_CHECK(clicks == 2, "also one that slides sideways, where the page does not go");
    view.setSize(300, 800);
    finger.swipe(button, {0, 14});
    MP_CHECK(clicks == 3, "and one that slides down on a page that is all in view");
  }
};
ScrollButtonsTest g_scrollButtons;

class ScrollPanelTest final : public mp::test::Test {
public:
  ScrollPanelTest() : Test("functional.ui.finger-scroll.panel", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan organ("mp-finger-panel", 3, 7176);
    Hands h(organ.odf);
    mp::ui::PanelView view(h.proc, 0, {});
    view.setTouchInput(true);
    view.setScaleForTest(200);
    view.setSize(420, 260);
    auto* cell = view.cellForTest(0);
    auto* page = cell->findParentComponentOfClass<juce::Viewport>();
    MP_CHECK(page->canScrollHorizontally(), "the panel is wider than its window");
    Finger finger(view);
    if (!finger.reaches(*cell)) return;
    const auto drawn = [&h] {
      h.run(1);
      return h.proc.stopEngaged(901);
    };
    MP_CHECK(drawn(), "its first stop is drawn");
    finger.swipe(*cell, {-100, 0});
    MP_CHECK(page->getViewPositionX() > 50 && drawn(), "the panel follows the finger, and the stop under it stays drawn");
    page->setViewPosition(0, 0);
    finger.tap(*cell);
    MP_CHECK(!drawn(), "a tap retires it");
  }
};
ScrollPanelTest g_scrollPanel;

class ScrollStopListTest final : public mp::test::Test {
public:
  ScrollStopListTest() : Test("functional.ui.finger-scroll.stop-list", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan organ("mp-finger-list", 3, 7177);
    Hands h(organ.odf);
    mp::ui::StopJamb jamb(h.proc);
    jamb.setSize(200, jamb.heightFor(200));
    juce::Viewport view;
    view.setViewedComponent(&jamb, false);
    view.setSize(212, jamb.getHeight() * 2 / 3);
    auto& second = *jamb.stopButtonAt(1);
    Finger finger(view);
    if (!finger.reaches(second)) return;
    const auto drawn = [&h] {
      h.run(1);
      std::string out;
      for (const int s : {901, 902, 903})
        if (h.proc.stopEngaged(s)) out += " " + std::to_string(s);
      return out;
    };
    for (const int steps : {10, 1}) {
      finger.swipe(second, {0, -50}, steps);
      MP_CHECK(view.getViewPositionY() > 20, "the list follows the finger");
      MP_CHECK(drawn() == " 901 902 903", "and the stops on its way stay as they were:" + drawn());
      view.setViewPosition(0, 0);
    }
    finger.tap(second);
    MP_CHECK(drawn() == " 901 903", "a tap retires one:" + drawn());
  }
};
ScrollStopListTest g_scrollStopList;

class ScrollStopsPageTest final : public mp::test::Test {
public:
  ScrollStopsPageTest() : Test("functional.ui.finger-scroll.stops-page", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan organ("mp-finger-stops", 3, 7178);
    Hands h(organ.odf);
    auto& p = h.proc;
    mp::ui::StopsLoadPanel page(p, {});
    page.setSize(700, 260);
    auto* tick = find<juce::ToggleButton>(page, "S901");
    auto* heading = find<juce::Label>(page, "D1");
    MP_CHECK(tick != nullptr && heading != nullptr, "the page lists the stop under its division");
    auto* list = tick->findParentComponentOfClass<juce::Viewport>();
    MP_CHECK(list->canScrollVertically(), "the list is longer than its window");
    Finger finger(page);
    if (!finger.reaches(*tick)) return;
    for (juce::Component* on : {static_cast<juce::Component*>(tick), static_cast<juce::Component*>(heading)}) {
      finger.swipe(*on, {0, -60});
      MP_CHECK(list->getViewPositionY() > 20, "the list follows the finger");
      MP_CHECK(tick->getToggleState() && p.excludedStops().empty(), "and no stop is left out of the next load");
      list->setViewPosition(0, 0);
    }
    finger.tap(*heading);
    MP_CHECK(p.excludedStops() == std::set<mp::Id>{901}, "a tap on the division leaves its stop out");
    finger.tap(*tick);
    MP_CHECK(p.excludedStops().empty(), "and a tap on the stop takes it in again");
  }
};
ScrollStopsPageTest g_scrollStopsPage;

class ScrollOpenTest final : public mp::test::Test {
public:
  ScrollOpenTest() : Test("functional.ui.finger-scroll.open", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-finger-open");
    root.deleteRecursively();
    root.createDirectory();
    {
      mp::MasterpieceProcessor proc;
      auto& bank = proc.favourites().organs;
      for (int i = 1; i <= 20; ++i) {
        const auto file = root.getChildFile("organ" + juce::String(i) + ".organ");
        file.replaceWithText("[Organ]\n");
        mp::Favourite f;
        f.name = std::to_string(i);
        f.target = file.getFullPathName().toStdString();
        bank.set(i, f);
      }
      proc.saveFavourites();
      // The names in slot order.
      const auto order = [&bank] {
        std::string out;
        for (const int slot : bank.used()) out += " " + bank.at(slot).name;
        return out;
      };
      const auto before = order();
      juce::File opened;
      for (const auto sort : {mp::FavouriteSort::MostUsed, mp::FavouriteSort::Slot}) {
        proc.setFavouriteSort(sort);
        mp::ui::OpenPanel panel(proc, [&opened](const juce::File& f) { opened = f; }, [] {});
        panel.setSize(680, 300);
        juce::Viewport* list = nullptr;
        for (auto* child : panel.getChildren())
          if (auto* v = dynamic_cast<juce::Viewport*>(child)) list = v;
        MP_CHECK(list != nullptr && list->canScrollVertically(), "the list is longer than its window");
        const auto row = [list](int place) -> juce::Component& {
          auto* rows = list->getViewedComponent();
          for (auto* r : rows->getChildren())
            if (r->getY() == place * r->getHeight()) return *r;
          MP_CHECK(false, "a row at place " + std::to_string(place));
          return *rows;
        };
        Finger finger(panel);
        if (!finger.reaches(row(1))) break;

        finger.swipe(row(1), {0, -60});
        MP_CHECK(list->getViewPositionY() > 20, "the list follows the finger");
        MP_CHECK(opened == juce::File(), "and no organ opens: " + opened.getFileName().toStdString());
        list->setViewPosition(0, 0);
        finger.swipe(row(1), {0, 100});
        MP_CHECK(opened == juce::File() && order() == before, "pulled at its top, every organ keeps its place:" + order());

        if (sort == mp::FavouriteSort::Slot) {
          // Held still, the finger takes the row, and the list stands still.
          list->setViewPosition(0, 2 * row(0).getHeight());
          auto& fourth = row(3);
          auto* held = dynamic_cast<mp::ui::LongPressHolder*>(&fourth);
          MP_CHECK(held != nullptr, "a row can be held");
          finger.press(fourth);
          MP_CHECK(held->longPress().waiting(), "a finger that rests on it");
          held->longPress().fire();
          const int at = list->getViewPositionY();
          for (int y = -5; y >= -fourth.getHeight(); y -= 5) finger.move({0, y});
          MP_CHECK(list->getViewPositionY() == at, "moves the row alone");
          finger.lift();
          MP_CHECK(order().rfind(" 1 2 4 3 5", 0) == 0, "up one place:" + order());
          MP_CHECK(opened == juce::File(), "and opens nothing");
        }
        list->setViewPosition(0, 0);
        finger.tap(row(1));
        MP_CHECK(opened.getFileName() == "organ2.organ", "a tap opens it: " + opened.getFileName().toStdString());
        opened = juce::File();
      }
    }
    root.deleteRecursively();
  }
};
ScrollOpenTest g_scrollOpen;

}  // namespace

#endif
