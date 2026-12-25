// Every checkbox on Organ settings > Loading starts at the panel's left edge
// (#565). "Program couplers" (now "Extra couplers") sat in the drop-down column, and "Hold samples
// compressed" and "Real-time render threads" in the right half of rows they
// shared, so a player reading down the tab missed all three.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/ReleaseTailSlider.h"
#include "../src/mp_ui/Settings.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using mp::test::Category;

class ReleaseTailLengthTest final : public mp::test::Test {
public:
  ReleaseTailLengthTest() : Test("functional.ui.release-tail-length", Category::Functional) {}
  static mp::ui::ReleaseTailSlider* sliderOf(juce::Component& panel) {
    for (auto* child : panel.getChildren())
      if (auto* s = dynamic_cast<mp::ui::ReleaseTailSlider*>(child)) return s;
    return nullptr;
  }
  void run() override {
    juce::MessageManager::getInstance();
    using S = mp::ui::ReleaseTailSlider;
    mp::MasterpieceProcessor proc;
    proc.setSimpleMode(false, false);
    MP_CHECK(proc.releaseTailMs() == 0, "every release plays to its end unless set");
    {
      mp::ui::EnginePanel panel(proc);
      panel.setSize(770, 1350);
      auto* s = sliderOf(panel);
      MP_CHECK(s != nullptr && s->isVisible(), "the Loading tab has the slider");
      if (s == nullptr) return;
      MP_CHECK(s->ms() == 0 && s->getTextFromValue(s->getValue()) == "Max", "it starts at Max");
      for (const auto& [text, ms] : std::vector<std::pair<const char*, int>>{
               {"1234", 1234}, {"800 ms", 800}, {"2.5 s", 2500}, {"2,5 s", 2500}, {"5000", 5000},
               {"9 s", 5000}, {"3", 3000}, {"20", 50}, {"3 ms", 50}, {"max", 0}, {"137ms", 137}}) {
        s->setValue(s->getValueFromText(text), juce::sendNotificationSync);
        MP_CHECK(proc.releaseTailMs() == ms, std::string("\"") + text + "\" plays " +
                                                 std::to_string(proc.releaseTailMs()) + " ms, wanted " +
                                                 std::to_string(ms));
      }
      s->setValue(s->getValueFromText("abc"), juce::sendNotificationSync);
      MP_CHECK(proc.releaseTailMs() == 137, "letters alone change nothing");
      // Its slot runs from end to end, and a drag moves the cap as far as the pointer.
      panel.createComponentSnapshot(panel.getLocalBounds());
      const int travel = juce::roundToInt(s->getPositionOfValue(S::kWhole) - s->getPositionOfValue(S::kShortest));
      MP_CHECK(travel > 200 && s->getMouseDragSensitivity() == travel,
               "the fader's travel is " + std::to_string(travel) + " pixels, a drag's " +
                   std::to_string(s->getMouseDragSensitivity()));
    }
    // A window opened later shows the length in use, to the millisecond.
    mp::ui::EnginePanel again(proc);
    auto* s = sliderOf(again);
    MP_CHECK(s != nullptr && s->ms() == 137, "the length is shown as set");
    // Equal travel for each doubling, and the way back is the same.
    const double a = S::travelOf(200) - S::travelOf(100), b = S::travelOf(4000) - S::travelOf(2000);
    MP_CHECK(std::abs(a - b) < 1e-9, "100 to 200 ms takes as much travel as 2 to 4 s");
    for (double v : {50.0, 100.0, 777.0, 5000.0, S::kWhole})
      MP_CHECK(std::abs(S::valueAt(S::travelOf(v)) - v) < 1e-6, "the travel leads back to " + std::to_string(v));
    proc.setReleaseTailMs(5000);
    MP_CHECK(proc.releaseTailMs() == 5000, "the engine takes 5 s");
  }
};
static ReleaseTailLengthTest g_releaseTailLength;

class LoadingLayoutTest final : public mp::test::Test {
public:
  LoadingLayoutTest() : Test("functional.ui.loading-layout", Category::Functional) {}

  // The visible drop-down holding "Custom": 1 when it can be chosen, 0 when
  // greyed, -1 when there is none.
  static int customState(juce::Component& panel) {
    for (auto* child : panel.getChildren()) {
      auto* box = dynamic_cast<juce::ComboBox*>(child);
      if (box == nullptr || !box->isVisible()) continue;
      for (int i = 0; i < box->getNumItems(); ++i)
        if (box->getItemText(i) == "Custom") return box->isItemEnabled(box->getItemId(i)) ? 1 : 0;
    }
    return -1;
  }

  void run() override {
    juce::MessageManager::getInstance();
    mp::MasterpieceProcessor proc;
    // Simple mode first: the Memory and Sound lists, and two switches.
    proc.setSimpleMode(true, false);
    {
      mp::ui::EnginePanel simple(proc);
      simple.setSize(770, 1350);
      int ticks = 0;
      bool quality = false;
      for (auto* child : simple.getChildren()) {
        if (!child->isVisible()) continue;
        if (dynamic_cast<juce::ToggleButton*>(child) != nullptr) ++ticks;
        if (auto* label = dynamic_cast<juce::Label*>(child); label != nullptr && label->getText() == "Memory")
          quality = true;
      }
      MP_CHECK(quality, "Simple mode shows the Memory presets");
      MP_CHECK(ticks == 2, "and Releases from disk and Short releases: " + std::to_string(ticks) + " shown");
      // Custom stands for the controls Simple mode hides: there it is shown
      // but cannot be chosen (#636).
      mp::ui::EnginePanel performance(proc, mp::ui::EnginePanel::Part::Performance);
      for (auto* panel : {static_cast<juce::Component*>(&simple), static_cast<juce::Component*>(&performance)})
        MP_CHECK(customState(*panel) == 0, "Simple mode: Custom is listed and greyed");
    }
    proc.setSimpleMode(false, false);
    {
      mp::ui::EnginePanel organ(proc), performance(proc, mp::ui::EnginePanel::Part::Performance);
      MP_CHECK(customState(organ) == 1, "Advanced mode: Memory's Custom can be chosen");
      MP_CHECK(customState(performance) == 1, "Advanced mode: Performance's Custom can be chosen");
    }
    mp::ui::EnginePanel panel(proc);
    // The width of the Organ settings window and the height its Loading tab
    // gives the panel (OrganSettings.h).
    panel.setSize(770, 1350);

    std::vector<juce::Component*> shown;
    int left = -1, boxes = 0, indented = 0;
    bool compressed = false;
    for (auto* child : panel.getChildren())
      if (child->isVisible() && dynamic_cast<juce::ToggleButton*>(child) != nullptr)
        left = left < 0 ? child->getX() : std::min(left, child->getX());
    // The settings the quality preset changes sit one step in, under it
    // (#634); every other checkbox at the left edge.
    constexpr int kIndent = 20;
    for (auto* child : panel.getChildren()) {
      if (!child->isVisible()) continue;
      shown.push_back(child);
      auto* box = dynamic_cast<juce::ToggleButton*>(child);
      if (box == nullptr) continue;
      ++boxes;
      const std::string text = box->getButtonText().toStdString();
      if (box->getX() == left + kIndent) ++indented;
      // The top boxes run in two columns where the tab is wide enough (#845).
      const bool secondColumn = box->getX() >= panel.getWidth() / 2 - 12;
      MP_CHECK(secondColumn || box->getX() == left || box->getX() == left + kIndent,
               "\"" + text + "\" starts at x " + std::to_string(box->getX()) + ", the checkboxes at " +
                   std::to_string(left) + " or one step in");
      if (text == "Compression in memory") compressed = true;
    }
    MP_CHECK(indented > 0 && indented < boxes, "some checkboxes sit under the preset, the rest at the edge");
    MP_CHECK(boxes >= 10, "the Loading tab has its checkboxes");
    MP_CHECK(compressed, "Compression in memory is on the tab");

    // Rows were added: nothing runs into its neighbour or under the buttons.
    for (size_t i = 0; i < shown.size(); ++i)
      for (size_t j = i + 1; j < shown.size(); ++j) {
        const auto a = shown[i]->getBounds(), b = shown[j]->getBounds();
        if (a.isEmpty() || b.isEmpty()) continue;
        MP_CHECK(!a.intersects(b), "\"" + shown[i]->getName().toStdString() + "\" at " +
                                       a.toString().toStdString() + " overlaps \"" +
                                       shown[j]->getName().toStdString() + "\" at " +
                                       b.toString().toStdString());
      }

    // A wide window: the choices of streaming and of compression sit just
    // past their box's text, in sight, and Short releases under both (#1580).
    panel.setSize(1600, 1350);
    {
      int shortY = -1, lastChoicesY = -1;
      for (auto* child : panel.getChildren()) {
        auto* box = dynamic_cast<juce::ToggleButton*>(child);
        if (box == nullptr || !box->isVisible()) continue;
        const std::string text = box->getButtonText().toStdString();
        if (text == "Short releases") shortY = box->getY();
        if (text != "Releases from disk" && text != "Compression in memory") continue;
        juce::Component* choices = nullptr;
        for (auto* other : panel.getChildren())
          if (dynamic_cast<juce::ComboBox*>(other) != nullptr && other->isVisible() &&
              std::abs(other->getBounds().getCentreY() - box->getBounds().getCentreY()) < 4)
            choices = other;
        MP_CHECK(choices != nullptr, "\"" + text + "\" has its choices on its row");
        if (choices == nullptr) continue;
        lastChoicesY = std::max(lastChoicesY, choices->getY());
        MP_CHECK(choices->getX() >= box->getRight() && choices->getX() - box->getRight() <= 8,
                 "\"" + text + "\": its choices start at x " + std::to_string(choices->getX()) +
                     ", just past the box ending at " + std::to_string(box->getRight()));
        MP_CHECK(choices->getRight() < 700, "\"" + text + "\": its choices sit in the window's left half, at " +
                                                std::to_string(choices->getRight()));
      }
      MP_CHECK(shortY > lastChoicesY, "Short releases sits under the streaming and compression rows");
    }
    panel.setSize(770, 1350);

    // Shorter than its rows, as on a small screen: every row keeps its
    // height, and the panel asks for the room they need, so the tab scrolls
    // to all of them (the Loading tab on a Mac, D565).
    const int needed = panel.contentHeight();
    panel.setSize(770, 400);
    MP_CHECK(panel.contentHeight() == needed, "a short panel asks for " + std::to_string(needed) +
                                                  " pixels as a tall one does, got " +
                                                  std::to_string(panel.contentHeight()));
    MP_CHECK(needed > 400, "the Loading tab's rows need more than 400 pixels");
    for (auto* child : panel.getChildren())
      if (child->isVisible() && dynamic_cast<juce::ComboBox*>(child) != nullptr)
        MP_CHECK(child->getHeight() > 0, "\"" + child->getName().toStdString() + "\" keeps its height in a short panel");

    // Extra couplers is this organ's own: on Organ settings > Loading.
    {
      mp::ui::EnginePanel organ(proc, mp::ui::EnginePanel::Part::Organ);
      organ.setSize(770, 600);
      bool couplers = false;
      for (auto* child : organ.getChildren())
        if (auto* box = dynamic_cast<juce::ToggleButton*>(child); box != nullptr && box->isVisible()) {
          couplers = couplers || box->getButtonText() == "Extra couplers";
          MP_CHECK(box->getX() == left, "\"" + box->getButtonText().toStdString() + "\" starts at the left edge");
        }
      MP_CHECK(couplers, "Extra couplers is on the organ's Loading page");
    }

    // Revert changes stays in sight under the scrolling rows, whatever
    // the scroll (#1394): they were at the end of the page.
    mp::ui::ScrollHost scroll(panel, 0, [&panel] { return panel.contentHeight(); });
    mp::ui::FooterHost tab(scroll, panel.footer(), mp::ui::EnginePanel::kFooterHeight);
    tab.setSize(770, 400);
    int buttons = 0;
    for (const int y : {0, 100000}) {
      scroll.setViewPosition(0, y);
      for (auto* b : panel.footer().getChildren()) {
        if (!b->isVisible()) continue;
        ++buttons;
        const auto at = tab.getLocalArea(b, b->getLocalBounds());
        MP_CHECK(tab.getLocalBounds().contains(at) && !scroll.getBounds().intersects(at),
                 "\"" + dynamic_cast<juce::Button*>(b)->getButtonText().toStdString() + "\" in sight at " +
                     at.toString().toStdString());
      }
    }
    MP_CHECK(buttons == 2, "Revert changes, at the top and at the end of the scroll");
    MP_CHECK(scroll.getViewedComponent()->getHeight() > scroll.getHeight(), "the rows still scroll");
  }
};
static LoadingLayoutTest g_loadingLayout;

#endif  // MP_TEST_HAS_AUDIO
