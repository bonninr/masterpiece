// A lent document that comes back under another path (D#1373): the app's own
// folder after it is installed again, a moved file. A remembered path inside
// it follows the move; every other path stays.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_ui/Mobile.h"

using mp::test::Category;

class LentDocumentMoveTest final : public mp::test::Test {
public:
  LentDocumentMoveTest() : Test("functional.ui.lent-document-move", Category::Functional) {}

  void run() override {
    const std::vector<std::pair<juce::String, juce::String>> moves{
        {"/var/A1/Documents/Organs", "/var/B2/Documents/Organs"},
        {"/var/A1/Documents/one.organ", "/var/B2/Documents/one.organ"},
    };
    MP_CHECK(mp::ui::movedPath("/var/A1/Documents/Organs/Friesach/Friesach.organ", moves) ==
                 "/var/B2/Documents/Organs/Friesach/Friesach.organ",
             "a file inside a moved folder follows it");
    MP_CHECK(mp::ui::movedPath("/var/A1/Documents/Organs", moves) == "/var/B2/Documents/Organs",
             "the moved folder itself");
    MP_CHECK(mp::ui::movedPath("/var/A1/Documents/one.organ", moves) == "/var/B2/Documents/one.organ",
             "a moved file");
    MP_CHECK(mp::ui::movedPath("/var/A1/Documents/Organs2/x.organ", moves) == "/var/A1/Documents/Organs2/x.organ",
             "a folder whose name only starts the same stays");
    MP_CHECK(mp::ui::movedPath("/var/C3/other.organ", moves) == "/var/C3/other.organ", "a path outside every move stays");
    MP_CHECK(mp::ui::movedPath("/var/C3/other.organ", {}) == "/var/C3/other.organ", "no moves, no change");
  }
};
static LentDocumentMoveTest g_lentDocumentMove;

#endif
