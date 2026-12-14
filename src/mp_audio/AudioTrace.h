#pragma once

// A recording of every call the sound card makes, for finding where a late
// block comes from: how long after the one before it came, how long it took,
// how long it waited for a lock, and the processor it ran on. Kept in memory
// and written only when the diagnostics are exported. The stages inside a
// block are the processor's own block log, joined by number.

#include <juce_core/juce_core.h>

#include <atomic>
#include <cstdint>
#include <vector>

namespace mp {

class AudioTrace {
public:
  struct Call {
    juce::int64 begin = 0, entered = 0, end = 0;  // ticks; entered: processBlock's first line
    uint64_t block = 0;                           // the block log's number, with `logged`
    int frames = 0, core = -1, coreEnd = -1, priority = 0, driverDropouts = 0, voices = 0;
    bool logged = false;
  };
  // Another thread that kept the audio thread out, or could have.
  struct Hold {
    juce::int64 asked = 0, got = 0, released = 0;
    const char* function = "";
    int line = 0;
  };

  static constexpr size_t kCalls = 400000;
  static constexpr size_t kHolds = 65536;

  // Before the sound card starts.
  void start();
  bool on() const { return on_; }

  // The audio thread.
  void began(int frames, int driverDropouts);
  void entered() { if (on_ && inCall_) now_.entered = juce::Time::getHighResolutionTicks(); }
  void logged(uint64_t block) { if (on_ && inCall_) { now_.block = block; now_.logged = true; } }
  void ended(int voices);

  // Any thread.
  void held(juce::int64 asked, juce::int64 got, juce::int64 released, const char* function, int line);
  // The message thread: a line with the time, for what the calls do not show.
  void note(const juce::String& what);

  size_t callCount() const { return calls_.load(std::memory_order_acquire); }
  const Call& call(size_t n) const { return call_[n % kCalls]; }
  size_t holdCount() const { return holds_.load(std::memory_order_acquire); }
  const Hold& hold(size_t n) const { return hold_[n % kHolds]; }
  double msSinceStart(juce::int64 ticks) const {
    return 1000.0 * juce::Time::highResolutionTicksToSeconds(ticks - startTicks_);
  }
  // The start's clock time, the processors and their speed classes, and the
  // notes.
  juce::StringArray header() const;
  // Each processor's speed class by its number: the higher, the faster.
  static std::vector<int> speedClasses();

private:
  bool on_ = false;
  juce::int64 startTicks_ = 0;
  juce::Time startTime_;
  std::vector<Call> call_;
  std::vector<Hold> hold_;
  std::atomic<size_t> calls_{0}, holds_{0};
  std::atomic<juce::Thread::ThreadID> audioThread_{};
  Call now_;
  bool inCall_ = false;
  mutable juce::CriticalSection notesLock_;
  juce::StringArray notes_;
};

}  // namespace mp
