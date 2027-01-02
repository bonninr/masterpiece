#pragma once

#include <juce_core/juce_core.h>

#include <functional>
#include <memory>
#include <utility>

namespace mp::ui {

// A job on a thread of its own. juce::Thread::launch() alone starts a thread
// that deletes its own object when the job ends, and a short job can end
// before launch() has let go of a lock inside that object. Here the job waits
// for it.
inline void launchJob(std::function<void()> job) {
  const auto launched = std::make_shared<juce::WaitableEvent>(true);
  juce::Thread::launch([launched, job = std::move(job)] {
    launched->wait();
    job();
  });
  launched->signal();
}

}  // namespace mp::ui
