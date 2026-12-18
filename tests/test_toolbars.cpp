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
    const std::vector<ToolbarEdge> edges{ToolbarEdge::Top, ToolbarEdge::Left, ToolbarEdge::Bottom,
                                         ToolbarEdge::Top, ToolbarEdge::Right};
    const auto r = mp::ui::layoutToolbars(area, edges);
    MP_CHECK(r.size() == edges.size(), "one place per toolbar");
    using mp::ui::kToolbarColumnWidth;
    using mp::ui::kToolbarRowHeight;
    MP_CHECK(r[0] == juce::Rectangle<int>(0, 36, 1200, kToolbarRowHeight), "the first top toolbar under the band");
    MP_CHECK(r[3] == juce::Rectangle<int>(0, 36 + kToolbarRowHeight, 1200, kToolbarRowHeight),
             "the second top toolbar under the first");
    MP_CHECK(r[2] == juce::Rectangle<int>(0, 736 - kToolbarRowHeight, 1200, kToolbarRowHeight),
             "the bottom toolbar along the bottom edge");
    const int top = 36 + 2 * kToolbarRowHeight, height = 700 - 3 * kToolbarRowHeight;
    MP_CHECK(r[1] == juce::Rectangle<int>(0, top, kToolbarColumnWidth, height), "the left column between the rows");
    MP_CHECK(r[4] == juce::Rectangle<int>(1200 - kToolbarColumnWidth, top, kToolbarColumnWidth, height),
             "the right column between the rows");
    MP_CHECK(area == juce::Rectangle<int>(kToolbarColumnWidth, top, 1200 - 2 * kToolbarColumnWidth, height),
             "the console keeps the rest");
    for (size_t i = 0; i < r.size(); ++i)
      for (size_t j = i + 1; j < r.size(); ++j)
        MP_CHECK(!r[i].intersects(r[j]), "toolbars " + std::to_string(i) + " and " + std::to_string(j) + " apart");

    // The items fill the row: they stretch on a wide one and shrink on a
    // narrow one, in proportion, and the last ends at the row's end.
    const auto wide = mp::ui::stretchToolbarItems({100, 50, 50}, 412, 6);
    MP_CHECK(wide == std::vector<int>({200, 100, 100}), "items stretch by their widths");
    const auto narrow = mp::ui::stretchToolbarItems({100, 50, 50}, 112, 6);
    MP_CHECK(narrow == std::vector<int>({50, 25, 25}), "items shrink by their widths");
    const auto odd = mp::ui::stretchToolbarItems({10, 10, 10}, 112, 6);
    MP_CHECK(odd[0] + odd[1] + odd[2] + 12 == 112, "the row ends at its end");
    MP_CHECK(mp::ui::stretchToolbarItems({}, 300, 6).empty(), "an empty row");

    // A window too small gives what it has and never a negative size.
    auto tiny = juce::Rectangle<int>(0, 0, 50, 40);
    const auto t = mp::ui::layoutToolbars(tiny, edges);
    for (const auto& b : t) MP_CHECK(b.getWidth() >= 0 && b.getHeight() >= 0, "no negative size");
  }
};
static ToolbarLayoutTest g_toolbarLayout;

}  // namespace

#endif
