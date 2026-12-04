// A tooltip over the console (#1432): sized by its window, not by the page
// drawn small inside it, which made the tip small and put it far from the
// pointer.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include <cmath>

#include "../src/mp_ui/Mobile.h"

using mp::test::Category;

namespace {
struct Tipped final : juce::Component, juce::SettableTooltipClient {};
}  // namespace

class TooltipScaleTest final : public mp::test::Test {
public:
  TooltipScaleTest() : Test("functional.ui.tooltip-scale", Category::Functional) {}

  void run() override {
    juce::Component window;
    window.setSize(800, 600);
    window.setTransform(juce::AffineTransform::scale(1.5f));  // text size 150 %
    Tipped page;
    page.setTooltip("Positivo: channel 2");
    page.setBounds(0, 0, 2400, 1800);
    page.setTransform(juce::AffineTransform::scale(1.0f / 3.0f));
    window.addAndMakeVisible(page);
    mp::ui::DesktopTooltips tips;
    // The tip's text needs the program in front (JUCE); the size does not.
    tips.getTipFor(page);
    const float own = juce::Component::getApproximateScaleFactorForComponent(&window);
    MP_CHECK(std::abs(own - 1.5f) < 0.01f && std::abs(tips.getDesktopScaleFactor() - own) < 0.01f,
             "sized by the window: " + std::to_string(tips.getDesktopScaleFactor()) + ", window " +
                 std::to_string(own));
  }
};
static TooltipScaleTest g_tooltipScale;

#endif
