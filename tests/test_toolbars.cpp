// The optional toolbars (#1746): the setup reads back as it was written,
// drops what it does not know, and the toolbars take their room from the
// window's edges without overlapping.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"

#include "../src/mp_ui/Toolbars.h"

#include <string>

using mp::test::Category;
using mp::ui::ToolbarEdge;

namespace {

class ToolbarSetupRoundTripTest final : public mp::test::Test {
public:
  ToolbarSetupRoundTripTest() : Test("functional.ui.toolbar-setup-round-trip", Category::Functional) {}

  void run() override {
    const auto defaults = mp::ui::defaultToolbarSetup();
    MP_CHECK(defaults.bars.size() == mp::ui::toolbarCatalog().size(), "one entry per toolbar of the catalogue");
    for (const auto& b : defaults.bars) MP_CHECK(!b.shown, "every toolbar starts hidden: " + b.key);
    MP_CHECK(mp::ui::readToolbarSetup("") == defaults, "no setting reads as the defaults");

    auto setup = defaults;
    auto* perf = setup.find("perf");
    auto* midi = setup.find("midi");
    auto* comb = setup.find("comb");
    MP_CHECK(perf != nullptr && midi != nullptr && comb != nullptr, "the catalogue holds perf, midi and comb");
    if (perf == nullptr || midi == nullptr || comb == nullptr) return;
    perf->shown = true;
    perf->items = {"voices", "load"};
    midi->shown = true;
    midi->edge = ToolbarEdge::Right;
    comb->edge = ToolbarEdge::Bottom;
    comb->items.clear();
    const auto text = mp::ui::writeToolbarSetup(setup);
    MP_CHECK(mp::ui::readToolbarSetup(text) == setup, "the setup reads back as written: " + text);

    // Unknown toolbars and items, duplicates and a bad field go; the rest
    // stays.
    const auto odd = mp::ui::readToolbarSetup("perf:1:left:voices,bogus,voices,load;nosuch:1:top:x;midi:1:top");
    const auto* p = odd.find("perf");
    MP_CHECK(p != nullptr && p->shown && p->edge == ToolbarEdge::Left, "perf shown at the left");
    MP_CHECK(p != nullptr && p->items == (std::vector<std::string>{"voices", "load"}),
             "unknown and repeated items dropped, the order kept");
    MP_CHECK(odd.bars.size() == defaults.bars.size(), "an unknown toolbar adds nothing");
    const auto* m = odd.find("midi");
    MP_CHECK(m != nullptr && !m->shown, "a line with a missing field keeps the defaults");
  }
};
static ToolbarSetupRoundTripTest g_toolbarSetupRoundTrip;

class ToolbarLayoutTest final : public mp::test::Test {
public:
  ToolbarLayoutTest() : Test("functional.ui.toolbar-layout", Category::Functional) {}

  void run() override {
    const juce::Rectangle<int> window(0, 36, 1200, 700);
    auto area = window;
    using mp::ui::kToolbarRowHeight;
    using mp::ui::ToolbarFit;
    const int R = kToolbarRowHeight;
    // Two rows that fit side by side at the top, one that wraps, a bottom
    // one, a left and a right column.
    const std::vector<ToolbarFit> fits{{ToolbarEdge::Top, 500, R},   {ToolbarEdge::Left, 200, 100},
                                       {ToolbarEdge::Bottom, 400, R}, {ToolbarEdge::Top, 600, R},
                                       {ToolbarEdge::Right, 150, 80}, {ToolbarEdge::Top, 300, R},
                                       {ToolbarEdge::Left, 120, 90}};
    const auto r = mp::ui::layoutToolbars(area, fits);
    MP_CHECK(r.size() == fits.size(), "one place per toolbar");
    MP_CHECK(r[0] == juce::Rectangle<int>(0, 36, 500, R), "the first top toolbar at its own width");
    MP_CHECK(r[3] == juce::Rectangle<int>(500, 36, 600, R), "the second beside it");
    MP_CHECK(r[5] == juce::Rectangle<int>(0, 36 + R, 300, R), "the third, too wide for the room left, on a new row");
    MP_CHECK(r[2] == juce::Rectangle<int>(0, 736 - R, 400, R), "the bottom toolbar along the bottom edge");
    const int top = 36 + 2 * R, height = 700 - 3 * R;
    MP_CHECK(r[1] == juce::Rectangle<int>(0, top, 100, 200), "the left column under the rows, as wide as its widest");
    MP_CHECK(r[6] == juce::Rectangle<int>(0, top + 200, 100, 120), "the second left toolbar under the first");
    MP_CHECK(r[4] == juce::Rectangle<int>(1200 - 80, top, 80, 150), "the right column at its own width");
    MP_CHECK(area == juce::Rectangle<int>(100, top, 1200 - 180, height), "the console keeps the rest");
    for (size_t i = 0; i < r.size(); ++i)
      for (size_t j = i + 1; j < r.size(); ++j)
        MP_CHECK(!r[i].intersects(r[j]), "toolbars " + std::to_string(i) + " and " + std::to_string(j) + " apart");

    // The items keep their widths when they fit and shrink together when
    // they do not.
    const auto wide = mp::ui::fitToolbarItems({100, 50, 50}, 412, 6);
    MP_CHECK(wide == std::vector<int>({100, 50, 50}), "items keep their widths");
    const auto narrow = mp::ui::fitToolbarItems({100, 50, 50}, 112, 6);
    MP_CHECK(narrow == std::vector<int>({50, 25, 25}), "items shrink by their widths");
    MP_CHECK(mp::ui::fitToolbarItems({}, 300, 6).empty(), "an empty row");

    // A window too small gives what it has and never a negative size.
    auto tiny = juce::Rectangle<int>(0, 0, 50, 40);
    const auto t = mp::ui::layoutToolbars(tiny, fits);
    for (const auto& b : t) MP_CHECK(b.getWidth() >= 0 && b.getHeight() >= 0, "no negative size");
  }
};
static ToolbarLayoutTest g_toolbarLayout;

class ToolbarDockingTest final : public mp::test::Test {
public:
  ToolbarDockingTest() : Test("functional.ui.toolbar-docking", Category::Functional) {}

  void run() override {
    using mp::ui::snapToolbar;
    const juce::Rectangle<int> w(100, 100, 1000, 600);  // right 1100, bottom 700
    MP_CHECK(snapToolbar({600, 120}, w, 40) == ToolbarEdge::Top, "near the top");
    MP_CHECK(snapToolbar({600, 70}, w, 40) == ToolbarEdge::Top, "just above the top");
    MP_CHECK(snapToolbar({600, 690}, w, 40) == ToolbarEdge::Bottom, "near the bottom");
    MP_CHECK(snapToolbar({110, 400}, w, 40) == ToolbarEdge::Left, "near the left");
    MP_CHECK(snapToolbar({1130, 400}, w, 40) == ToolbarEdge::Right, "just right of the right");
    MP_CHECK(snapToolbar({600, 400}, w, 40) == ToolbarEdge::Floating, "the middle floats");
    MP_CHECK(snapToolbar({600, 50}, w, 40) == ToolbarEdge::Floating, "far above floats");
    MP_CHECK(snapToolbar({1200, 120}, w, 40) == ToolbarEdge::Floating, "beside the window floats");
    MP_CHECK(snapToolbar({105, 105}, w, 40) == ToolbarEdge::Top, "a corner docks in a row");
    MP_CHECK(snapToolbar({600, 141}, w, 40) == ToolbarEdge::Floating, "41 px in floats");
    MP_CHECK(snapToolbar({600, 140}, w, 40) == ToolbarEdge::Top, "40 px in docks");

    // The floating place reads back; a bad one is dropped, the rest kept.
    auto setup = mp::ui::defaultToolbarSetup();
    auto* midi = setup.find("midi");
    MP_CHECK(midi != nullptr, "the catalogue holds midi");
    if (midi == nullptr) return;
    midi->shown = true;
    midi->edge = ToolbarEdge::Floating;
    midi->floatBounds = {-1800, 40, 220, 90};
    const auto text = mp::ui::writeToolbarSetup(setup);
    MP_CHECK(mp::ui::readToolbarSetup(text) == setup, "a floating toolbar reads back as written: " + text);
    const auto bad = mp::ui::readToolbarSetup("midi:1:float:lights:1,2,x,4");
    const auto* m = bad.find("midi");
    MP_CHECK(m != nullptr && m->edge == ToolbarEdge::Floating && m->floatBounds.isEmpty() &&
                 m->items == std::vector<std::string>{"lights"},
             "a bad place is dropped, the rest kept");

    // A window on an unplugged screen comes back on one still there.
    const std::vector<juce::Rectangle<int>> screens{{0, 0, 1920, 1040}, {1920, 0, 1280, 984}};
    MP_CHECK(mp::ui::keepOnScreen({100, 100, 200, 90}, screens) == juce::Rectangle<int>(100, 100, 200, 90),
             "on a screen, it stays");
    MP_CHECK(mp::ui::keepOnScreen({3000, 100, 400, 90}, screens) == juce::Rectangle<int>(2800, 100, 400, 90),
             "half off the second screen, moved onto it");
    MP_CHECK(mp::ui::keepOnScreen({-1800, 40, 220, 90}, screens) == juce::Rectangle<int>(0, 40, 220, 90),
             "on a screen gone, moved onto the first");

    // About square, and every item fits.
    const auto s = mp::ui::floatingToolbarSize({84, 132, 72, 92, 120});
    MP_CHECK(s.getWidth() >= 140 && s.getWidth() <= 520, "a sensible width");
    const int contentH = s.getHeight() - mp::ui::kToolbarFloatTitle;
    MP_CHECK(contentH > mp::ui::kToolbarRowHeight, "more than one row for five items");
    MP_CHECK(s.getWidth() < 3 * contentH && contentH < 3 * s.getWidth(), "about square");
  }
};
static ToolbarDockingTest g_toolbarDocking;

}  // namespace

#endif
