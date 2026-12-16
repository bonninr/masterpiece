// Stop changes are read out to a screen reader, and to nobody else: without
// one, the system voice stays silent (Announce.h).
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_ui/Announce.h"

using mp::test::Category;

class AnnounceTest final : public mp::test::Test {
public:
  AnnounceTest() : Test("functional.ui.announce-screen-reader-only", Category::Functional) {}

  void run() override {
    bool reader = false;
    juce::StringArray heard;
    mp::ui::setAnnounceProbeForTest([&] { return reader; }, [&](const juce::String& t) { heard.add(t); });
    mp::ui::announce("Principal 8 drawn");
    MP_CHECK(heard.isEmpty(), "with no screen reader running, nothing is said");
    reader = true;
    mp::ui::announce("Principal 8 drawn");
    MP_CHECK(heard.size() == 1 && heard[0] == "Principal 8 drawn", "with a screen reader, the change is read out");
    mp::ui::setAnnounceProbeForTest({}, {});
  }
};
static AnnounceTest g_announce;

#endif
