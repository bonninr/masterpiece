// macOS: the system's full screen and View > Full screen are one (#1429).
// The console takes the system's state once it has held for a check, and not
// while a change it asked for is settling.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_ui/Mobile.h"

using mp::test::Category;

class SystemFullScreenTest final : public mp::test::Test {
public:
  SystemFullScreenTest() : Test("unit.ui.system-full-screen", Category::Functional) {}

  void run() override {
    using mp::ui::followsSystemFullScreen;
    MP_CHECK(followsSystemFullScreen(true, true, false, false), "the green button: the console goes full screen");
    MP_CHECK(followsSystemFullScreen(false, false, true, false), "left with the button: the console leaves too");
    MP_CHECK(!followsSystemFullScreen(true, false, false, false), "not on the way in: one check first");
    MP_CHECK(!followsSystemFullScreen(true, true, false, true), "not while the program's own change settles");
    MP_CHECK(!followsSystemFullScreen(true, true, true, false), "already the same: nothing");
  }
};
static SystemFullScreenTest g_systemFullScreen;

// Linux: the desktop ends full screen by itself, and the console follows
// (#1674).
class FullScreenCoverTest final : public mp::test::Test {
public:
  FullScreenCoverTest() : Test("unit.ui.full-screen-cover", Category::Functional) {}

  void run() override {
    const juce::Rectangle<int> display(0, 0, 1920, 1080);
    MP_CHECK(mp::ui::coversDisplay({0, 0, 1920, 1080}, display), "the whole display");
    MP_CHECK(mp::ui::coversDisplay({1, 0, 1919, 1079}, display), "a pixel of rounding");
    MP_CHECK(!mp::ui::coversDisplay({0, 32, 1920, 1048}, display), "a panel above the window");
    MP_CHECK(!mp::ui::coversDisplay({300, 0, 1920, 1080}, display), "a moved window");

    mp::ui::FullScreenCover cover;
    MP_CHECK(!cover.ended(true, false) && !cover.ended(true, false), "still on its way in");
    MP_CHECK(!cover.ended(true, true), "full screen");
    MP_CHECK(!cover.ended(true, false), "one check alone changes nothing");
    MP_CHECK(!cover.ended(true, true), "covered again: the count starts over");
    MP_CHECK(!cover.ended(true, false) && cover.ended(true, false), "ended by the desktop: the console leaves");
    MP_CHECK(!cover.ended(false, true), "in a window: nothing");
    for (int i = 0; i < 5; ++i)
      MP_CHECK(!cover.ended(true, false), "a desktop that keeps its panel: the console stays full screen");
  }
};
static FullScreenCoverTest g_fullScreenCover;

#endif
