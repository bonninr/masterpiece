#pragma once
// Threads that load an organ stand behind the rest of the computer.
#if defined(_WIN32)
// Declared here: windows.h brings in more names than its users want.
extern "C" __declspec(dllimport) void* __stdcall GetCurrentThread();
extern "C" __declspec(dllimport) int __stdcall SetThreadPriority(void* thread, int priority);
extern "C" __declspec(dllimport) int __stdcall GetThreadPriority(void* thread);
#elif defined(__linux__)
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace mp {

// For a thread made to load, which ends with the load. A load keeps every
// processor busy; at the priority of everything else, the mouse, the keyboard
// and the console waited their turn among its threads (#1881). One step below,
// it takes all the time that is left, and the disk as before. macOS places
// its threads by class, and a lower class would go to the slow cores: there
// it stays as it is.
inline void runBehindTheDesktop() {
#if defined(_WIN32)
  constexpr int kThreadPriorityBelowNormal = -1;
  SetThreadPriority(GetCurrentThread(), kThreadPriorityBelowNormal);
#elif defined(__linux__)
  constexpr int kNice = 5;
  const auto self = static_cast<id_t>(syscall(SYS_gettid));
  if (getpriority(PRIO_PROCESS, self) < kNice) setpriority(PRIO_PROCESS, self, kNice);
#endif
}

// How far the calling thread stands behind the normal priority; 0: it does not.
inline int stepsBehind() {
#if defined(_WIN32)
  return -GetThreadPriority(GetCurrentThread());
#elif defined(__linux__)
  if (sched_getscheduler(0) == SCHED_IDLE) return 20;
  return getpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)));
#else
  return 0;
#endif
}

}  // namespace mp
