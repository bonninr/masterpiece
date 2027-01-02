// A window over a load: a plug-in's closed and opened again while its organ
// loads, the program closed in the middle of one, and the project a host saves
// before its organ has come.
#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_ui/Ui.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

#if JUCE_LINUX
namespace juce::detail {
bool dispatchNextMessageOnSystemQueue(bool returnIfNoPendingMessages);
}
#endif

namespace {

using mp::test::Category;
using mp::test::Hands;
using mp::test::SmallOrgan;

// Holds a load at its first sample, until told to go on or the load is
// cancelled. The windows ask for the free memory too, and are not held.
struct Hold {
  std::atomic<bool> reading{false}, go{false};
  explicit Hold(mp::MasterpieceProcessor& p) {
    p.memoryProbe = [this, &p] {
      if (juce::MessageManager::existsAndIsCurrentThread()) return int64_t{1} << 40;
      reading = true;
      for (int i = 0; i < 60000 && !go && !p.loadProgress().isCancelled(); ++i) juce::Thread::sleep(1);
      return int64_t{1} << 40;
    };
  }
  bool reached() const {
    for (int i = 0; i < 60000 && !reading; ++i) juce::Thread::sleep(1);
    return reading;
  }
};

// A build box has no screen, and these put windows on it.
bool screenToShowOn() {
#if JUCE_LINUX || JUCE_BSD
  if (juce::SystemStats::getEnvironmentVariable("DISPLAY", {}).isEmpty() &&
      juce::SystemStats::getEnvironmentVariable("WAYLAND_DISPLAY", {}).isEmpty())
    return false;
#endif
  return juce::Desktop::getInstance().getDisplays().getPrimaryDisplay() != nullptr;
}

void waitForLoad(const mp::MasterpieceProcessor& p) {
  for (int i = 0; i < 120000 && p.organLoading(); ++i) juce::Thread::sleep(1);
}

// The program closed in the middle of a load: the pages the organ has on
// other screens were put away for it, and are not forgotten.
class QuitWhileLoadingTest final : public mp::test::Test {
public:
  QuitWhileLoadingTest() : Test("functional.ui.quit-while-loading", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    if (!screenToShowOn()) return;
    const SmallOrgan organ("mp-quit-loading", 1, 7188);
    juce::File settings;
    {
      Hands h(organ.odf);
      h.proc.setPageWindowPlaces({{1, 40, 50, 300, 200, 0, false, false}});
      MP_CHECK(h.proc.saveSettings(), "the organ's settings are written");
      settings = h.proc.organFile(organ.odf, "organs", ".mporgan");
    }
    const auto kept = [&settings] { return settings.loadFileAsString().contains("pagewindow 1 40 50 300 200"); };
    MP_CHECK(kept(), "a page of it has a window of its own");
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    auto editor = std::make_unique<mp::ui::MasterpieceEditor>(p);
    editor->setSize(1000, 700);
    editor->loadOrgan(organ.odf);
    // The load is over, and the window does not know it yet.
    waitForLoad(p);
    MP_CHECK(p.loadedOrganFile() == organ.odf, "the organ loads");
    const juce::Component::SafePointer<juce::DialogWindow> shown(editor->loadWindowForTest());
    editor.reset();
    MP_CHECK(shown == nullptr, "the loading window goes with the program's");
    MP_CHECK(kept(), "the page keeps its window for the next time");
  }
};
QuitWhileLoadingTest g_quitWhileLoading;

// A plug-in's window closed and opened again while the organ loads. The
// checkers of memory and threads look here too.
class PluginWindowWhileLoadingTest final : public mp::test::Test {
public:
  PluginWindowWhileLoadingTest() : Test("functional.plugin.window-while-loading", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    if (!screenToShowOn()) return;
    const SmallOrgan organ("mp-window-loading", 2, 7189);
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    const auto open = [&p] {
      std::unique_ptr<juce::AudioProcessorEditor> w(p.createEditor());
      w->setSize(1000, 700);
      return w;
    };
    const auto of = [](const std::unique_ptr<juce::AudioProcessorEditor>& w) -> mp::ui::MasterpieceEditor& {
      return dynamic_cast<mp::ui::MasterpieceEditor&>(*w);
    };
    const auto look = [&of](const std::unique_ptr<juce::AudioProcessorEditor>& w) {
      of(w).tickForTest();
      juce::Timer::callPendingTimersSynchronously();
      (void)w->createComponentSnapshot(w->getLocalBounds());
    };
    auto window = open();
    {
      Hold hold(p);
      of(window).loadOrgan(organ.odf);
      const juce::Component::SafePointer<juce::DialogWindow> shown(of(window).loadWindowForTest());
      MP_CHECK(hold.reached() && shown != nullptr, "the organ loads, and a window says so");
      window.reset();
      MP_CHECK(shown == nullptr, "the plug-in's window takes that one with it");
      MP_CHECK(p.organLoading() && !p.loadProgress().isCancelled(), "and the load goes on");
      window = open();
      look(window);
      MP_CHECK(of(window).loadWindowForTest() != nullptr, "opened again, it shows the load");
      hold.go = true;
      waitForLoad(p);
      p.memoryProbe = nullptr;
    }
    MP_CHECK(!p.organLoading() && p.loadedOrganFile() == organ.odf, "the organ is in");
#if JUCE_LINUX
    for (int i = 0; i < 10000 && of(window).loadWindowForTest() != nullptr; ++i)
      if (!juce::detail::dispatchNextMessageOnSystemQueue(true)) juce::Thread::sleep(1);
#else
    of(window).organLoadedForTest();
#endif
    MP_CHECK(of(window).loadWindowForTest() == nullptr, "its end closes the loading window opened since");
    MP_CHECK(of(window).drawnForTest() == "stop list",
             "and the organ is in this one, got " + of(window).drawnForTest().toStdString());

    for (int round = 0; round < 3; ++round) {
      const int loads = p.organLoads();
      of(window).loadOrgan(organ.odf);
      for (int i = 0; i < 100000 && (p.organLoads() == loads || p.organLoading()); ++i) {
        window.reset();
        window = open();
        look(window);
      }
      MP_CHECK(p.loadedOrganFile() == organ.odf, "the organ loads under windows that come and go");
      of(window).organLoadedForTest();
      look(window);
    }
  }
};
PluginWindowWhileLoadingTest g_pluginWindowWhileLoading;

// Says when it has gone, and whether the window it points at was still there.
struct Telltale final : juce::Component {
  Telltale(bool& g, bool& t, juce::Component* window) : gone(g), there(t), over(window) { setSize(120, 60); }
  ~Telltale() override {
    gone = true;
    there = over != nullptr;
  }
  bool &gone, &there;
  juce::Component::SafePointer<juce::Component> over;
};

// The settings window of a plug-in stays open when the plug-in's window
// closes, and goes when the plug-in does. A panel in a call-out goes with
// either.
class SettingsGoWithThePluginTest final : public mp::test::Test {
public:
  SettingsGoWithThePluginTest() : Test("functional.plugin.settings-go-with-it", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    if (!screenToShowOn()) return;
    auto p = std::make_unique<mp::MasterpieceProcessor>();
    p->prepareToPlay(48000.0, 256);
    std::unique_ptr<juce::AudioProcessorEditor> window(p->createEditor());
    window->setSize(1000, 700);
    dynamic_cast<mp::ui::MasterpieceEditor&>(*window).onSettings();
    juce::Component::SafePointer<juce::DialogWindow> settings;
    auto& desktop = juce::Desktop::getInstance();
    for (int i = 0; i < desktop.getNumComponents(); ++i)
      if (auto* d = dynamic_cast<juce::DialogWindow*>(desktop.getComponent(i))) settings = d;
    MP_CHECK(settings != nullptr, "the settings open");
    bool gone = false, there = false;
    auto panel = std::make_unique<Telltale>(gone, there, window.get());
    const juce::Component::SafePointer<juce::Component> shown(panel.get());
    mp::ui::popUp(std::move(panel), {100, 100, 20, 20}, p.get());
    MP_CHECK(shown != nullptr && shown->isShowing(), "and a panel over them");
    shown->setSize(200, 90);
    MP_CHECK(shown->getParentWidth() == 200 && shown->getParentHeight() == 90, "its box follows its size");
    window.reset();
    MP_CHECK(gone && there, "the panel goes with the plug-in's window, before it");
    MP_CHECK(settings != nullptr, "and the settings stay");
    gone = false;
    mp::ui::popUp(std::make_unique<Telltale>(gone, there, settings.getComponent()), {100, 100, 20, 20}, p.get());
    {
      // Another one in the same host comes and goes.
      mp::MasterpieceProcessor other;
      const std::unique_ptr<juce::AudioProcessorEditor> its(other.createEditor());
    }
    MP_CHECK(settings != nullptr && !gone, "they stay with another plug-in taken out, and so does a panel of theirs");
    p.reset();
    MP_CHECK(settings == nullptr && gone && there, "both go with the plug-in, the panel first");
  }
};
SettingsGoWithThePluginTest g_settingsGoWithThePlugin;

// The project a host keeps names its organ from the moment it is opened, with
// the stops drawn, also while the organ is still to come and when its disk is
// away.
class ProjectKeepsItsOrganTest final : public mp::test::Test {
public:
  ProjectKeepsItsOrganTest() : Test("functional.plugin.project-keeps-its-organ", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan organ("mp-project-organ", 1, 7190), other("mp-project-other", 1, 7191);
    const auto named = [](mp::MasterpieceProcessor& p) {
      juce::MemoryBlock state;
      p.getStateInformation(state);
      const auto xml = juce::AudioProcessor::getXmlFromBinary(state.getData(), static_cast<int>(state.getSize()));
      return xml != nullptr ? xml->getStringAttribute("organ") : juce::String();
    };
    // The first stop's value in the project saved now; -1 with none.
    const auto drawn = [](mp::MasterpieceProcessor& p) {
      juce::MemoryBlock state;
      p.getStateInformation(state);
      const auto xml = juce::AudioProcessor::getXmlFromBinary(state.getData(), static_cast<int>(state.getSize()));
      const auto* values = xml != nullptr ? xml->getChildByName("HostParameters") : nullptr;
      return values != nullptr ? values->getDoubleAttribute("reg001", -1.0) : -1.0;
    };
    const auto draw = [](mp::MasterpieceProcessor& p, bool on) {
      p.setStopEngaged(p.organModel().stops.begin()->first, on);
      p.hostParameters().update();
    };
    const auto sounds = [](mp::MasterpieceProcessor& p) {
      p.hostParameters().update();
      return p.stopEngaged(p.organModel().stops.begin()->first);
    };
    juce::MemoryBlock project;
    {
      Hands h(organ.odf);
      h.proc.hostParameters().update();
      draw(h.proc, true);
      h.proc.getStateInformation(project);
      MP_CHECK(named(h.proc) == organ.odf.getFullPathName() && drawn(h.proc) == 1.0,
               "a project names its organ, with the stop drawn");
      draw(h.proc, false);
    }
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    const auto reopen = [&] { p.setStateInformation(project.getData(), static_cast<int>(project.getSize())); };
    reopen();
    MP_CHECK(named(p) == organ.odf.getFullPathName() && drawn(p) == 1.0,
             "saved again before its organ has loaded, it still does");
    const auto away = organ.root.getSiblingFile("mp-project-organ-away");
    away.deleteRecursively();
    MP_CHECK(organ.root.moveFileTo(away), "the organ's disk is taken out");
    MP_CHECK(!p.loadOrgan(organ.odf, 0, false).ok, "so it does not load");
    p.hostParameters().update();
    MP_CHECK(named(p) == organ.odf.getFullPathName() && drawn(p) == 1.0,
             "and the project saved keeps its name and its stop");
    MP_CHECK(away.moveFileTo(organ.root) && p.loadOrgan(organ.odf, 0, false).ok, "with the disk back it loads");
    MP_CHECK(sounds(p) && named(p) == organ.odf.getFullPathName(), "the same organ, with its stop drawn");
    MP_CHECK(p.loadOrgan(other.odf, 0, false).ok && named(p) == other.odf.getFullPathName(),
             "another organ opened is the project's from then on");
    p.hostParameters().update();
    draw(p, false);

    // The project put back with the other organ on the console, which stays
    // there while the project's own cannot be read.
    MP_CHECK(organ.root.moveFileTo(away), "the disk is taken out again");
    reopen();
    MP_CHECK(!p.loadOrgan(organ.odf, 0, false).ok && p.loadedOrganFile() == other.odf, "the other organ stays");
    p.hostParameters().update();
    const auto& reg = p.hostParameters().parameter(p.hostParameters().slotOf("reg001"));
    draw(p, true);
    MP_CHECK(reg.getValue() == 1.0f, "the host follows its console");
    draw(p, false);
    MP_CHECK(reg.getValue() == 0.0f, "both ways");
    MP_CHECK(named(p) == organ.odf.getFullPathName() && drawn(p) == 1.0,
             "and the project put back keeps its own organ and stop");
    MP_CHECK(away.moveFileTo(organ.root) && p.loadOrgan(organ.odf, 0, false).ok && sounds(p),
             "the disk back, both return");
  }
};
ProjectKeepsItsOrganTest g_projectKeepsItsOrgan;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
