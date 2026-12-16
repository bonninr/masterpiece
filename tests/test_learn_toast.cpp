// A MIDI learn that took is shown briefly (#1508): the stop and the message
// that came, growing in, holding, then fading away on its own.
#include "MpTest.h"

#include "../src/mp_ui/LearnToast.h"
#include "../src/mp_ui/MidiEventDialog.h"

namespace {

using mp::test::Category;
using Toast = mp::ui::LearnToast;

class LearnToastTest final : public mp::test::Test {
public:
  LearnToastTest() : Test("functional.ui.learn-toast", Category::Functional) {}
  void run() override {
    MP_CHECK(Toast::alphaAt(0.0) == 0.0f && Toast::scaleAt(0.0) < 0.95f, "it starts small and clear");
    const double peak = Toast::kGrowMs * 2.0 / 3.0;
    MP_CHECK(Toast::scaleAt(peak) > 1.03f, "it grows a little past its size");
    MP_CHECK(Toast::scaleAt(Toast::kGrowMs) == 1.0f && Toast::alphaAt(Toast::kGrowMs) == 1.0f,
             "then settles, fully shown");
    MP_CHECK(Toast::alphaAt(Toast::kGrowMs + Toast::kHoldMs) == 1.0f, "it holds");
    const float half = Toast::alphaAt(Toast::kGrowMs + Toast::kHoldMs + Toast::kFadeMs / 2.0);
    MP_CHECK(half > 0.4f && half < 0.6f, "it fades");
    MP_CHECK(Toast::alphaAt(Toast::kGrowMs + Toast::kHoldMs + Toast::kFadeMs) == 0.0f, "and is gone");

    mp::MidiBinding b;
    b.source.kind = mp::MidiSourceKind::Note;
    b.source.number = 36;
    b.source.channel = 2;
    MP_CHECK(mp::ui::MidiEventDialog::describeIncoming(b) == "Note C2 (36) ch 2", "a note as a player reads it");
    b.source.kind = mp::MidiSourceKind::ControlChange;
    b.source.number = 7;
    b.source.channel = 1;
    MP_CHECK(mp::ui::MidiEventDialog::describeIncoming(b) == "CC 7 ch 1", "a controller as the MIDI menus show it");
  }
};
static LearnToastTest g_learnToast;

}  // namespace
