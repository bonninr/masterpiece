#include "AudioTrace.h"

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace mp {

void AudioTrace::start() {
  if (on_) return;
  call_.resize(kCalls);
  hold_.resize(kHolds);
  startTicks_ = juce::Time::getHighResolutionTicks();
  startTime_ = juce::Time::getCurrentTime();
  on_ = true;
}

void AudioTrace::began(int frames, int driverDropouts) {
  if (!on_) return;
  now_ = {};
  now_.begin = juce::Time::getHighResolutionTicks();
  now_.frames = frames;
  now_.driverDropouts = driverDropouts;
#if JUCE_WINDOWS
  now_.core = static_cast<int>(GetCurrentProcessorNumber());
  now_.priority = GetThreadPriority(GetCurrentThread());
#endif
  audioThread_.store(juce::Thread::getCurrentThreadId(), std::memory_order_relaxed);
  inCall_ = true;
}

void AudioTrace::ended(int voices) {
  if (!on_ || !inCall_) return;
  inCall_ = false;
  now_.voices = voices;
#if JUCE_WINDOWS
  now_.coreEnd = static_cast<int>(GetCurrentProcessorNumber());
#endif
  now_.end = juce::Time::getHighResolutionTicks();
  const size_t n = calls_.load(std::memory_order_relaxed);
  call_[n % kCalls] = now_;
  calls_.store(n + 1, std::memory_order_release);
}

void AudioTrace::held(juce::int64 asked, juce::int64 got, juce::int64 released, const char* function, int line) {
  // The audio thread's own nested locks keep nobody out, and a lock held for
  // less than 50 microseconds explains nothing.
  if (!on_ || juce::Thread::getCurrentThreadId() == audioThread_.load(std::memory_order_relaxed)) return;
  if (juce::Time::highResolutionTicksToSeconds(released - got) < 50.0e-6) return;
  const size_t n = holds_.fetch_add(1, std::memory_order_acq_rel);
  hold_[n % kHolds] = {asked, got, released, function, line};
}

void AudioTrace::note(const juce::String& what) {
  if (!on_) return;
  const auto at = juce::String(msSinceStart(juce::Time::getHighResolutionTicks()), 1);
  const juce::ScopedLock lock(notesLock_);
  notes_.add(at + "," + what);
}

std::vector<int> AudioTrace::speedClasses() {
  std::vector<int> out;
#if JUCE_WINDOWS
  ULONG bytes = 0;
  GetSystemCpuSetInformation(nullptr, 0, &bytes, GetCurrentProcess(), 0);
  std::vector<char> sets(bytes);
  if (bytes > 0 && GetSystemCpuSetInformation(reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(sets.data()), bytes,
                                              &bytes, GetCurrentProcess(), 0)) {
    for (ULONG at = 0; at + sizeof(SYSTEM_CPU_SET_INFORMATION) <= bytes;) {
      const auto* s = reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(sets.data() + at);
      if (s->Size == 0) break;
      if (s->Type == CpuSetInformation) {
        const size_t n = s->CpuSet.LogicalProcessorIndex;
        if (out.size() <= n) out.resize(n + 1, 0);
        out[n] = int(s->CpuSet.EfficiencyClass);
      }
      at += s->Size;
    }
  }
#endif
  return out;
}

juce::StringArray AudioTrace::header() const {
  juce::StringArray out;
  out.add("started," + startTime_.toISO8601(true));
  // The higher the class, the faster the processor; one class on a computer
  // whose processors are all alike.
  juce::String line("speed class of each processor");
  const auto classes = speedClasses();
  for (size_t n = 0; n < classes.size(); ++n) line << "," << int(n) << ":" << classes[n];
  out.add(line);
  const juce::ScopedLock lock(notesLock_);
  out.addArray(notes_);
  return out;
}

}  // namespace mp
