// Floating windows above the console only while the program is in front
// (#1427): every window marked to follow, the one with a rule of its own
// left alone, and a window not marked never touched.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_ui/Mobile.h"

using mp::test::Category;

class FollowFrontTest final : public mp::test::Test {
public:
  FollowFrontTest() : Test("functional.ui.follow-front", Category::Functional) {}

  void run() override {
    auto make = [](const char* name) {
      auto w = std::make_unique<juce::DocumentWindow>(name, juce::Colours::black, 0, false);
      w->setVisible(true);
      w->setAlwaysOnTop(true);
      return w;
    };
    auto split = make("Split"), profile = make("Console profile"), combinations = make("Combinations"),
         other = make("Not floating");
    for (auto* w : {split.get(), profile.get(), combinations.get()}) w->getProperties().set(mp::ui::kFollowsFront, true);
    mp::ui::followFront(false, combinations.get());
    if (mp::ui::kLiveOnTop) {
      MP_CHECK(!split->isAlwaysOnTop() && !profile->isAlwaysOnTop(), "behind other programs when not in front");
      MP_CHECK(combinations->isAlwaysOnTop(), "the window with its own rule left alone");
      MP_CHECK(other->isAlwaysOnTop(), "a window not marked is not touched");
      mp::ui::followFront(true, combinations.get());
      MP_CHECK(split->isAlwaysOnTop() && profile->isAlwaysOnTop(), "above the console again in front");
    } else {
      MP_CHECK(split->isAlwaysOnTop(), "Linux: settled when the window opens, never changed after");
    }
  }
};
static FollowFrontTest g_followFront;

#endif
