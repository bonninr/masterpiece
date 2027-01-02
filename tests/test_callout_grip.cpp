// A long list's callout made bigger (#1441): the grip's size is kept when
// the content asks for its size again, never below what the content needs,
// and the scroll bars are wide enough to take.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_ui/CalloutGrip.h"

using mp::test::Category;

namespace {
struct GripPanel final : juce::Component {
  mp::ui::CalloutGrip grip{*this};
  void resized() override { grip.placed(); }
};
}  // namespace

class CalloutGripTest final : public mp::test::Test {
public:
  CalloutGripTest() : Test("functional.ui.callout-grip", Category::Functional) {}

  void run() override {
    GripPanel p;
    p.grip.setNaturalSize(300, 200);
    MP_CHECK(p.getWidth() == 300 && p.getHeight() == 200, "the content's own size at first");
    p.setSize(420, 500);  // the player drags the grip
    MP_CHECK(p.grip.extra() == juce::Point<int>(120, 300), "the player's extra is remembered");
    p.grip.setNaturalSize(310, 220);  // a row added: the content asks again
    MP_CHECK(p.getWidth() == 430 && p.getHeight() == 520,
             "the extra kept: " + std::to_string(p.getWidth()) + "x" + std::to_string(p.getHeight()));
    MP_CHECK(mp::ui::CalloutGrip::kScrollBar >= 16, "scroll bars wide enough to take");
  }
};
static CalloutGripTest g_calloutGrip;

#endif
