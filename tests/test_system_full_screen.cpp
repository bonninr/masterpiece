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

#endif
