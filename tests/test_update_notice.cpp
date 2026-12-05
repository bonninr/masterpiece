// The update notice in the status bar takes no press in its first moments
// (Android report of the website opening during a load): it appears while
// the bar moves to make room, and a finger already on its way to the bar
// landed on Download.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_ui/Ui.h"
#include "../src/mp_ui/UpdateCheck.h"


using mp::test::Category;

class UpdateNoticeSettleTest final : public mp::test::Test {
public:
  UpdateNoticeSettleTest() : Test("functional.ui.update-notice-settles", Category::Functional) {}

  void run() override {
    mp::MasterpieceProcessor proc;
    mp::ui::UpdateNotice notice(proc);
    MP_CHECK(!notice.takesPresses(), "hidden, it takes no press");
    notice.show("9.9.9");
    MP_CHECK(notice.isVisible(), "it shows");
    MP_CHECK(!notice.takesPresses(), "just shown, its buttons take no press");
    juce::Thread::sleep(mp::ui::UpdateNotice::kSettleMs + 100);
    MP_CHECK(notice.takesPresses(), "settled, they do");
  }
};
static UpdateNoticeSettleTest g_updateNoticeSettle;

#endif
