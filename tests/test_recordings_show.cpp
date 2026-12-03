// Show recordings (#1392): the last take, selected in its folder, while it is
// still there; the recordings folder when there is none or it was deleted.
#ifdef MP_TEST_HAS_AUDIO
#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

namespace {

class RecordingsShowTest final : public mp::test::Test {
public:
  RecordingsShowTest() : Test("unit.recorder.show-recordings", mp::test::Category::Functional) {}
  void run() override {
    const juce::File folder =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-show-recordings");
    folder.createDirectory();
    const juce::File take = folder.getChildFile("take.wav");
    take.replaceWithText("x");
    using P = mp::MasterpieceProcessor;
    MP_CHECK(P::recordingToShow(take, folder) == take, "the last take, while it is there");
    MP_CHECK(P::recordingToShow(juce::File(), folder) == folder, "no take yet: the folder");
    take.deleteFile();
    MP_CHECK(P::recordingToShow(take, folder) == folder, "a take deleted since: the folder");
    folder.deleteRecursively();
  }
};
static RecordingsShowTest g_recordingsShow;

}  // namespace
#endif
