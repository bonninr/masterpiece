// Render threads bound to processors, and their number, each a choice of its
// own beside real-time priority (#1483). Bound, each worker keeps to a
// processor of its own, one on each core first, the fastest cores first;
// unbound, the system places them. A settings file from before either choice
// plays as before: unbound, the automatic count.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/RealtimeThread.h"

#include <chrono>
#include <string>
#include <thread>
#include <vector>

#if defined(__linux__) && !defined(__ANDROID__)
#include <pthread.h>
#include <sched.h>
#endif
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <avrt.h>

namespace mp::test {
static int threadPriority() { return GetThreadPriority(GetCurrentThread()); }
static bool joinProAudio() {
  DWORD task = 0;
  return AvSetMmThreadCharacteristicsW(L"Pro Audio", &task) != nullptr;
}
}  // namespace mp::test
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

#if defined(_WIN32)
    // An audio driver's own thread: real-time as the render threads are, and
    // given back when the choice is off. One that is real-time stays as it is.
    {
      using A = mp::realtime::AudioThread;
      A raised = A::Unknown, off = A::Unknown, already = A::Unknown;
      int priorityBefore = 0, priorityRaised = 0, priorityOff = 0;
      std::thread driver([&] {
        priorityBefore = mp::test::threadPriority();
        raised = mp::realtime::setAudioThread(true, 0.01);
        priorityRaised = mp::test::threadPriority();
        off = mp::realtime::setAudioThread(false, 0.01);
        priorityOff = mp::test::threadPriority();
        // As a driver that asked for itself: registered before the first block.
        const bool own = mp::test::joinProAudio();
        already = mp::realtime::setAudioThread(true, 0.01);
        if (!own) already = A::Already;
      });
      driver.join();
      MP_CHECK(raised == A::Raised, "the driver's thread becomes real-time, got " +
                                        std::to_string(static_cast<int>(raised)) + ", priority " +
                                        std::to_string(priorityBefore) + " to " + std::to_string(priorityRaised));
      MP_CHECK(off == A::FullSpeed, "off, it is ordinary at full speed, got " + std::to_string(static_cast<int>(off)));
      MP_CHECK(priorityOff == priorityBefore, "and has its own priority again");
      MP_CHECK(already == A::Already, "a thread real-time already stays as it is, got " +
                                          std::to_string(static_cast<int>(already)));
    }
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
    {
      // Real-time off and unbound: Windows is still asked never to slow a
      // render thread down.
      file.replaceWithText("realtimethreads 0\nbindthreads 0\nrenderthreads 4\n");
      const int before = P::fullSpeedWorkers();
      P plain;
      plain.loadGlobalDefaults();
      plain.prepareToPlay(48000.0, 256);
      MP_CHECK(!plain.realtimeThreads() && !plain.bindThreads(), "neither choice is on");
      plain.setPairCount(8);
      // A room on one output, so every block has work for the helpers.
      const auto ir = juce::File::createTempFile(".wav");
      {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer(
            wav.createWriterFor(new juce::FileOutputStream(ir), 48000.0, 2, 24, {}, 0));
        MP_CHECK(writer != nullptr, "the room's file opens");
        juce::AudioBuffer<float> room(2, 4800);
        room.clear();
        for (int ch = 0; ch < 2; ++ch) room.setSample(ch, 0, 0.5f);
        writer->writeFromAudioSampleBuffer(room, 0, room.getNumSamples());
      }
      plain.setBusReverb(1, ir.getFullPathName().toStdString(), 0.5f, true);
      juce::AudioBuffer<float> out(juce::jmax(2, plain.getTotalNumOutputChannels()), 256);
      juce::MidiBuffer midi;
#if defined(_WIN32)
      const int wanted = 3;
#else
      const int wanted = 0;
#endif
      for (int i = 0; i < 400 && P::fullSpeedWorkers() - before < wanted; ++i) {
        out.clear();
        plain.processBlock(out, midi);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
      MP_CHECK(P::fullSpeedWorkers() - before == wanted,
               "every helper keeps its full speed: " + std::to_string(P::fullSpeedWorkers() - before));
      plain.releaseResources();
      ir.deleteFile();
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
