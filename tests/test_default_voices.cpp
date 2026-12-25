// The number of voices a computer is given when the player chose none, and
// the performance presets built on it.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/Settings.h"

#include <algorithm>
#include <string>

using mp::test::Category;

namespace {

juce::ComboBox* presets(juce::Component& panel) {
  for (auto* c : panel.getChildren())
    if (auto* box = dynamic_cast<juce::ComboBox*>(c))
      if (box->getNumItems() > 0 && box->getItemText(0) == "Most voices") return box;
  return nullptr;
}

}  // namespace

class DefaultVoicesTest final : public mp::test::Test {
public:
  DefaultVoicesTest() : Test("functional.voice.default-limit", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    mp::MasterpieceProcessor proc;
    const int savedLimit = proc.polyphonyLimit(), savedThreads = proc.renderThreadsChosen();
    const bool savedStream = proc.streamReleases(), savedFaster = proc.fasterEngine(),
               savedRealtime = proc.realtimeThreads(), savedEvery = proc.everyProcessor();

    proc.setStreamReleases(false);
    proc.setPolyphonyLimit(0);
    const int threads = mp::MasterpieceProcessor::usableProcessors();
    const int unasked = std::clamp(1450 * threads, 1536, 65536);
    MP_CHECK(proc.defaultPolyphony() == unasked, "1,450 voices a processor thread: " + std::to_string(unasked) +
                                                     ", got " + std::to_string(proc.defaultPolyphony()));
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.voicePoolSize() == unasked, "and that many are built, got " + std::to_string(proc.voicePoolSize()));

    mp::ui::EnginePanel panel(proc, mp::ui::EnginePanel::Part::Performance);
    auto* box = presets(panel);
    MP_CHECK(box != nullptr, "the Performance page has the presets");
    if (box == nullptr) return;
    box->setSelectedId(1, juce::sendNotificationSync);
    MP_CHECK(proc.polyphonyLimit() == std::max(8192, 2 * unasked),
             "Most voices gives twice the default, got " + std::to_string(proc.polyphonyLimit()));
    {
      mp::ui::EnginePanel again(proc, mp::ui::EnginePanel::Part::Performance);
      MP_CHECK(presets(again)->getSelectedId() == 1, "and a window opened later shows it");
    }
    box->setSelectedId(2, juce::sendNotificationSync);
    MP_CHECK(proc.polyphonyLimit() == 0 && proc.voicePool() == unasked, "Balanced gives the default");
    box->setSelectedId(5, juce::sendNotificationSync);
    MP_CHECK(proc.polyphonyLimit() == 512, "Fewest voices gives 512");

    // Every voice of a streamed organ carries a ring from the disk.
    proc.setPolyphonyLimit(0);
    proc.setStreamReleases(true);
    MP_CHECK(proc.defaultPolyphony() == 1536 && proc.mostVoices() == 8192, "streamed releases keep their own numbers");

    proc.setStreamReleases(savedStream);
    proc.setFasterEngine(savedFaster);
    proc.setRealtimeThreads(savedRealtime);
    proc.setEveryProcessor(savedEvery);
    proc.setRenderThreadsChosen(savedThreads);
    proc.setPolyphonyLimit(savedLimit);
  }
};
static DefaultVoicesTest g_defaultVoices;

#endif  // MP_TEST_HAS_AUDIO
