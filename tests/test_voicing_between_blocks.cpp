// A pipe that starts reads its voicing while a block is played: nothing that
// changes the voicing, from a page, a plugin host, the network or an import,
// touches it under a block.
#include "SmallOrgan.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/HostParameters.h"
#include "../src/mp_ui/Settings.h"
#ifdef MP_TEST_HAS_API
#include "../src/mp_api/ControlModel.h"
#endif

#include <atomic>
#include <chrono>
#include <functional>
#include <string>
#include <thread>

namespace {

using mp::test::Category;

juce::TextButton* button(juce::Component& in, const juce::String& text) {
  for (auto* c : in.getChildren()) {
    if (auto* b = dynamic_cast<juce::TextButton*>(c); b != nullptr && b->getButtonText() == text) return b;
    if (auto* b = button(*c, text)) return b;
  }
  return nullptr;
}

class VoicingBetweenBlocksTest final : public mp::test::Test {
public:
  VoicingBetweenBlocksTest() : Test("functional.voicing.between-blocks", Category::Functional) {}
  void run() override {
    const juce::ScopedJuceInitialiser_GUI gui;
    const mp::test::SmallOrgan organ("mp-voicing-blocks", 1, 7116);
    mp::test::Hands h(organ.odf);
    auto& proc = h.proc;

    // Whether `change` reaches the voicing: while another thread holds the lock
    // a block holds, or only after it.
    const auto check = [&](const std::string& what, const std::function<void()>& change,
                           const std::function<float()>& seen) {
      std::atomic<bool> playing{false};
      bool under = false;
      const float before = seen();
      std::thread sound([&] {
        const juce::ScopedLock block(proc.getCallbackLock());
        playing = true;
        for (int i = 0; i < 30 && !under; ++i) {
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
          under = seen() != before;
        }
      });
      while (!playing) std::this_thread::yield();
      change();
      sound.join();
      MP_CHECK(!under, what + " waits for the block being played");
      MP_CHECK(seen() != before, what + " changes the voicing");
    };

    const auto live = [&]() -> const mp::VoicingSet& { return proc.voicing().live(); };
    // The rank and a pipe are in the voicing before: only their values change.
    mp::PipeVoicing some;
    some.gainDb = 1.0f;
    proc.voicing().live().setRank(201, some);
    proc.voicing().live().setPipe(3000, some);
    proc.applyVoicingEq();

#ifdef MP_TEST_HAS_API
    mp::api::ControlModel m(proc);
    const auto set = [&](mp::api::Type type, int value) {
      return [&m, type, value] {
        int v = value;
        m.set(type, 0, v);
      };
    };
    check("a rank's level over the network", set(mp::api::Type::Rank, -60), [&] { return live().rank(201).gainDb; });
    check("a pipe's level over the network", set(mp::api::Type::Pipe, -30), [&] { return live().pipe(3000).gainDb; });
    check("a rank's pan over the network", set(mp::api::Type::Pan, 40), [&] { return live().rank(201).balance; });
#endif

    auto& host = proc.hostParameters();
    host.update();
    const auto automate = [&](const char* id, float value) {
      return [&host, id, value] {
        host.parameter(host.slotOf(id)).setValue(value);
        host.update();
      };
    };
    check("a rank's tuning from a plugin host", automate("rank001tuning", 0.9f),
          [&] { return live().rank(201).tuningCents; });
    check("a rank's pan from a plugin host", automate("rank001pan", 0.1f), [&] { return live().rank(201).balance; });

    mp::GrandOrgueSettings settings;
    settings.ranks[201].gainDb = 3.0;
    mp::GrandOrgueSettingsReport report;
    check("a GrandOrgue settings file", [&] { proc.applyGrandOrgueSettings(settings, report); },
          [&] { return live().rank(201).gainDb; });

    mp::ui::VoicingPanel page(proc);
    page.setSize(1000, 820);
    auto* swap = button(page, "A / B");
    auto* reset = button(page, TRANS("Reset everything"));
    MP_CHECK(swap != nullptr && reset != nullptr, "the page has its buttons");
    check("Reset everything", [&] { reset->onClick(); }, [&] { return live().empty() ? 0.0f : 1.0f; });
    check("A / B", [&] { swap->onClick(); }, [&] { return proc.voicing().usingB ? 1.0f : 0.0f; });
  }
};
VoicingBetweenBlocksTest g_voicingBetweenBlocks;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
