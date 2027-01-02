// Random hands on the settings windows: switches, lists and sliders moved in
// any order while the organ plays, and the windows opened again on what was
// left. The sound stays finite and a window shows what is in force.
//
//   MP_FUZZ_SECONDS=600 MP_FUZZ_SEED=7 mp_tests --only functional.fuzz
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/CombinationsWindow.h"
#include "../src/mp_ui/ControllersWindow.h"
#include "../src/mp_ui/CouplersWindow.h"
#include "../src/mp_ui/LaunchJob.h"
#include "../src/mp_ui/OrganSettings.h"
#include "../src/mp_ui/PlayerBar.h"
#include "../src/mp_ui/Settings.h"
#include "../src/mp_ui/TuningPanel.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <random>
#include <vector>

namespace {

using mp::test::Category;

class FuzzWindowsTest final : public mp::test::Test {
public:
  FuzzWindowsTest() : Test("functional.fuzz.windows", Category::Functional) {}

  static void gather(juce::Component& c, std::vector<juce::Component*>& out) {
    for (auto* child : c.getChildren()) {
      if (!child->isVisible() || !child->isEnabled()) continue;
      auto* button = dynamic_cast<juce::ToggleButton*>(child);
      if (button != nullptr || dynamic_cast<juce::ComboBox*>(child) != nullptr || dynamic_cast<juce::Slider*>(child) != nullptr)
        out.push_back(child);
      gather(*child, out);
    }
  }

  static std::string touch(juce::Component& c, std::mt19937& rng) {
    const auto named = [&](const char* kind, const juce::String& to) {
      const juce::String name = c.getName().isNotEmpty() ? c.getName() : c.getTitle();
      return std::string(kind) + " \"" + name.toStdString() + "\" to " + to.toStdString();
    };
    if (auto* b = dynamic_cast<juce::ToggleButton*>(&c)) {
      const bool on = !b->getToggleState();
      const auto text = named("switch", b->getButtonText() + (on ? " on" : " off"));
      b->setToggleState(on, juce::sendNotificationSync);
      return text;
    }
    if (auto* box = dynamic_cast<juce::ComboBox*>(&c)) {
      if (box->getNumItems() == 0) return {};
      const int i = static_cast<int>(rng() % static_cast<unsigned>(box->getNumItems()));
      const auto item = box->getItemText(i);
      // Those open a window of the system.
      if (item.endsWith("...") || item.endsWithChar(static_cast<juce::juce_wchar>(0x2026))) return {};
      const auto text = named("list", item);
      box->setSelectedItemIndex(i, juce::sendNotificationSync);
      return text;
    }
    auto& s = dynamic_cast<juce::Slider&>(c);
    const double at = rng() % 5 == 0 ? static_cast<double>(rng() % 2) : rng() / 4294967295.0;
    const auto text = named("slider", juce::String(s.proportionOfLengthToValue(at)));
    s.setValue(s.proportionOfLengthToValue(at), juce::sendNotificationSync);
    return text;
  }

  void round(uint32_t seed) {
    std::mt19937 rng(seed);
    // A data folder of its own: the windows save the organ's settings too, and
    // other tests open the same organ after this one.
    struct OwnData {
      juce::File before = mp::dataFolder(), own = juce::File::createTempFile("mp-fuzz-windows");
      OwnData() {
        own.createDirectory();
        mp::setDataFolder(own);
      }
      ~OwnData() {
        mp::setDataFolder(before);
        own.deleteRecursively();
      }
    } data;
    mp::MasterpieceProcessor p;
    const juce::File global = p.globalSettingsFile();
    const juce::String before = global.loadFileAsString();
    const bool had = global.existsAsFile();
    p.setPlayConfigDetails(0, 2, 48000.0, 256);
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(juce::File(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml"), 0, true).ok, "the organ loads");
    using Make = std::function<std::unique_ptr<juce::Component>()>;
    using Engine = mp::ui::EnginePanel;
    const std::vector<std::pair<const char*, Make>> windows{
        {"organ settings", [&] { return std::make_unique<mp::ui::OrganSettingsWindow>(p, [] {}); }},
        {"loading", [&] { return std::make_unique<Engine>(p, Engine::Part::Loading); }},
        {"performance", [&] { return std::make_unique<Engine>(p, Engine::Part::Performance); }},
        {"engine", [&] { return std::make_unique<Engine>(p, Engine::Part::Organ); }},
        {"combinations", [&] { return std::make_unique<mp::ui::CombinationsPanel>(p); }},
        {"player bar", [&] { return std::make_unique<mp::ui::PlayerBar>(p); }},
        {"couplers", [&] { return std::make_unique<mp::ui::CouplersPanel>(p); }},
        {"pedals", [&] { return std::make_unique<mp::ui::ControllersPanel>(p); }},
        {"tuning", [&] { return std::make_unique<mp::ui::TuningPanel>(p); }},
        {"reverb", [&] { return std::make_unique<mp::ui::ReverbPanel>(p); }},
        {"levels", [&] { return std::make_unique<mp::ui::MixerPanel>(p); }},
        {"voicing", [&] { return std::make_unique<mp::ui::VoicingPanel>(p); }},
        {"display", [&] { return std::make_unique<mp::ui::DisplayPanel>(p); }},
    };
    juce::AudioBuffer<float> buf(2, 256);
    juce::StringArray last;
    int note = 60;
    for (int w = 0; w < 14; ++w) {
      const auto& [name, make] = windows[rng() % windows.size()];
      auto window = make();
      window->setSize(700 + static_cast<int>(rng() % 700), 500 + static_cast<int>(rng() % 500));
      for (int i = 0; i < 25; ++i) {
        // Gathered anew each time: a change may build the rows again.
        std::vector<juce::Component*> all;
        gather(*window, all);
        if (all.empty()) break;
        const auto did = touch(*all[rng() % all.size()], rng);
        if (!did.empty()) last.add(juce::String(name) + ": " + juce::String(did));
        while (last.size() > 6) last.remove(0);
        if (rng() % 4 == 0) p.setStopEngaged(p.organModel().stops.empty() ? 0 : p.organModel().stops.begin()->first, rng() % 3 != 0);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOff(1, note), 0);
        note = 36 + static_cast<int>(rng() % 61);
        midi.addEvent(juce::MidiMessage::noteOn(1, note, 0.7f), 10);
        buf.clear();
        p.processBlock(buf, midi);
        for (int c = 0; c < 2; ++c)
          for (int n = 0; n < 256; ++n)
            MP_CHECK(std::isfinite(buf.getSample(c, n)), "seed " + std::to_string(seed) + ": the sound is a number after " + last.joinIntoString("; ").toStdString());
      }
      if (rng() % 3 == 0) (void)window->createComponentSnapshot(window->getLocalBounds());
      if (rng() % 4 == 0) p.saveEverything();
    }
    juce::ModalComponentManager::getInstance()->cancelAllModalComponents();
    if (had) global.replaceWithText(before);
    else global.deleteFile();
  }

  void run() override {
    juce::MessageManager::getInstance();
    const char* s = std::getenv("MP_FUZZ_SECONDS");
    const char* first = std::getenv("MP_FUZZ_SEED");
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(s != nullptr ? std::atof(s) : 0.0);
    uint32_t seed = first != nullptr ? static_cast<uint32_t>(std::strtoul(first, nullptr, 10)) : 1u;
    int rounds = 0;
    do {
      round(seed++);
      ++rounds;
    } while (rounds < 4 || std::chrono::steady_clock::now() < end);
    std::printf("    fuzz: %d rounds\n", rounds);
  }
};
FuzzWindowsTest g_fuzzWindows;

// Jobs that are over at once, each on a thread of its own, as the organ
// settings window starts one: all of them run. The memory and thread checkers
// look at how each thread ends (LaunchJob.h).
class ShortJobsTest final : public mp::test::Test {
public:
  ShortJobsTest() : Test("functional.ui.short-jobs", Category::Functional) {}
  void run() override {
    constexpr int kJobs = 500;
    const auto ran = std::make_shared<std::atomic<int>>(0);
    for (int i = 0; i < kJobs; ++i) mp::ui::launchJob([ran] { ran->fetch_add(1); });
    // And each has let go of what it held.
    for (int waited = 0; waited < 4000 && (ran->load() < kJobs || ran.use_count() > 1); ++waited) juce::Thread::sleep(5);
    MP_CHECK(ran->load() == kJobs, "jobs that ran: " + std::to_string(ran->load()));
    MP_CHECK(ran.use_count() == 1, "jobs not let go: " + std::to_string(ran.use_count() - 1));
  }
};
ShortJobsTest g_shortJobs;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
