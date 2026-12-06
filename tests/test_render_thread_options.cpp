// Render threads bound to processors, and their number, each a choice of its
// own beside real-time priority (#1483). Bound, each worker keeps to a
// processor of its own, one on each core first, the fastest cores first;
// unbound, the system places them. A settings file from before either choice
// plays as before: unbound, the automatic count.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/RealtimeThread.h"

#include <string>
#include <thread>
#include <vector>

#if defined(__linux__) && !defined(__ANDROID__)
#include <pthread.h>
#include <sched.h>
#endif

using mp::test::Category;

namespace {

std::string list(const std::vector<int>& v) {
  std::string s;
  for (const int i : v) s += (s.empty() ? "" : ",") + std::to_string(i);
  return s;
}

class RenderThreadOptionsTest final : public mp::test::Test {
public:
  RenderThreadOptionsTest() : Test("functional.audio.render-thread-options", Category::Functional) {}
  void run() override {
    using mp::realtime::Processor;
    // A hybrid processor: four fast cores of two threads each (0-7), then
    // four efficiency cores of one thread (8-11).
    std::vector<Processor> hybrid;
    for (int c = 0; c < 4; ++c) {
      hybrid.push_back({2 * c, 1, c});
      hybrid.push_back({2 * c + 1, 1, c});
    }
    for (int e = 0; e < 4; ++e) hybrid.push_back({8 + e, 0, 4 + e});
    const auto order = mp::realtime::bindingOrder(hybrid);
    MP_CHECK(list(order) == "0,2,4,6,8,9,10,11,1,3,5,7",
             "one on each core first, the fastest first, then the second threads: " + list(order));
    // Little cores listed first, as some ARM boards do.
    const auto arm = mp::realtime::bindingOrder({{0, 1800, 0}, {1, 1800, 1}, {2, 2400, 2}, {3, 2400, 3}});
    MP_CHECK(list(arm) == "2,3,0,1", "the faster cores first, wherever they are listed: " + list(arm));
    MP_CHECK(mp::realtime::bindingOrder({}).empty(), "nothing known, nothing bound");

#if defined(__linux__) && !defined(__ANDROID__)
    MP_CHECK(mp::realtime::bindingSupported(), "Linux binds threads");
    // On a thread of its own, as a render worker is.
    int boundTo = -2, countBound = -1, countAfter = -1, countBefore = -1;
    bool took = false;
    std::thread t([&] {
      cpu_set_t s;
      CPU_ZERO(&s);
      pthread_getaffinity_np(pthread_self(), sizeof(s), &s);
      countBefore = CPU_COUNT(&s);
      took = mp::realtime::bindToSlot(1);
      CPU_ZERO(&s);
      pthread_getaffinity_np(pthread_self(), sizeof(s), &s);
      countBound = CPU_COUNT(&s);
      for (int c = 0; c < CPU_SETSIZE; ++c)
        if (CPU_ISSET(c, &s)) boundTo = c;
      mp::realtime::unbind();
      CPU_ZERO(&s);
      pthread_getaffinity_np(pthread_self(), sizeof(s), &s);
      countAfter = CPU_COUNT(&s);
    });
    t.join();
    MP_CHECK(took, "the thread is bound");
    MP_CHECK(countBound == 1, "to one processor, got " + std::to_string(countBound));
    MP_CHECK(countAfter == countBefore, "let go, every processor again: " + std::to_string(countAfter) + " of " +
                                            std::to_string(countBefore));
    MP_CHECK(boundTo >= 0, "a processor the program may use");
#endif

    using P = mp::MasterpieceProcessor;
    const int cores = P::usableProcessors();
    if (cores <= 0) return;
    juce::File file;
    juce::String saved;
    bool hadFile = false;
    {
      P proc;
      file = proc.globalSettingsFile();
      hadFile = file.existsAsFile();
      saved = hadFile ? file.loadFileAsString() : juce::String();
      MP_CHECK(!proc.bindThreads(), "unbound by default, the system placing the threads");
      MP_CHECK(proc.renderThreadsChosen() == 0, "the automatic count by default");
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.renderThreadCount() == proc.automaticRenderThreads(),
               "automatic: " + std::to_string(proc.renderThreadCount()));
      proc.setRenderThreadsChosen(3);
      MP_CHECK(proc.renderThreadCount() == 3,
               "three chosen, three render at once: " + std::to_string(proc.renderThreadCount()));
      proc.setEveryProcessor(!proc.everyProcessor());
      MP_CHECK(proc.renderThreadCount() == 3, "the number chosen holds whatever every processor says");
      proc.setEveryProcessor(true);
      proc.setBindThreads(true);
      MP_CHECK(proc.bindThreads() == P::bindThreadsSupported(), "bound where the system allows");
      MP_CHECK(proc.realtimeThreads() == P::realtimeThreadsSupported(), "the priority stays as it was");
      MP_CHECK(file.loadFileAsString().contains("renderthreads 3"), "the number is written at once");
      proc.releaseResources();
    }
    {
      P again;
      again.prepareToPlay(48000.0, 256);
      again.loadGlobalDefaults();
      MP_CHECK(again.renderThreadsChosen() == 3 && again.renderThreadCount() == 3,
               "the number is read back at the next start: " + std::to_string(again.renderThreadCount()));
      MP_CHECK(again.bindThreads() == P::bindThreadsSupported(), "and the binding");
      again.releaseResources();
    }
    {
      // A file from before the choices: as it played then.
      file.replaceWithText("realtimethreads 1\neveryprocessor 0\n");
      P older;
      older.prepareToPlay(48000.0, 256);
      older.loadGlobalDefaults();
      MP_CHECK(!older.bindThreads(), "an older file: unbound");
      MP_CHECK(older.renderThreadsChosen() == 0, "an older file: the automatic count");
      MP_CHECK(older.renderThreadCount() == P::autoRenderThreads(cores, false),
               "every processor but one, as the file says: " + std::to_string(older.renderThreadCount()));
      MP_CHECK(older.realtimeThreads() == P::realtimeThreadsSupported(), "real-time as the file says");
      older.releaseResources();
    }
    if (hadFile)
      file.replaceWithText(saved);
    else
      file.deleteFile();
  }
};
static RenderThreadOptionsTest g_renderThreadOptions;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
